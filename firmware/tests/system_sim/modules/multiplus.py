from ..buses import SimModule, triangle


class MultiPlus(SimModule):
    dependencies = ("central", "dc_load")
    NAME = "com.victronenergy.vebus.vcbsim"

    def configure(self, cfg):
        self.charger_efficiency = cfg.get("charger_efficiency", 0.95)
        self.inverter_efficiency = cfg.get("inverter_efficiency", 0.95)
        self.target_voltage = self.target_current = self.ac_limit = 0.0
        self.last_request = None
        self.elapsed = 0.0
        self.mode = "inverter"
        self.require_dvcc = False
        self.dvcc = None

    def vebus_setting(self, setting, value):
        if setting == 2:
            self.target_voltage = value / 100.0
        elif setting == 4:
            self.target_current = float(value)
        elif setting == 6:
            self.ac_limit = value / 10.0

    def observe_dvcc(self, mode, voltage, current):
        self.dvcc = (int(mode), float(voltage), float(current), self.elapsed + 4)

    def dvcc_authorized(self):
        if not self.require_dvcc:
            return True
        if self.dvcc is None:
            return False
        mode, voltage, current, expires = self.dvcc
        # Current settings on the existing VE.Bus peer are whole amps.
        return (self.elapsed < expires and mode & 0x0c != 0
                and abs(self.target_voltage - voltage) <= 0.02
                and abs(self.target_current - current) <= 0.51)

    def step(self, dt):
        self.elapsed += dt
        dc, ac = self.buses.dc, self.buses.ac
        central = self.buses.central
        battery = self.buses.battery
        fresh = self.last_request is not None and self.elapsed - self.last_request < 3.0
        dc.charger_current = 0.0
        if central.on:
            volts = dc.voltage
            current = 0.0
            if (fresh and self.dvcc_authorized() and self.target_current > 0 and volts <= self.target_voltage
                    and volts > 0):
                current = max(0.0, self.target_current + 0.5 * triangle(self.elapsed))
                current = min(current, battery.limits()["charge_a"])
                if self.ac_limit:
                    current = min(current, self.ac_limit * central.VOLTAGE
                                  * self.charger_efficiency / volts)
            if central.supply(current * volts / self.charger_efficiency):
                dc.charger_current = current

        self.mode = "charger" if central.on else "inverter"
        inverter_available = battery.limits()["discharge_a"] > 0
        out1_live = central.on or inverter_available
        ac.out1.voltage = central.VOLTAGE if out1_live else 0.0
        ac.out1.frequency = (ac.input.frequency if central.on else
                             50.0 + 0.05 * triangle(self.elapsed)) if out1_live else 0.0
        ac.out2.voltage = ac.input.voltage
        ac.out2.frequency = ac.input.frequency
        # Both outputs have zero load in this scenario.
        ac.out1.current = ac.out1.power = ac.out2.current = ac.out2.power = 0.0
        dc.inverter_current = (ac.out1.power / (dc.voltage * self.inverter_efficiency)
                               if self.mode == "inverter" and out1_live else 0.0)

    def values(self):
        dc, ac = self.buses.dc, self.buses.ac

        def period(hz):
            return round(100000.0 / hz) if hz > 0 else 0

        return {
            0: round(ac.input.voltage * 100), 1: round(ac.input.current * 100),
            2: round(ac.out1.voltage * 100), 3: round(ac.out1.current * 100),
            4: round(dc.voltage * 100), 5: round(dc.charger_current * 10),
            7: period(ac.out1.frequency), 8: period(ac.input.frequency),
            13: round(dc.soc * 200), 14: round(ac.out1.power),
            15: round(ac.input.power),
        }

    def status(self):
        dc, ac = self.buses.dc, self.buses.ac
        return {
            "mode": self.mode, "target_voltage": self.target_voltage,
            "target_current": self.target_current, "ac_input_limit": self.ac_limit,
            "dvcc_authorized": self.dvcc_authorized(),
            "charger_current": dc.charger_current, "ac_in_current": ac.input.current,
            "ac_out1_power": ac.out1.power, "ac_out2_power": ac.out2.power,
            "ac_out1_frequency": ac.out1.frequency,
        }

    def dbus_values(self):
        dc, ac = self.buses.dc, self.buses.ac
        return {
            "/State": 3 if dc.charger_current > 0 else 9 if self.mode == "inverter" and ac.out1.voltage else 0,
            "/Ac/ActiveIn/Connected": int(self.mode == "charger"),
            "/Ac/ActiveIn/L1/V": ac.input.voltage,
            "/Ac/ActiveIn/L1/I": ac.input.current,
            "/Ac/ActiveIn/L1/P": ac.input.power,
            "/Ac/Out/L1/V": ac.out1.voltage,
            "/Ac/Out/L1/I": ac.out1.current,
            "/Ac/Out/L1/P": ac.out1.power,
            "/Ac/Out/L1/F": ac.out1.frequency,
            "/Dc/0/Voltage": dc.voltage,
            "/Dc/0/Current": dc.charger_current - dc.inverter_current,
            "/Soc": dc.soc * 100,
        }
