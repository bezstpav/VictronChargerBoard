#!/usr/bin/env python3
"""Install the simulator into the local Venus guest's persistent /data."""
import argparse
import base64
import io
from pathlib import Path
import re
import secrets
import socket
import tarfile
import time

source = Path(__file__).resolve().parent


def payload():
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode="w:gz") as archive:
        for path in sorted(source.rglob("*")):
            if path.is_file() and path.suffix in (".py", ".html") and path.name != Path(__file__).name:
                archive.add(path, arcname=path.relative_to(source), recursive=False)
    return base64.b64encode(output.getvalue()).decode("ascii")


class Guest:
    def __init__(self, link):
        self.socket = link
        self.pending = b""

    def run(self, command, timeout=16):
        token = "VCB_" + secrets.token_hex(8)
        pattern = re.compile(rb"\r?\n" + token.encode() + rb" (\d+)\r?\n")
        wrapped = f"{command}; printf '\\n{token} %s\\n' \"$?\"\r"
        self.socket.sendall(wrapped.encode())
        deadline = time.monotonic() + timeout
        while not (match := pattern.search(self.pending)):
            self.socket.settimeout(max(0.1, deadline - time.monotonic()))
            if time.monotonic() >= deadline:
                raise TimeoutError(f"Venus shell did not acknowledge {command[:100]}")
            chunk = self.socket.recv(4096)
            if not chunk:
                raise ConnectionError("Venus console closed")
            self.pending += chunk
        result, self.pending = self.pending[:match.start()], self.pending[match.end():]
        if match.group(1) != b"0":
            raise RuntimeError(result[-2500:].decode(errors="replace"))


def install(guest, archive):
    temporary = "/tmp/system-sim-" + secrets.token_hex(6)
    guest.run(f"mkdir -p {temporary}")
    try:
        for position in range(0, len(archive), 1500):
            guest.run(f"printf %s '{archive[position:position + 1500]}' >> {temporary}/payload")
        guest.run(f"base64 -d {temporary}/payload | tar xz -C {temporary} && rm {temporary}/payload")
        guest.run(
            'matches() { test -r "/proc/$1/cmdline" && tr "\\000" "\\n" <"/proc/$1/cmdline" | grep -Fxq "$2"; }; '
            'stop_sim() { if test -r "$1"; then pid=$(cat "$1"); '
            'if matches "$pid" "$2"; then kill "$pid" || return; '
            'for tick in 1 2 3 4 5; do matches "$pid" "$2" || return 0; sleep 1; done; '
            '! matches "$pid" "$2"; fi; fi; }; '
            'stop_sim /data/system_sim/pid /data/system_sim/main.py && '
            'stop_sim /tmp/vcb-battery.pid /data/vcb-battery.py'
        )
        guest.run(f"mkdir -p /data/system_sim && cp -R {temporary}/. /data/system_sim")
        guest.run("test -c /dev/ttyUSB1 && /opt/victronenergy/serial-starter/stop-tty.sh ttyUSB1", timeout=22)
        guest.run("cd /data/system_sim && { nohup python3 /data/system_sim/main.py </dev/null >sim.log 2>&1 & echo $! >pid; }")
        guest.run(
            'python3 -c \'import time, urllib.request; '
            'url="http://127.0.0.1:8088/api/status"; '
            'exec("for i in range(20):\\n try:\\n  urllib.request.urlopen(url,timeout=1).close(); break'
            '\\n except OSError:\\n  time.sleep(0.5)\\nelse:\\n raise SystemExit(1)")\' '
            '|| { tail -n 40 /data/system_sim/sim.log; false; }',
            timeout=25,
        )
    finally:
        guest.run(f"rm -rf {temporary}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("console", type=Path, help="QEMU UNIX serial console socket")
    args = parser.parse_args()
    with socket.socket(socket.AF_UNIX) as link:
        link.settimeout(4)
        link.connect(str(args.console))
        guest = Guest(link)
        guest.run("stty -echo")
        try:
            install(guest, payload())
        finally:
            guest.run("stty echo")
    print("System simulator listening on Venus OS port 8088")


if __name__ == "__main__":
    main()
