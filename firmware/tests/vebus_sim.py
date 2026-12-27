#!/usr/bin/env python3
"""Minimal VE.Bus simulator for the vebus_multiplus runtime block."""
import os
import select
import sys
import time
import tty


def checksum(frame):
    value = 1
    for byte in frame[2:]:
        value = (value - byte) & 0xFF
    return value


def sync_frame(counter):
    frame = bytearray([0x83, 0x83, 0xFD, counter & 0x7F,
                       0x55, 0x51, 0x18, 0x02])
    frame.append(checksum(frame))
    frame.append(0xFF)
    return frame


def unstuff(data):
    out = bytearray()
    i = 0
    while i < len(data):
        if data[i] == 0xFA and i + 1 < len(data):
            out.append(data[i + 1] + 0x80)
            i += 2
        else:
            out.append(data[i])
            i += 1
    return out


def encode(raw):
    frame = bytearray(raw[:4])
    for byte in raw[4:]:
        if byte >= 0xFA:
            frame += bytes([0xFA, byte - 0x80])
        else:
            frame.append(byte)
    value = 1
    for byte in frame[2:]:
        value = (value - byte) & 0xFF
    if value >= 0xFB:
        frame.append(0xFA)
        value = 1
        for byte in frame[2:]:
            value = (value - byte) & 0xFF
    frame += bytes([value, 0xFF])
    return frame


VALUES = {0: 23000, 1: 500, 2: 23000, 3: 300, 4: 5280, 5: 50,
          15: 1150, 14: 700, 8: 2000, 7: 2000, 13: 150}


def parse(frame):
    if len(frame) < 12 or frame[2] != 0xFE:
        return None
    payload = unstuff(frame[4:-1])
    return bytes(frame[:4]) + bytes(payload)


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: vebus_sim.py /dev/pts/N")
    fd = os.open(sys.argv[1], os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    print(f"VE.Bus simulator on {sys.argv[1]}", flush=True)
    pending = bytearray()
    counter = 0
    next_sync = time.monotonic()
    try:
        while True:
            now = time.monotonic()
            if now >= next_sync:
                os.write(fd, sync_frame(counter))
                counter = (counter + 1) & 0x7F
                next_sync += 0.020
            ready, _, _ = select.select([fd], [], [], 0.005)
            if not ready:
                continue
            pending.extend(os.read(fd, 256))
            while 0xFF in pending:
                end = pending.index(0xFF)
                frame = pending[:end + 1]
                del pending[:end + 1]
                full = parse(frame)
                if not full or len(full) < 8 or full[4:6] != b"\x00\xE6":
                    continue
                command = full[6]
                if command == 0x37:
                    setting = full[8]
                    value = full[9] | (full[10] << 8)
                    print(f"SETTING {setting} VALUE {value}", flush=True)
                elif command == 0x30:
                    ids = full[7:]
                    raw = bytearray(full[:4]) + bytearray([0x00, 0xE6, 0x85])
                    for var in ids:
                        value = VALUES.get(var, 0) & 0xFFFF
                        raw += bytes([value & 0xFF, value >> 8])
                    response = encode(raw)
                    os.write(fd, response)
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
