"""Drives the console mode of k32_files_time_probe on a pseudo-terminal.

Usage: python3 -I k32_files_time_pty.py EXE LOG HOME WORKDIR

The probe prints "console=<step>" lines and waits for input; this script types the matching text
when it sees each step, in order. The terminal output is saved to LOG. Exit 0 when the probe exits 0.
"""
import os
import pty
import select
import subprocess
import sys
import time

exe, log, home, work = sys.argv[1:5]
master, slave = pty.openpty()
env = dict(os.environ, HOME=home, ANYWIN_STRICT="1", T_WORK=work, T_MODE="console")
proc = subprocess.Popen([exe], stdin=slave, stdout=slave, stderr=slave, env=env,
                        start_new_session=True, close_fds=True)
os.close(slave)

steps = [
    (b"console=start", b"xy\n"),
    (b"console=one_at_a_time", b"m\n"),
    (b"console=flush_ready", b"junk\n"),
    (b"console=flushed", b"q\n"),
    (b"console=arrow", b"\x1b[A\n"),
]
data = b""
seen = 0  # offset in `data` after the last marker acted on
idx = 0
deadline = time.time() + 60
while time.time() < deadline:
    ready, _, _ = select.select([master], [], [], 0.2)
    if ready:
        try:
            chunk = os.read(master, 4096)
        except OSError:
            break
        if not chunk:
            break
        data += chunk
        while idx < len(steps):
            marker, text = steps[idx]
            pos = data.find(marker + b"\r\n", seen)
            if pos < 0:
                break
            seen = pos + len(marker)
            os.write(master, text)
            idx += 1
    elif proc.poll() is not None:
        break

try:
    rc = proc.wait(timeout=10)
except subprocess.TimeoutExpired:
    proc.kill()
    rc = -9
with open(log, "wb") as f:
    f.write(data)
sys.exit(0 if rc == 0 and idx == len(steps) else 1)
