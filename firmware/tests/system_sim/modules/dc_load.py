from ..buses import SimModule


class DcLoad(SimModule):
    POWER = 18.0

    def step(self, dt):
        bus = self.buses.dc
        bus.load_current = self.POWER / bus.voltage if bus.voltage > 0 else 0.0

    def status(self):
        return {"power": self.POWER, "current": self.buses.dc.load_current}
