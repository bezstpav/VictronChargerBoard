"""Shared electrical state and dependency-ordered model execution."""
from dataclasses import dataclass
from graphlib import TopologicalSorter


@dataclass
class AcPort:
    voltage: float = 0.0
    frequency: float = 0.0
    current: float = 0.0
    power: float = 0.0


@dataclass
class DcBus:
    voltage: float = 0.0
    current: float = 0.0
    power: float = 0.0
    soc: float = 0.0
    charger_current: float = 0.0
    fixed_current: float = 0.0
    inverter_current: float = 0.0
    load_current: float = 0.0
    discharge_available: bool = False


class AcBus:
    def __init__(self):
        self.input = AcPort()
        self.out1 = AcPort()
        self.out2 = AcPort()
        self.available_power = 0.0


class Registry:
    def __init__(self, models):
        self.models = dict(models)
        self.order = tuple(TopologicalSorter(
            {name: (*model.dependencies, *(dep for dep in model.optional_dependencies if dep in self.models))
             for name, model in self.models.items()}
        ).static_order())

    def start(self, config, buses):
        for name in self.order:
            model = self.models[name]
            model.configure(config.get(name, {}))
            model.attach(buses)

    def step(self, dt):
        for name in self.order:
            self.models[name].step(dt)


class SimModule:
    dependencies = ()
    optional_dependencies = ()

    def configure(self, cfg):
        pass

    def attach(self, buses):
        self.buses = buses

    def step(self, dt):
        pass

    def command(self, name, value):
        raise ValueError(f"Unknown command: {name}")

    def limits(self):
        return {}

    def status(self):
        return {}


def triangle(elapsed, period=2.0):
    """Normalized triangle wave, starting at its midpoint and rising."""
    phase = (elapsed / period + 0.25) % 1.0
    return 1.0 - 4.0 * abs(phase - 0.5)
