import json
import os
import pty
import subprocess
import sys
import time
import tty
from pathlib import Path

here = Path(__file__).resolve().parent
simfile = here / "sim"
subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-O2", "-I", str(here.parents[1] / "LeftWheelStandalone"), str(here / "remote_test.c"),
                "-o", str(simfile)], check=True)
subprocess.run([str(simfile)], check=True)
master, slave = pty.openpty()
tty.setraw(slave)
port = os.ttyname(slave)
sim = subprocess.Popen([str(simfile), str(master)], pass_fds=(master,))

def cmd(*args):
    return [sys.executable, str(here.parents[1] / "Jetson" / "carctl.py"), *args, "--port", port]

def run(*args):
    r = subprocess.run(cmd(*args), capture_output=True, text=True, timeout=5)
    assert r.returncode == 0, (r.args, r.stdout, r.stderr)
    print(args, r.stdout.strip(), flush=True)
    return json.loads(r.stdout)

try:
    time.sleep(.55)
    assert run("status")["state"] == "idle"
    assert run("forward", "--seconds", "0.3")["command"] == "forward"
    time.sleep(.5)
    assert run("reverse", "--seconds", "0.3")["command"] == "reverse"
    time.sleep(.5)
    move = subprocess.Popen(cmd("forward", "--seconds", "2"), stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    time.sleep(.35)
    assert run("stop")["state"] in ("idle", "waiting")
    out, err = move.communicate(timeout=2)
    assert move.returncode == 0 and json.loads(out)["interrupted"], (out, err)
    time.sleep(.5)
    assert run("ping")["state"] == "idle"
    print("Protocol and client tests passed")
finally:
    sim.terminate()
    sim.wait()
    os.close(master)
    os.close(slave)
