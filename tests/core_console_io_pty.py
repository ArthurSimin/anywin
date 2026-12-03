"""Runs tests/core_console_io_probe on a pseudo-terminal and saves its output.

Usage: python3 -I core_console_io_pty.py EXE LOG
Exit 0 when the probe exits 0; the probe does not need input (WriteConsoleInputW feeds its own
synthetic records), so the terminal is only there to make the standard handles consoles.
"""
import os
import pty
import select
import subprocess
import sys
import time

exe, log = sys.argv[1:3]
master, slave = pty.openpty()
proc = subprocess.Popen([exe], stdin=slave, stdout=slave, stderr=slave, env=dict(os.environ, ANYWIN_STRICT="1"),
                        start_new_session=True, close_fds=True)
os.close(slave)
data = b""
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
    elif proc.poll() is not None:
        break
try:
    rc = proc.wait(timeout=10)
except subprocess.TimeoutExpired:
    proc.kill()
    rc = -9
with open(log, "wb") as f:
    f.write(data)
sys.exit(0 if rc == 0 else 1)
