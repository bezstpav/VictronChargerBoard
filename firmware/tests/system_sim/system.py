"""Configuration, simulation lifecycle and snapshots shared by the CLI and guest."""
import copy
import json
import math
import os
import tempfile
from dataclasses import asdict
from pathlib import Path
from threading import RLock
from types import SimpleNamespace

from .buses import AcBus, DcBus, Registry
from .modules.battery_bms import BatteryBms
from .modules.central import Central
from .modules.dc_load import DcLoad
from .modules.fixed_charger import FixedCharger
from .modules.multiplus import MultiPlus
from .vebus.codec import Peer

DEFAULTS = {
    "modules": ["central", "battery", "multiplus", "dc_load", "fixed_charger"],
    "central": {"on": True},
    "battery": {"capacity_ah": 100.0, "soc": 75.0},
    "multiplus": {"charger_efficiency": 0.95, "inverter_efficiency": 0.95},
    "fixed_charger": {"enabled": False, "fixed_voltage": 51.75, "fixed_current": 0.0},
}
WEB_KEYS = {"central": {"on"}, "battery": {"capacity_ah", "soc"}}


def validated(data, base=DEFAULTS, keys=None):
    if type(data) is not dict:
        raise ValueError("Expected a JSON object")
    out = copy.deepcopy(base)
    ranges = {"capacity_ah": (0.01, 100000), "soc": (0, 100),
              "charger_efficiency": (0.01, 1), "inverter_efficiency": (0.01, 1),
              "fixed_voltage": (0, 100), "fixed_current": (0, 1000)}
    for group, items in data.items():
        if group == "modules" and keys is None:
            required = {"central", "battery", "multiplus", "dc_load"}
            if (type(items) is not list or any(type(item) is not str for item in items)
                    or len(set(items)) != len(items) or not required <= set(items)
                    or set(items) - set(DEFAULTS["modules"])):
                raise ValueError("Invalid system module list")
            out[group] = list(items)
            continue
        allowed = keys if keys is not None else DEFAULTS
        if group not in allowed or type(items) is not dict:
            raise ValueError(f"Unknown configuration section: {group}")
        for key, value in items.items():
            if key not in allowed[group]:
                raise ValueError(f"Unknown setting: {group}.{key}")
            if key in ("on", "enabled"):
                if type(value) is not bool or (key == "enabled" and value):
                    raise ValueError(f"Invalid value for {group}.{key}")
            else:
                lo, hi = ranges[key]
                if type(value) not in (int, float) or not lo <= value <= hi or not math.isfinite(value):
                    raise ValueError(f"{group}.{key} must be between {lo} and {hi}")
                value = float(value)
            out[group][key] = value
    return out


class System:
    def __init__(self, config_path=None, *, log_settings=False):
        self.lock = RLock()
        self.path = Path(config_path) if config_path else None
        self.config = validated(json.loads(self.path.read_text())) if self.path and self.path.exists() else validated({})
        self.buses = SimpleNamespace(ac=AcBus(), dc=DcBus(), central=Central(), battery=BatteryBms())
        models = {
            "central": self.buses.central, "battery": self.buses.battery,
            "multiplus": MultiPlus(), "dc_load": DcLoad(), "fixed_charger": FixedCharger(),
        }
        self.models = Registry((name, models[name]) for name in self.config["modules"])
        self.models.start(self.config, self.buses)
        self.peer = Peer(self.models.models["multiplus"], log_settings)
        self.step(0)

    def save(self, data):
        if not self.path:
            return
        self.path.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=self.path.parent)
        try:
            with os.fdopen(fd, "w") as file:
                json.dump(data, file, indent=2, allow_nan=False)
                file.write("\n")
                file.flush()
                os.fsync(file.fileno())
            os.replace(tmp, self.path)
        finally:
            if os.path.exists(tmp):
                os.unlink(tmp)

    def step(self, dt):
        with self.lock:
            self.models.step(dt)
            if self.config["central"]["on"] and not self.buses.central.on:
                updated = {**self.config, "central": {"on": False}}
                self.save(updated)
                self.config = updated

    def update(self, patch):
        with self.lock:
            updated = validated(patch, self.config, WEB_KEYS)
            self.save(updated)
            for section, items in patch.items():
                model = self.models.models[section]
                for key in items:
                    model.command(key, updated[section][key])
            self.config = updated
            self.models.step(0)
            return self.status()

    def settings(self):
        with self.lock:
            return copy.deepcopy(self.config)

    def status(self):
        with self.lock:
            result = {name: model.status() for name, model in self.models.models.items()}
            result["ac"] = {name: asdict(getattr(self.buses.ac, name)) for name in ("input", "out1", "out2")}
            result["dc"] = asdict(self.buses.dc)
            result["vebus"] = {"requests": self.peer.requests, "settings": self.peer.settings,
                               "responses": self.peer.responses}
            return result
