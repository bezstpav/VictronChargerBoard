from ..buses import SimModule


class BatteryBms(SimModule):
    dependencies = ("multiplus", "dc_load")
    optional_dependencies = ("fixed_charger",)
    NAME = "com.victronenergy.battery.vcbsim"
    CELLS = 15
    EMPTY_CELL = 2.90
    FULL_CELL = 3.45
    CURRENT_LIMIT = 30.0

    def configure(self, cfg):
        self.capacity = cfg.get("capacity_ah", 100.0)
        self.soc = cfg.get("soc", 75.0) / 100.0

    def attach(self, buses):
        super().attach(buses)
        self.publish_state()

    def publish_state(self):
        bus = self.buses.dc
        bus.soc = self.soc
        bus.voltage = self.CELLS * (self.EMPTY_CELL + (self.FULL_CELL - self.EMPTY_CELL) * self.soc)
        bus.discharge_available = self.soc > 0

    def limits(self):
        return {
            "charge_a": self.CURRENT_LIMIT if self.soc < 1 else 0.0,
            "discharge_a": self.CURRENT_LIMIT if self.soc > 0 else 0.0,
            "charge_v": self.CELLS * self.FULL_CELL,
            "low_v": self.CELLS * self.EMPTY_CELL,
        }

    def step(self, dt):
        bus = self.buses.dc
        limits = self.limits()
        demand = bus.charger_current + bus.fixed_current - bus.load_current - bus.inverter_current
        current = max(-limits["discharge_a"], min(demand, limits["charge_a"]))
        if dt > 0:
            amp_hours = self.capacity * 3600.0 / dt
            current = max(-self.soc * amp_hours, min(current, (1 - self.soc) * amp_hours))
            self.soc = min(1.0, max(0.0, self.soc + current / amp_hours))
        bus.current = current
        self.publish_state()
        bus.power = bus.voltage * current

    def command(self, name, value):
        if name == "capacity_ah":
            self.capacity = value
        elif name == "soc":
            self.soc = value / 100.0
            self.publish_state()
        else:
            super().command(name, value)

    def status(self):
        bus = self.buses.dc
        return {"capacity_ah": self.capacity, "soc": self.soc * 100,
                "cell_voltage": bus.voltage / self.CELLS, "voltage": bus.voltage,
                "current": bus.current, "power": bus.power, **self.limits()}

    def dbus_values(self):
        bus = self.buses.dc
        limits = self.limits()
        return {
            "/Soc": self.soc * 100,
            "/Dc/0/Voltage": bus.voltage,
            "/Dc/0/Current": bus.current,
            "/Dc/0/Temperature": 25.0,
            "/Info/MaxChargeVoltage": limits["charge_v"],
            "/Info/MaxChargeCurrent": limits["charge_a"],
            "/Info/MaxDischargeCurrent": limits["discharge_a"],
            "/Info/BatteryLowVoltage": limits["low_v"],
            "/InstalledCapacity": self.capacity,
            "/System/MinCellVoltage": bus.voltage / self.CELLS,
            "/System/MaxCellVoltage": bus.voltage / self.CELLS,
            "/Io/AllowToCharge": int(limits["charge_a"] > 0),
            "/Io/AllowToDischarge": int(limits["discharge_a"] > 0),
        }
