"""Check Zephyr VE.Bus telemetry over a real native_sim PTY."""
import os
from pathlib import Path
import re
import select
import subprocess
import sys
import time

from system_sim.system import System
from system_sim.vebus.codec import SerialLink

APP = Path(__file__).resolve().parents[1]
UART = re.compile(rb"modbus_uart2 connected to pseudotty: (/dev/pts/\d+)")


def collect(proc, link, output, timeout, marker=None):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        if link:
            link.poll()
            link.peer.module.step(0)
        if select.select([proc.stdout], [], [], 0.02)[0]:
            data = os.read(proc.stdout.fileno(), 8192)
            if not data:
                raise RuntimeError(f"Zephyr exited: {output.decode(errors='replace')}")
            output.extend(data)
        if marker and marker.search(output):
            return


def check(output, values):
    rows = dict(re.findall(rb"^ +OUT +([\w.]+) +\w+ +(.+?) +-\s*$", output, re.MULTILINE))
    millivolts = values[4] * 10
    milliamps = values[5] * 100
    milliwatts = millivolts * milliamps // 1000
    milli_hz_in = 100000000 // values[8]
    milli_hz_out = 100000000 // values[7]
    permille = values[13] * 5
    if b"dc.voltage" in rows:
        expected = {
            b"ac_in.voltage": f"{values[0] / 100:.2f} V",
            b"ac_out.voltage": f"{values[2] / 100:.2f} V",
            b"dc.voltage": f"{millivolts / 1000:.2f} V",
            b"ac_in.frequency": f"{milli_hz_in // 10 / 100:.2f} Hz",
            b"ac_out.frequency": f"{milli_hz_out // 10 / 100:.2f} Hz",
            b"ac_in.power": f"{values[15]:.2f} W",
            b"ac_out.power": "0 mW",
            b"dc.power": f"{milliwatts // 10 / 100:.2f} W",
            b"dc.soc": f"{permille / 10:.1f} %",
        }
    else:
        expected = {
            b"ac_in.u_mV": str(values[0] * 10),
            b"ac_out.u_mV": str(values[2] * 10),
            b"dc.u_mV": str(millivolts),
            b"ac_in.f_mhz": str(milli_hz_in),
            b"ac_out.f_mhz": str(milli_hz_out),
            b"ac_in.p_w": str(values[15]),
            b"ac_out.p_w": "0",
            b"dc.p_w": str(milliwatts // 1000),
            b"dc.soc_permille": str(permille),
        }
    for field, value in expected.items():
        assert rows.get(field) == value.encode(), (field, value, rows)
    return rows


def main():
    model = System()
    # Force escaping in both read batches: DC voltage 0x11FA, AC power 0x01FC.
    model.update({"battery": {"soc": (46.02 - 43.5) * 100 / 8.25}})
    multi = model.models.models["multiplus"]
    multi.charger_efficiency = 0.77
    model.step(0.5)
    config = APP / "examples/vebus-multiplus.conf"
    with subprocess.Popen([sys.argv[1], "-rt", "-uart_stdinout"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          env={**os.environ, "VCB_CONFIG": str(config)}) as proc:
        link = None
        try:
            output = bytearray()
            collect(proc, None, output, 8, re.compile(rb"vcb> "))
            assert (match := UART.search(output)), output.decode(errors="replace")
            link = SerialLink(match[1].decode(), model.peer)
            output.clear()
            collect(proc, link, output, 2)
            values = multi.values()
            assert values[4] == 0x11FA and values[15] == 0x01FC, values
            assert model.peer.responses >= 2, model.peer.responses
            for _ in range(3):
                output.clear()
                proc.stdin.write(b"show info multi\n")
                proc.stdin.flush()
                collect(proc, link, output, 2, re.compile(rb"\r?\nvcb> "))
                check(output, values)
                collect(proc, link, output, 0.6)
            print("PASS AC input/output voltage and frequency, DC voltage, AC/DC power and SOC with escaped reply bytes")
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            if link:
                link.close()


if __name__ == "__main__":
    main()
