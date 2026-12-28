from ..buses import SimModule


class FixedCharger(SimModule):
    dependencies = ("multiplus",)

    def configure(self, cfg):
        self.fixed_voltage = cfg.get("fixed_voltage", 51.75)
        self.fixed_current = cfg.get("fixed_current", 0.0)

    def step(self, dt):
        self.buses.dc.fixed_current = 0.0

    def status(self):
        return {"enabled": False, "source": "ac.out2", "fixed_voltage": self.fixed_voltage,
                "fixed_current": self.fixed_current, "current": 0.0}
