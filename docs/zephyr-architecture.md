# Original Zephyr firmware architecture proposal

See the [modular runtime](zephyr-runtime.md) for the current design and default build. This document describes the original fixed-topology demo.

The controller manages the **backup charging branch**. Cerbo GX retains control of the two solar MPPTs. The grid-connected 2 × three-phase system continues to supply site loads. See the [installation overview](system.md).

The design uses one application codebase and a separate build for each board. A small Zephyr Shell command set creates named instances and connects them at runtime. A device automatically provides its own services. The same charger interface can represent one physical charger or a group.

![Runtime configuration, services and signals for the backup branch](diagrams/zephyr-site.svg)

## Six concepts

| Object | Role | Example |
| --- | --- | --- |
| Sensor | Read a typed value with timestamp and quality | `sensor.hall1` in mA, `sensor.enable` as a logical boolean |
| Output | Own a physical actuator with a defined safe state | `relay1`, `relay4` |
| Channel | Represent a communication endpoint | UART, CAN, USB CDC |
| Device | Implement a physical or simulated device and publish its services | `multi` provides `multi.charger` |
| Block | Consume services and signals, optionally provide another service | `backup` aggregates two chargers and provides `backup.charger` |
| Service | Expose a typed operation or protocol endpoint | An implicit charger, a standalone virtual MPPT or Modbus server |

The board exposes useful measurements and actuators. I²C, SPI, ADC and GPIO details stay in the board implementation. The user selects a Hall current sensor without configuring its ADS1115 bus. Devicetree describes wiring, Kconfig includes drivers and sizes pools, and Shell selects instances and bindings. Multiple instances share immutable type definitions and have separate state. The available memory and physical resources bound the instance count.

## Ownership and control

- Creating a device publishes its services automatically. Removing a provider requires detaching its consumers first. The registry rejects duplicate names, incompatible ports and conflicting actuator owners.
- The manager consumes a single charger interface. A group delegates to its members in configured priority order. A direct charger can replace the group in a single-charger installation. Drivers advertise supported operations. A relay-only charger accepts enable commands and cannot promise a programmable current.
- **Remote enable belongs to the charge manager.** On this site a dry contact drives the board sensor. The virtual MPPT exchanges telemetry and limits only. An installation can bind a different boolean source without modifying the charger drivers.
- Alternative limits can come from a Modbus BMS or fixed settings. Fixed limits cannot replace battery protection. Losing a required GX or BMS signal must inhibit charging, with no automatic fallback to fixed limits.
- A control cycle takes a consistent input snapshot, checks validity and age, evaluates the manager and group, then publishes telemetry. GX limits and outbound telemetry are independent messages across cycles. Avoid instantaneous feedback loops. Never drive relays directly from a protocol write.
- For manual generator operation require positive source readiness before charging. A future remote-start device can request startup before readiness. See [generator contact modes](v0.1-generator.md). The simulator injects readiness explicitly.

## Channels and Modbus

Allow a Modbus RTU server on **any compatible, available UART**. Predeclare candidate interfaces per board. Select the channel, framing, unit address and access rules at runtime. The [Zephyr Modbus implementation](https://github.com/zephyrproject-rtos/zephyr/blob/v4.3.0/subsys/modbus/modbus_core.c) builds interface contexts from Devicetree. A UART has one protocol owner. Move Shell and logs before reusing a console UART. Check TTL versus RS-485 wiring and direction control. A shared Modbus client can serve multiple addressed devices. CAN clients share a compatible bitrate and distinct message filters.

Proposed v0.2 example, separate from the runnable PC script. USB CDC carries the console. The internal ESP link and external isolated link each host a server.

```text
vcb create service.modbus_server internal
vcb set internal.channel uart4
vcb set internal.address 1
vcb create service.modbus_server external
vcb set external.channel uart6
vcb set external.address 10
```

## Service maps and per-server Modbus permissions

Every service owns a relative field layout and an optional base offset. This includes implicit services such as `multi.charger` and the aggregate `backup.charger`. A missing offset hides a service from all servers. **Zero is a valid explicit offset.** Use `off` to remove the mapping. The server can still serve other objects when its own status is hidden.

One shared address space uses zero-based decimal addresses. Reject overlapping service windows and offsets that extend beyond 65535. Each server instance owns an independent allowlist. An empty list denies all requests. A rule grants an operation bitmask over an inclusive absolute address range. Bit `n` enables function code `n`. The prototype accepts hexadecimal masks prefixed with `0x` and rejects empty masks and unsupported bits. One rule must cover the entire request within a single mapped service. No stitching across rules, access to holes, partial fields or overflow. A field's intrinsic permissions always apply. An ACL controls access through a server, and does not authenticate individual clients.

The PC model uses sample holding registers. Each charger has status at +0 (read), a two-word measurement at +1 and +2 (read together), and a requested setting at +3 (read/write). The virtual MPPT and manager expose status and a two-word branch current. The server exposes status and its Slave ID. Function codes 3, 6 and 16 mean read holding registers, write one register and write multiple registers. Writes in the eventual driver must validate the full request and values before any side effects. Send authorized requests through the manager and preserve battery and GX limits.

Insert [the ACL example](../firmware/examples/modbus-acl.shell) immediately before `vcb apply` in the site script. The two test server instances are logical endpoints only. No UART is opened. Rule arguments are server, operation mask, first address and last address. Probe arguments are server, function, first address and **word count**.

```text
vcb offset backup.charger 0
vcb grant internal 0x8 0 3
vcb grant internal 0x40 3 3
vcb grant external 0x8 0 2
```

| Probe after apply | Expected decision |
| --- | --- |
| `vcb probe external 3 0 3` | Allow status and complete measurement |
| `vcb probe external 3 0 4` | Deny, address 3 exceeds the range |
| `vcb probe external 6 3 1` | Deny, no write grant |
| `vcb probe internal 6 3 1` | Allow the permission check only |
| `vcb probe internal 16 3 1` | Deny without an explicit FC16 grant |

For example, `vcb grant internal 0x00010040 3 3` allows FC06 and FC16 at address 3 in one rule. The FC03 bit is `0x00000008`. Combining all three gives `0x00010048`.

The simulator can read encoded values with `vcb read <server|-> <address> <count>`. The command selects the server instance by name and checks its FC03 ACL. Use `-` for a local console read without the ACL check. Both forms require an exposed service, complete fields and available values. The simulator uses no RTU transport. A future RTU adapter must check the complete request before per-register callbacks, with the receiving server's ACL. Clients cannot select the server identity in a wire request.

### Arguments and public state

`vcb info` lists each argument's type, limits, explicit-set flag, nullability, default and current value. For a list, limits describe the number of items. An unset nullable reference appears as `null`. Setting a compatible reference to `null` clears it in the draft. Apply still checks all required bindings.

Public state is a typed read-only holding-register field with a current value. Private implementation state remains visible through Shell. Status is 0 for draft and 1 for applied. The branch measurement is available after a sample. Individual charger measurements are unavailable in this demo. A read of an unavailable field fails as a whole.

The original charger fields occupy +0 through +3. Configuration arguments start at +16 and the offset itself is readable at +24. Zero represents an unbound reference or empty array slot. UART and relay references use their numbered hardware channels. Service references use the one-based instance position in `vcb info`. These handles apply to the current in-memory configuration. The measurement uses two words with the high word first.

Set each server's Slave ID with `vcb set <server>.slave_id <1..247>`. The default is 1. The example uses internal ID 1 and external ID 10. The RTU transport will use the ID to select which wire requests the server accepts. It is also readable at service offset +16 when the server map is exposed and the receiving ACL permits the read. Set IDs and resource bindings in the draft through Shell.

```text
vcb sample 1 1 30000 7500
vcb read external 1 2
```

This reads the branch current as holding words 0 and 7500 at addresses 1 and 2. `vcb probe` still checks address permissions without reading values.

Use `vcb write <server> <address> <value>` for a single holding-register write with FC06. The console uses the named server's ACL. Use `-` as the server for a local console write without the ACL check. Both forms require an exposed service, a writable field and a value that meets the same type and range as the draft setter. The only writable argument in this demo is `requested_setting`, a `uint16` from 0 to 65535. It changes simulated configuration state.

```text
vcb write internal 3 42
vcb write - 103 42
```

## Site example · v0.1

The [complete executable Shell configuration](../firmware/examples/site-v01.shell) uses logical UART names for the PC model. The intended mapping follows the [v0.1 PCB](hardware.md).

| Site connection | Binding |
| --- | --- |
| Cerbo GX via J120 and CH340N, GPIO4/5 | `uart1` → `gx`, a virtual MPPT |
| MultiPlus-II via J103, GPIO17/18 and DIR GPIO6 | `uart2` → `multi`, K101 on `relay1` |
| Mean Well on J117 and DC OK on J104 | `aux`, K104 on `relay4`, `sensor.dc_ok` |
| Cerbo dry contact J104 | `sensor.enable` → `manager.enable` |
| Proposed common branch Hall sensor J107 | `sensor.hall1` → `manager.current` |

The following bindings connect the group to its manager and GX.

```text
vcb add backup.chargers multi.charger
vcb add backup.chargers aux.charger
vcb set manager.charger backup.charger
vcb link sensor.enable manager.enable
vcb link sensor.hall1 manager.current
vcb link gx.limits manager.limits
vcb link manager.telemetry gx.telemetry
```

H1 measures the combined backup branch once. Never add the two real solar MPPT currents or count H1 again as an individual charger measurement. Verify GX device discovery, the scope of any current allocation and actual MultiPlus control before enabling hardware. Keep the auxiliary charger off unless its full contribution fits the current and generator power budgets.

## What runs today

The [PC simulation](../firmware/src/main.c) boots Zephyr and accepts the site configuration via Shell. It validates **one specific five-object topology** with optional Modbus policy instances and a simulated charger, offers implicit charger selections, and reports a simulated current comparison. The first member is the priority charger. A simulated sample supplies enable, source readiness, limit and measured current. DC OK is checked as a binding only. The reported state never authorizes hardware.

The general-purpose registry, arbitrary instance graphs, protocol drivers, real-time freshness checks, charge allocation, relay control, Modbus transport and register I/O, configuration persistence and MCU builds remain future work. The proposed runtime should validate a draft before replacing active bindings, retain a safe recovery console and restore only a valid saved configuration.

## Build and test on a Linux PC

Use a Zephyr 4.3.0 west workspace with its Python dependencies, host GCC, CMake, Ninja and dtc. The [native simulator](https://docs.zephyrproject.org/4.3.0/boards/native/native_sim/doc/index.html) runs as a Linux process. From the repository root, activate the Zephyr environment and point ZEPHYR_BASE at its source tree.

```sh
export ZEPHYR_TOOLCHAIN_VARIANT=host
build=$(mktemp -d)
cmake -S firmware -B "$build" -G Ninja -DBOARD=native_sim/native/64 -DBUILD_VERSION=4.3.0 -DVCB_LEGACY_DEMO=ON
cmake --build "$build" -j4
python3 firmware/tests/site.py "$build/zephyr/zephyr.exe"
```

The test sends the example through standard input and checks each Shell reply. It covers missing bindings, duplicate names, a mismatched input, active configuration edits, malformed samples and reset. The six valid samples cover disabled, source absent, zero limit, below limit, exactly at limit and over limit. All numbers are synthetic test values.

For a manual run, start `"$build/zephyr/zephyr.exe"`, enter the non-comment lines from the example one at a time, then run the commands below.

```text
vcb list
vcb info
vcb info gx
vcb info multi.charger
vcb sample 1 1 30000 15000
vcb sample 0 1 30000 15000
vcb reset
```

The `vcb info` commands show port direction and type, configured arguments, service register layouts and typed simulation state. Register addresses are absolute and zero-based when the service offset is set. `address=off` means the service has no offset. `modbus=none` marks an argument with no register binding. Register layouts show metadata only.

The sample arguments are logical enable, simulated source readiness, allocated current in mA and measured branch current in mA. Reset clears the RAM-only model. Stop the process with Ctrl+C.

## Venus OS demo

[Diagram of the running configuration](diagrams/zephyr-loaded.svg)

The native build emits synthetic VE.Direct text frames on a second pseudo-terminal. The Shell stays on the console. The frame uses a simulated 48 V solar charger identity with serial `VCBSIM0001`. Its current comes from the Hall reading passed to `vcb sample`. The voltage is fixed at 52.8 V. The PV voltage and power fields are synthetic.

```text
Zephyr Shell → simulated Hall sample → native UART PTY
             → host serial bridge → QEMU USB serial → Venus OS VE.Direct → D-Bus
```

Connect the native UART PTY printed as `uart_1` to an external QEMU character socket with `socat`. Expose the socket to the guest with QEMU `usb-serial`. This emulates an FTDI adapter. The physical board uses CH340N. To update the simulated current after applying the site script, enter `vcb sample 1 1 30000 15000`. Inspect the device with serial `VCBSIM0001` on Venus OS D-Bus under `com.victronenergy.solarcharger.*`.

The demo exercises outbound VE.Direct telemetry. Receiving DVCC commands and controlling real chargers remain future work.

The bench used a host-only TAP bridge without NAT. The host bridge was 192.168.237.1/24 and the guest was 192.168.237.2/24. Venus OS 3.87 returned HTTP 200 for `/gui-v2/`. On D-Bus, the actual VE.Direct driver registered `com.victronenergy.solarcharger.ttyUSB0` for `VCBSIM0001`. Its readings tracked 15.0 A, 7.5 A and 15.0 A at 52.8 V as the Shell samples changed.

A minimal HEX exchange accompanies the text stream. The ping identifies application firmware. The demo supplies a zero warning bitmap and rejects unsupported register access. See the [BlueSolar VE.Direct HEX protocol](https://www.victronenergy.nl/upload/documents/BlueSolar-HEX-protocol.pdf).


### Simulated charger and Hall input

Insert [the simulated charger setup](../firmware/examples/sim-charger.shell) after the site and ACL commands and before applying the configuration. The simulated instance provides `sim.charger` to the group and `sim.hall` to the manager. The two other charger models contribute no current in this preset.

The default simulated setpoint is 7500 mA. The Hall reading holds each phase for two seconds in a repeating sequence of 7500, 7575, 7500 and 7425 mA. The simulation reserves headroom for the positive peak when a lower limit applies. A disabled manager or missing source gives zero current. The manager and the virtual MPPT report the Hall reading. No charger receives physical commands.

```text
vcb sample 1 1 30000 0
vcb info sim
vcb info manager
vcb info gx
vcb write internal 303 12000
```

With `sim.hall` connected, the fourth sample argument is accepted for compatibility and the live Hall reading supplies the measurement. The last command changes the simulated setpoint via the internal server's FC06 ACL. The output is visible in the typed I/O display and Venus OS.
The Venus OS demo driver reports the observed waveform rounded to 0.1 A. The Shell preserves the Hall reading in milliamps.
