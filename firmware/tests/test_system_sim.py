import json
from pathlib import Path
import tempfile
import unittest
from urllib.error import HTTPError
from urllib.request import Request, urlopen

from system_sim.system import System
from system_sim.vebus.codec import encode, parse, sync_frame
from system_sim.web import serve


class SystemTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "config.json"
        self.model = System(self.path)
        self.multi = self.model.models.models["multiplus"]

    def set_target(self, current, voltage=5175):
        for setting, value in ((2, voltage), (4, current)):
            message = bytes.fromhex("8383fe0000e63703") + bytes((setting,)) + value.to_bytes(2, "little")
            frame = encode(message)
            self.model.peer.feed(frame[:5])
            self.model.peer.feed(frame[5:])

    def test_battery_linearity_and_charge_integration(self):
        self.model.update({"battery": {"capacity_ah": 100, "soc": 0}})
        self.assertAlmostEqual(self.model.status()["battery"]["voltage"], 43.5)
        self.model.step(10)
        self.assertEqual(self.model.status()["battery"]["current"], 0)
        self.model.update({"battery": {"soc": 100}})
        self.assertAlmostEqual(self.model.status()["battery"]["voltage"], 51.75)
        self.assertEqual(self.model.buses.battery.limits()["charge_a"], 0)
        self.set_target(10)
        self.model.step(0)
        self.assertEqual(self.multi.status()["charger_current"], 0)
        self.model.update({"battery": {"soc": 75}})
        start = self.model.buses.dc.soc
        self.model.step(.1)
        self.assertAlmostEqual(self.model.buses.dc.soc - start,
                               self.model.buses.dc.current * .1 / 360000.0)

    def test_generator_trip_and_restart(self):
        self.multi.charger_efficiency = 0.4  # Fault injection creates >13 A with this battery.
        self.set_target(30)
        self.model.step(.1)
        self.assertEqual(self.multi.mode, "inverter")
        self.assertTrue(self.model.buses.central.overload)
        self.assertFalse(self.model.buses.central.on)
        self.assertFalse(json.loads(self.path.read_text())["central"]["on"])
        self.set_target(0)
        self.model.step(.1)
        self.assertFalse(self.model.buses.central.on)
        self.model.update({"central": {"on": True}})
        self.assertFalse(self.model.buses.central.overload)
        self.assertTrue(self.model.buses.central.on)

    def test_current_and_frequency_oscillation(self):
        self.set_target(5)
        self.model.step(.5)
        peak = self.multi.status()["charger_current"]
        hz = self.model.status()["central"]["frequency"]
        self.model.step(1)
        self.assertAlmostEqual(peak, 5.5)
        self.assertAlmostEqual(self.multi.status()["charger_current"], 4.5)
        self.assertAlmostEqual(hz, 50.05)
        self.assertAlmostEqual(self.model.status()["central"]["frequency"], 49.95)
        self.model.step(3)
        self.assertEqual(self.multi.status()["charger_current"], 0)

    def test_guest_requires_matching_dvcc(self):
        self.multi.require_dvcc = True
        self.set_target(5)
        self.model.step(0)
        self.assertEqual(self.multi.status()["charger_current"], 0)
        self.multi.observe_dvcc(13, 51.75, 4)
        self.model.step(0)
        self.assertEqual(self.multi.status()["charger_current"], 0)
        self.multi.observe_dvcc(13, 51.75, 5)
        self.model.step(0)
        self.assertAlmostEqual(self.multi.status()["charger_current"], 5)

    def test_dc_load_and_fixed_stub(self):
        self.model.update({"central": {"on": False}})
        for soc in (20, 75):
            self.model.update({"battery": {"soc": soc}})
            self.model.step(0)
            bus = self.model.buses.dc
            self.assertAlmostEqual(bus.load_current * bus.voltage, 18)
            self.assertAlmostEqual(bus.power, -18)
            self.assertEqual(self.multi.mode, "inverter")
            self.assertEqual(self.model.buses.ac.out2.voltage, 0)
        fixed = self.model.status()["fixed_charger"]
        self.assertFalse(fixed["enabled"])
        self.assertEqual(fixed["current"], 0)
        config = self.model.settings()
        config["modules"].remove("fixed_charger")
        self.path.write_text(json.dumps(config))
        self.assertNotIn("fixed_charger", System(self.path).status())

    def test_codec(self):
        frame = encode(bytes.fromhex("8383fe0000e630000405"))
        reply = parse(self.model.peer.feed(frame))
        self.assertEqual(reply[4:7], b"\x00\xe6\x85")
        self.assertEqual(len(reply[7:]), 6)
        broken = frame[:4] + bytes((frame[4] ^ 1,)) + frame[5:]
        self.assertFalse(self.model.peer.feed(broken))
        self.assertEqual(sync_frame(1)[2], 0xfd)
        stuffed = bytes.fromhex("8383fe0000e6370304faff")
        self.assertEqual(parse(encode(stuffed)), stuffed)

    def test_http_and_persistence(self):
        server = serve(self.model, "127.0.0.1", 0)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        base = f"http://127.0.0.1:{server.server_port}"

        def post(path, value):
            payload = json.dumps(value).encode()
            with urlopen(Request(base + path, payload, {"Content-Type": "application/json"}), timeout=2) as res:
                return json.load(res)

        self.assertEqual(post("/api/battery", {"capacity_ah": 120, "soc": 80})["battery"]["soc"], 80)
        self.assertEqual(post("/api/central", {"on": False})["multiplus"]["mode"], "inverter")
        self.assertEqual(System(self.path).status()["battery"]["capacity_ah"], 120)
        with self.assertRaises(HTTPError) as denied:
            post("/api/config", {"multiplus": {"target_current": 20}})
        self.assertEqual(denied.exception.code, 400)
        denied.exception.close()


if __name__ == "__main__":
    unittest.main()
