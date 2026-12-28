#!/usr/bin/env python3
"""Run the energy system as a single process inside Venus OS."""
import argparse
import logging
from pathlib import Path
import signal
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from system_sim.system import System
from system_sim.vebus.codec import SerialLink
from system_sim.web import serve


def venus_bus():
    sys.path.insert(0, "/opt/victronenergy/dbus-systemcalc-py/ext/velib_python")
    import dbus
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib
    from vedbus import VeDbusService

    DBusGMainLoop(set_as_default=True)
    return GLib, VeDbusService, dbus.SystemBus


def publish(service_type, bus, model, instance, product_id, product_name, serial, extra):
    service = service_type(model.NAME, bus=bus, register=False)
    paths = {
        "/Mgmt/ProcessName": "system_sim/main.py", "/Mgmt/ProcessVersion": "1.0",
        "/Mgmt/Connection": "System simulator", "/Connected": 1, "/DeviceInstance": instance,
        "/ProductId": product_id, "/ProductName": product_name, "/Serial": serial,
        "/FirmwareVersion": "1.0", **extra, **model.dbus_values(),
    }
    for path, value in paths.items():
        service.add_path(path, value)
    service.register()
    return service


def watch_dvcc(glib, bus, system, multi):
    """Verify that VE.Bus settings agree with the GX's acknowledged MPPT commands."""
    service = "com.victronenergy.solarcharger.ttyUSB0"
    fields = ("NetworkMode", "ChargeVoltage", "ChargeCurrent")

    def refresh():
        values = {}

        def received(field, value):
            if not isinstance(value, (int, float)):
                return
            values[field] = value
            if len(values) == len(fields):
                with system.lock:
                    multi.observe_dvcc(*(values[name] for name in fields))

        for field in fields:
            bus.call_async(service, f"/Link/{field}", "com.victronenergy.BusItem", "GetValue",
                           "", [], lambda value, name=field: received(name, value),
                           lambda error: None, timeout=1.5)
        return glib.SOURCE_CONTINUE

    glib.timeout_add(1000, refresh)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, default=Path(__file__).with_name("config.json"))
    parser.add_argument("--serial", default="/dev/ttyUSB1")
    parser.add_argument("--listen", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8088)
    args = parser.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    glib, service_type, bus_factory = venus_bus()
    system = System(args.config)
    if not args.config.exists():
        system.save(system.config)
    battery = system.buses.battery
    multi = system.models.models["multiplus"]
    multi.require_dvcc = True
    services = [
        (battery, publish(service_type, bus_factory(private=True), battery, 42, 0xB000, "Simulated Pylontech 15S",
                          "VCBBAT0001", {"/Capabilities/ChargeVoltageControl": 1, "/CustomName": "System simulator battery"})),
        (multi, publish(service_type, bus_factory(private=True), multi, 43, 0xA000, "Simulated MultiPlus",
                        "VCBMULTI0001", {"/CustomName": "System simulator MultiPlus",
                                        "/VebusError": 0, "/FirmwareVersion": 0x550})),
    ]

    loop = glib.MainLoop()
    previous = time.monotonic()
    serial = None
    next_connect = 0.0

    def serial_tick():
        nonlocal serial, next_connect
        now = time.monotonic()
        try:
            if serial is None:
                if now < next_connect:
                    return glib.SOURCE_CONTINUE
                serial = SerialLink(args.serial, system.peer)
                logging.info("VE.Bus connected on %s", args.serial)
            with system.lock:
                serial.poll()
        except OSError as exc:
            if serial is not None:
                serial.close()
            serial = None
            next_connect = now + 2.0
            logging.warning("VE.Bus waiting for %s: %s", args.serial, exc)
        return glib.SOURCE_CONTINUE

    def model_tick():
        nonlocal previous
        now = time.monotonic()
        with system.lock:
            try:
                system.step(now - previous)
            except OSError as exc:
                logging.error("Could not save generator latch: %s", exc)
            previous = now
            measurements = [(service, model.dbus_values()) for model, service in services]
        for service, values in measurements:
            with service as batch:
                for path, value in values.items():
                    batch[path] = value
        return glib.SOURCE_CONTINUE

    def stop():
        loop.quit()
        return glib.SOURCE_REMOVE

    http = serve(system, args.listen, args.port)
    bus = bus_factory()
    watch_dvcc(glib, bus, system, multi)
    glib.timeout_add(20, serial_tick)
    glib.timeout_add(100, model_tick)
    glib.unix_signal_add(glib.PRIORITY_DEFAULT, signal.SIGTERM, stop)
    glib.unix_signal_add(glib.PRIORITY_DEFAULT, signal.SIGINT, stop)
    logging.info("System simulator listening on %s:%s", args.listen, args.port)
    try:
        loop.run()
    finally:
        http.shutdown()
        http.server_close()
        if serial is not None:
            serial.close()


if __name__ == "__main__":
    main()
