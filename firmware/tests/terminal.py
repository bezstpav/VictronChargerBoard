"""Verify immediate monitor keys and TTY restoration on a real pseudo-terminal."""
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import termios
import time

APP = Path(__file__).resolve().parents[1]
EXE = sys.argv[1]

with tempfile.TemporaryDirectory() as tmp:
    startup = Path(tmp) / "startup.conf"
    startup.write_text((APP / "examples/modular-site.conf").read_text())
    master, slave = pty.openpty()
    proc = subprocess.Popen([EXE, "-rt", "-uart_stdinout"], stdin=slave, stdout=slave,
                            stderr=slave, env={**os.environ, "VCB_CONFIG": str(startup)},
                            close_fds=True)
    pending = bytearray()

    def receive(marker, timeout=10):
        stop = time.monotonic() + timeout
        while marker not in pending:
            if not select.select([master], [], [], max(0, stop - time.monotonic()))[0]:
                raise AssertionError((marker, pending[-2000:]))
            chunk = os.read(master, 8192)
            if not chunk:
                raise AssertionError((marker, pending[-2000:]))
            pending.extend(chunk)
        index = pending.index(marker)
        text = bytes(pending[:index])
        del pending[:index + len(marker)]
        return text

    def flags():
        value = termios.tcgetattr(slave)
        return tuple(bool(value[3] & flag) for flag in (termios.ICANON, termios.ECHO, termios.ISIG))

    try:
        receive(b"vcb> ")
        shell_flags = (False, False, True)
        assert flags() == shell_flags, flags()
        os.write(master, b"show inf\t")
        receive(b"show info ")
        os.write(master, b"\n")
        receive(b"vcb> ")
        for key in (b"q", b"\x03"):
            os.write(master, b"monitor backup.in.enable\n")
            receive(b"q / Ctrl+C exit")
            assert flags() == (False, False, False), flags()
            if key == b"q":
                os.write(master, b"+")
                receive(b"500 ms", 3)
            os.write(master, key)
            receive(b"vcb> ")
            assert flags() == shell_flags, (flags(), shell_flags)
        print("PASS shell TAB without Enter, raw PTY keys and monitor restoration")
    finally:
        if proc.poll() is None:
            proc.send_signal(signal.SIGINT)
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        os.close(master)
        os.close(slave)
