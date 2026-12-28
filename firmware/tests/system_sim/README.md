# Venus OS system simulation

The system runs in one Python process on Venus OS. It publishes simulated Pylontech and MultiPlus services on D-Bus, serves a private HTTP UI and answers the Zephyr simulator over the second USB serial adapter. The MultiPlus model receives its targets over VE.Bus settings 2 and 4. In the Venus guest, it also verifies that those settings match the acknowledged DVCC link values on the virtual MPPT. The web and CLI can change generator and battery settings.

| Module | Model |
| --- | --- |
| `central` | 230 V at 50 Hz with a ±0.05 Hz triangular variation. An input demand above 13 A latches the generator off. An explicit start clears the latch |
| `battery_bms` | 15-series battery, 100 Ah and 75% initial SOC by default. Cell voltage varies linearly from 2.90 to 3.45 V. Charge and discharge are limited to 30 A with SOC cutoff at the relevant endpoint |
| `multiplus` | VE.Bus charger with AC input or inverter when AC input is off. Charger current varies by ±0.5 A over two seconds around the target, subject to the model's BMS and AC input limits. AC outputs are unloaded |
| `dc_load` | Constant 18 W demand. Positive battery current means net charging |
| `fixed_charger` | Disabled AC out2 placeholder with fields for future voltage and current |

VE.Bus uses 20 ms serial ticks. The model and D-Bus update every 100 ms. The HTTP server runs in a separate thread. A runtime lock protects model updates and web snapshots. The guest requires its existing Python D-Bus and GLib bindings. The model, VE.Bus codec, HTTP server and CLI use the Python standard library.

## Run MultiPlus directly from Zephyr

Build the firmware for `native_sim/native/64`. From the repository root, start
Zephyr with the standalone VE.Bus example:

```sh
west build -b native_sim/native/64 firmware -d build-vcb
VCB_CONFIG="$PWD/firmware/examples/vebus-multiplus.conf" \
  build-vcb/zephyr/zephyr.exe -rt -uart_stdinout
```

In another terminal, pass the PTY printed for `modbus_uart2` to the simulator:

```sh
python3 firmware/tests/vebus_sim.py /dev/pts/N
```

Zephyr sends the charge targets directly. Run `show info multi` in the
Zephyr shell to see the simulated readings. The simulator logs the settings it
receives on VE.Bus. This mode needs only Python and the Zephyr build.

Run `python3 firmware/tests/vebus_telemetry.py build-vcb/zephyr/zephyr.exe`
to check voltage, frequency, power and SOC over the simulated serial link.

## Run with Venus OS and DVCC

The QEMU guest needs two USB serial adapters. Connect the first to Zephyr's
virtual MPPT over VE.Direct and the second to its MultiPlus driver over VE.Bus.
Give the guest a persistent disk overlay and an isolated network. The
installer expects an already logged-in shell on the QEMU serial console.

1. Wait for the Venus OS GUI to come up. Run `python3 firmware/tests/system_sim/install-venus.py /path/to/venus.sock`. This replaces the previous simulated battery process, releases `ttyUSB1` from the guest's serial-starter and starts the system simulator. Existing `/data/system_sim/config.json` is reused.
2. Start a Zephyr configuration that routes `virtual_mppt` DVCC outputs to `charge_manager` and its `vebus_multiplus` charger. Route the MultiPlus DC readings back to the virtual MPPT. The DVCC control loop requires a runtime with those connections. Use separate UARTs for VE.Bus and any Modbus server.
3. Open the simulator on guest port 8088. In Venus OS enable DVCC, select the simulated BMS and set a charge-current limit. Use `show info` in Zephyr to inspect the virtual MPPT limits and the MultiPlus feedback. At a 5 A target, expect approximately 4.5–5.5 A in the simulator.

After a VM restart, run the installer again to start the process with the persisted configuration.

## Configuration and CLI

The configuration file is `/data/system_sim/config.json`. Saved battery SOC is the initial SOC on process start. Configuration changes through the web and CLI are applied immediately. The generator's latched-off state is saved as `central.on = false`. Edit efficiency values or the optional `fixed_charger` entry in the local file while the simulator is stopped.

```sh
python3 /data/system_sim/cli.py status
python3 /data/system_sim/cli.py central off
python3 /data/system_sim/cli.py battery capacity 100
python3 /data/system_sim/cli.py battery soc 75
python3 /data/system_sim/cli.py central on
```

The HTTP API provides `GET /`, `GET /api/status`, `GET /api/config`, `POST /api/central`, `POST /api/battery` and `POST /api/config`. Writable settings are `central.on`, `battery.capacity_ah` and `battery.soc`. The latter two are in Ah and percent.

Run the model, VE.Bus framing and HTTP tests from the repository with `python3 firmware/tests/test_system_sim.py`. The generator overload test uses low simulated conversion efficiency to create a demand above 13 A while keeping the battery current within its 30 A limit.
