#!/usr/bin/env python3
"""Standalone wrapper for the same MultiPlus model used in Venus OS."""
import argparse
import time

from system_sim.system import System
from system_sim.vebus.codec import SYNC_SECONDS, SerialLink


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="native_sim VE.Bus UART PTY")
    args = parser.parse_args()
    system = System(log_settings=True)
    serial = SerialLink(args.device, system.peer)
    print(f"VE.Bus simulator on {args.device}", flush=True)
    previous = time.monotonic()
    try:
        while True:
            time.sleep(SYNC_SECONDS)
            now = time.monotonic()
            serial.poll()
            system.step(now - previous)
            previous = now
    finally:
        serial.close()


if __name__ == "__main__":
    main()
