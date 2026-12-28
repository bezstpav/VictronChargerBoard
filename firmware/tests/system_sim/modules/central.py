from ..buses import SimModule, triangle


class Central(SimModule):
    VOLTAGE = 230.0
    CURRENT_LIMIT = 13.0

    def configure(self, cfg):
        self.on = cfg.get("on", True)
        self.overload = False
        self.elapsed = 0.0

    def step(self, dt):
        self.elapsed += dt
        port = self.buses.ac.input
        port.voltage = self.VOLTAGE if self.on else 0.0
        port.frequency = 50.0 + 0.05 * triangle(self.elapsed) if self.on else 0.0
        port.current = port.power = 0.0
        self.buses.ac.available_power = port.voltage * self.CURRENT_LIMIT

    def supply(self, power):
        port = self.buses.ac.input
        if not self.on:
            return False
        current = power / port.voltage if port.voltage else 0.0
        if current > self.CURRENT_LIMIT:
            self.overload = True
            self.on = False
            self.step(0)
            return False
        port.current, port.power = current, power
        return True

    def command(self, name, value):
        if name != "on" or type(value) is not bool:
            raise ValueError("central.on must be a boolean")
        self.on = value
        if value:
            self.overload = False
        self.step(0)

    def limits(self):
        return {"current_a": self.CURRENT_LIMIT}

    def status(self):
        port = self.buses.ac.input
        return {
            "on": self.on, "available": self.on, "voltage": port.voltage,
            "frequency": port.frequency, "current": port.current,
            "power": port.power, "overload": self.overload,
        }
