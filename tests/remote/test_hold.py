"""Exercise phone challenge/response and the actual serial firmware parser via PTY."""
import os
import pty
import subprocess
import threading
import time
import tty
from unittest.mock import patch
import ble_remote as ble


class Harness:
    hold_packet = ble.Rx.hold_packet
    issue = ble.Rx.issue
    drive = ble.Rx.drive
    release = ble.Rx.release
    finish = ble.Rx.finish
    held = active = peer = challenge = None
    def authorized(self, path):
        return path == "phone"


class Replies:
    props = {"Notifying": True}
    def report(self, msg):
        self.last = msg
        return False


m, s = pty.openpty()
tty.setraw(s)
sim = subprocess.Popen(["./sim", str(m)], pass_fds=(m,))
r = Harness()
r.tx = Replies()
try:
    with patch.object(ble.carctl, "ch340_port", return_value=os.ttyname(s)), \
         patch.object(ble.GLib, "idle_add", side_effect=lambda f,*a: f(*a)):
        for lost in (False, True):
            time.sleep(.55)
            r.hold_packet(b"READY", "stranger")
            assert r.tx.last == "owner required"
            r.hold_packet(b"READY","phone")
            assert r.tx.last.startswith("R"), r.tx.last
            r.hold_packet(b"H" + r.challenge, "phone")
            end = time.monotonic() + 4
            while time.monotonic() < end:
                time.sleep(.06)
                token = r.challenge
                r.hold_packet(b"K" + token,"phone")
                assert r.challenge != token
                r.hold_packet(b"K" + token,"phone")
                assert r.active and not r.active.is_set()
            assert r.held == "forward"
            start = time.monotonic()
            if not lost:
                r.hold_packet(b"STOP","phone")
            while r.active and time.monotonic()-start < .7:
                time.sleep(.01)
            assert not r.active and ble.status()["state"] in ("idle","waiting"),r.tx.last
            print("4s hold:", "lost pulses" if lost else "release", round(time.monotonic()-start,3))
finally:
    sim.terminate()
    sim.wait()
    os.close(s)
    os.close(m)
