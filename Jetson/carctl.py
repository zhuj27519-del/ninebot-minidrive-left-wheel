#!/usr/bin/env python3
"""Control the Ninebot dual-wheel UART4 firmware over an existing SSH session."""
import argparse
from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import secrets
import select
import socket
import sys
import termios
import time
import tty


def ch340_port():
    ports = []
    for tty_path in Path("/sys/class/tty").glob("ttyUSB*"):
        device = (tty_path / "device").resolve()
        for parent in device.parents:
            driver = parent / "driver"
            if driver.is_symlink() and driver.resolve().name in ("ch341", "ch341-uart"):
                ports.append("/dev/" + tty_path.name)
                break
    if len(ports) != 1:
        raise ValueError("Expected one CH340, found {}. Select a port with --port.".format(ports))
    return ports[0]


@contextmanager
def serial_port(port):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    exclusive = False
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        fcntl.ioctl(fd, termios.TIOCEXCL)
        exclusive = True
        tty.setraw(fd)
        settings = termios.tcgetattr(fd)
        settings[2] &= ~(termios.PARENB | termios.CSTOPB | termios.CRTSCTS | termios.CSIZE)
        settings[2] |= termios.CLOCAL | termios.CREAD | termios.CS8
        settings[4] = settings[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, settings)
        termios.tcflush(fd, termios.TCIFLUSH)
        yield fd
    finally:
        try:
            if exclusive:
                fcntl.ioctl(fd, termios.TIOCNXCL)
        finally:
            os.close(fd)


def ping(port, timeout=8):
    with serial_port(port) as fd:
        try:
            status = query(fd, 'Q', secrets.randbelow(256))
            return dict(status, port=port, baud=115200)
        except TimeoutError:
            pass
        pending = bytearray()
        next_query = 0
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            now = time.monotonic()
            if now >= next_query:
                os.write(fd, b"?")
                next_query = now + 0.2
            wait = max(0, min(next_query, deadline) - time.monotonic())
            if not select.select([fd], [], [], wait)[0]:
                continue
            chunk = os.read(fd, 2048)
            if not chunk:
                raise OSError("Serial adapter disconnected")
            pending.extend(chunk)
            while b"\n" in pending:
                line, _, tail = pending.partition(b"\n")
                pending = bytearray(tail)
                if line.rstrip(b"\r") == b"ACK PC10/PC11":
                    return {"port": port, "baud": 115200, "reply": "ACK PC10/PC11"}
            if len(pending) > 4096:
                pending.clear()
        raise TimeoutError("No UART4 diagnostic ACK within {} seconds".format(timeout))


STATES = {'I': 'idle', 'W': 'waiting', 'A': 'armed', 'F': 'forward',
          'B': 'reverse', 'X': 'fault'}


def crc8(data):
    value = 0
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = ((value << 1) ^ (7 if value & 128 else 0)) & 255
    return value


def query(fd, opcode, sequence):
    packet = bytes((0xa7, ord(opcode), sequence))
    if os.write(fd, packet + bytes([crc8(packet)])) != 4:
        raise OSError("Incomplete UART4 command")
    deadline = time.monotonic() + 0.18
    buf = bytearray()
    while time.monotonic() < deadline:
        wait = max(0, deadline - time.monotonic())
        if not select.select([fd], [], [], wait)[0]:
            break
        chunk = os.read(fd, 256)
        if not chunk:
            raise OSError("Serial adapter disconnected")
        buf.extend(chunk)
        while len(buf) >= 5:
            if (buf[0] == 0x5a and buf[1] == sequence and
                    chr(buf[2]) in STATES and crc8(buf[:4]) == buf[4]):
                return {"state": STATES[chr(buf[2])], "fault": buf[3]}
            del buf[0]
    raise TimeoutError("No matching ACK from the motor-control firmware")


def stop_board(fd, seq):
    state = query(fd, 'S', seq)
    if state['state'] not in ('waiting', 'idle', 'fault'):
        raise RuntimeError("Stop was not acknowledged: {}".format(state))
    return state


def stop_address(port):
    return '\0ninebot-stop-{}-{}'.format(os.getuid(), os.path.realpath(port))


def stop(port):
    # The movement process owns the TTY. Relay STOP to it from another SSH login.
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(1)
        try:
            sock.connect(stop_address(port))
        except ConnectionRefusedError:
            pass
        else:
            with sock.makefile('rb') as reply:
                return json.loads(reply.readline(512))
    with serial_port(port) as fd:
        return stop_board(fd, secrets.randbelow(256))


def move(port, direction, seconds, cancelled=None, hold=None):
    if hold is not None:
        if direction != 'forward' or seconds is not None or cancelled is not hold:
            raise ValueError("Hold mode requires live forward input")
    elif not 0.25 <= seconds <= 2.0:
        raise ValueError("Use a duration from 0.25 to 2.0 seconds")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(stop_address(port))
        listener.listen(1)
        with serial_port(port) as fd:
            seq = secrets.randbelow(256)
            state = query(fd, 'Q', seq)
            if state['state'] != 'idle':
                raise RuntimeError("Board is not ready: {}".format(state))
            stop_client = None
            try:
                if cancelled is not None and cancelled.is_set():
                    return stop_board(fd, (seq + 1) & 255)
                seq = (seq + 1) & 255
                state = query(fd, 'A', seq)
                if state['state'] != 'armed':
                    raise RuntimeError("Arm refused: {}".format(state))
                if cancelled is not None and cancelled.is_set():
                    return stop_board(fd, (seq + 1) & 255)
                seq = (seq + 1) & 255
                opcode = 'H' if hold is not None else ('F' if direction == 'forward' else 'B')
                state = query(fd, opcode, seq)
                if state['state'] != direction:
                    raise RuntimeError("Motion refused: {}".format(state))
                deadline = float('inf') if hold is not None else time.monotonic() + seconds
                while time.monotonic() < deadline:
                    if cancelled is not None and cancelled.is_set():
                        break
                    interval = 0.015 if hold is not None else 0.05
                    wait = max(0, min(interval, deadline - time.monotonic()))
                    if select.select([listener], [], [], wait)[0]:
                        stop_client, _ = listener.accept()
                        break
                    if time.monotonic() >= deadline or (cancelled is not None and cancelled.is_set()):
                        break
                    if hold is not None and not hold.take_pulse():
                        continue
                    seq = (seq + 1) & 255
                    state = query(fd, 'h' if hold is not None else 'K', seq)
                    if state['state'] != direction:
                        raise RuntimeError("Motion interrupted: {}".format(state))
            finally:
                try:
                    final = stop_board(fd, (seq + 1) & 255)
                    if stop_client is not None:
                        stop_client.sendall((json.dumps(final) + '\n').encode())
                finally:
                    if stop_client is not None:
                        stop_client.close()
            if final['state'] == 'fault':
                raise RuntimeError("Motor fault: {}".format(final))
            return dict(final, command=direction, interrupted=stop_client is not None)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["ping", "status", "forward", "reverse", "stop"])
    parser.add_argument("--seconds", type=float, help="Motion duration, 0.25 to 2 (default 1)")
    parser.add_argument("--port", help="Serial device; defaults to the single CH340")
    args = parser.parse_args()
    try:
        port = args.port or ch340_port()
        if args.seconds is not None and args.command not in ('forward', 'reverse'):
            parser.error('--seconds applies to motion commands')
        if args.command == 'ping':
            result = ping(port)
        elif args.command == 'status':
            with serial_port(port) as fd:
                result = query(fd, 'Q', secrets.randbelow(256))
        elif args.command == 'stop':
            result = stop(port)
        else:
            result = move(port, args.command, 1.0 if args.seconds is None else args.seconds)
        print(json.dumps(result))
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(str(error))
