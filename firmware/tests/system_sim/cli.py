#!/usr/bin/env python3
"""Control the local Venus energy simulation."""
import argparse
import json
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default="http://127.0.0.1:8088")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("status")
    central = commands.add_parser("central")
    central.add_argument("state", choices=("on", "off"))
    battery = commands.add_parser("battery")
    battery.add_argument("setting", choices=("capacity", "soc"))
    battery.add_argument("value", type=float)
    args = parser.parse_args()

    body = None
    if args.command == "central":
        body = {"on": args.state == "on"}
    elif args.command == "battery":
        body = {"capacity_ah" if args.setting == "capacity" else "soc": args.value}
    payload = None if body is None else json.dumps(body).encode()
    request = Request(f"{args.url.rstrip('/')}/api/{args.command}", payload,
                      {"Content-Type": "application/json"})
    try:
        with urlopen(request, timeout=5) as response:
            print(json.dumps(json.load(response), indent=2))
    except HTTPError as exc:
        raise SystemExit(json.load(exc).get("error", str(exc))) from None
    except URLError as exc:
        raise SystemExit(f"Simulator connection failed: {exc.reason}") from None


if __name__ == "__main__":
    main()
