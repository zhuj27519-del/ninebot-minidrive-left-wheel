#!/usr/bin/env python3
"""Local phone controller. Production listens on a hotspot-bound systemd socket."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import secrets
import socket
import termios
import threading
import time
from pathlib import Path

import carctl


class Controls:
    def __init__(self, port=None):
        self.port = port
        self.lock = threading.Lock()
        self.serial = threading.Lock()
        self.ticket = None
        self.expires = 0
        self.motion = None
        self.stopping = False

    def device(self):
        return self.port or carctl.ch340_port()

    def status(self):
        with self.lock:
            if self.stopping:
                return {"state": "stopping"}
            if self.motion:
                return {"state": self.motion[0]}
            if not self.serial.acquire(False):
                return {"state": "busy"}
            try:
                with carctl.serial_port(self.device()) as fd:
                    data = carctl.query(fd, 'Q', secrets.randbelow(256))
            except TimeoutError:
                data = {"state": "no_ack"}
            except (OSError, ValueError, termios.error):
                data = {"state": "no_port"}
            finally:
                self.serial.release()
            if data["state"] == "idle":
                now = time.monotonic()
                if not self.ticket or now >= self.expires:
                    self.ticket = secrets.token_urlsafe(16)
                    self.expires = now + 4
                data["ticket"] = self.ticket
            else:
                self.ticket = None
            return data

    def drive(self, direction, ticket):
        cancel, done = threading.Event(), threading.Event()
        result = {}
        with self.lock:
            if (not ticket or ticket != self.ticket or time.monotonic() >= self.expires
                    or self.motion or self.stopping or not self.serial.acquire(False)):
                return 409, {"state": "refresh"}
            self.ticket = None
            self.motion = (direction, cancel, done, result)
        try:
            result.update(carctl.move(self.device(), direction, 0.5, cancelled=cancel))
            return 200, result
        finally:
            with self.lock:
                self.motion = None
                self.serial.release()
                done.set()

    def stop(self):
        with self.lock:
            self.ticket = None
            if self.stopping:
                return 409, {"state": "stopping"}
            self.stopping = True
            motion = self.motion
            if motion:
                motion[1].set()
        try:
            if motion and motion[2].wait(1) and motion[3].get("state") in ("idle", "waiting", "fault"):
                return 200, motion[3]
            with self.serial:
                return 200, carctl.stop(self.device())
        finally:
            with self.lock:
                self.stopping = False


class Handler(BaseHTTPRequestHandler):
    def json(self, code, obj):
        self.content(code, "application/json", json.dumps(obj).encode())

    def content(self, code, kind, body):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.headers.get("Host") != self.server.host or self.path not in ("/", "/status"):
            self.send_response(302)
            self.send_header("Location", "http://" + self.server.host + "/")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif self.path == "/":
            self.content(200, "text/html; charset=utf-8", self.server.page)
        else:
            self.json(200, self.server.controls.status())

    def do_POST(self):
        if (self.headers.get("Host") != self.server.host or
                self.headers.get("Origin") != "http://" + self.server.host or
                self.headers.get("X-Ninebot-Control") != "1"):
            return self.json(403, {"state": "forbidden"})
        if self.path not in ("/forward", "/reverse", "/stop"):
            return self.json(404, {"state": "unknown"})
        try:
            if self.path == "/stop":
                code, data = self.server.controls.stop()
            else:
                code, data = self.server.controls.drive(self.path[1:], self.headers.get("X-Ready"))
        except (OSError, ValueError, RuntimeError, termios.error):
            code, data = 503, {"state": "unconfirmed"}
        self.json(code, data)

    def log_message(self, fmt, *args):
        # Polling a parked phone should not fill the Jetson journal.
        if self.command == 'POST':
            super().log_message(fmt, *args)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--test-port", type=int, help="Listen only on loopback for tests")
    parser.add_argument("--serial", help="Explicit serial device for tests")
    args = parser.parse_args()
    if args.test_port:
        server = ThreadingHTTPServer(("127.0.0.1", args.test_port), Handler)
        server.host = "127.0.0.1:" + str(args.test_port)
    else:
        server = ThreadingHTTPServer(("10.42.17.1", 80), Handler, bind_and_activate=False)
        server.socket.close()
        server.socket = socket.socket(fileno=3)
        if server.socket.getsockname() != ("10.42.17.1", 80):
            raise RuntimeError("Unexpected HTTP listener")
        server.host = "10.42.17.1"
    server.controls = Controls(args.serial)
    server.page = Path(__file__).with_name("mobile.html").read_bytes()
    server.serve_forever()
