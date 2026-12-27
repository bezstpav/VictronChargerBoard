# Zephyr modular runtime

The runtime builds the graph from a startup file or directly from Zephyr Shell. Each module has its own source file, an initialization routine, a step routine and an instance mapping. The lifecycle supports optional create, init, step, stop, destroy and info callbacks; `rt_parse_type()` accepts `bool`, `uint16`, `uint32`, `int32` and aliases `u16`, `u32`, `i32`; port counts and field names are fixed from create to destroy. The same module interface serves the charger models, `charge_manager`, `charger_dynamic`, `charger_static`, `vebus_multiplus`, dynamic `alu` (min/max/sum/and/or with positional `op count [type]`), standalone typed `modbus_value_*` values, `const_*` constants and the `min`, `max` and `clamp` unsigned 32-bit math modules. `clamp` links only its input value and output; its lower and upper bounds are live `min`/`max` arguments. Dynamic limits belong in separate math blocks, not clamp input links. Instance IDs are paths such as `backup/aux`. A child is created with `child create <parent> <name> <charger-type>`, for example `child create backup aux charger_dynamic`. Parent-child ownership is limited to one level; `rt_apply()` rebuilds each node's `next` chain from the path hierarchy and `rt_next_node()` returns the referenced node or NULL at the end. A link connects typed scalar leaves or whole fixed records with matching leaf names and types. Use `parent.out.*` to connect a parent output to a child input explicitly.

Starting the simulation allocates one `rt_value` for each output and resolves every connected input directly to its source output's address. An unlinked input is NULL. The resulting pointers remain fixed while the graph runs, so no per-tick input copies or source-target binding tables are needed. Output values are allocated exactly for the current graph, with a validation cap of 192. Every 100 ms the runtime executes every node exactly once in configuration order. Feedback edges therefore observe the value from the previous pass. There is no dependency sort or phase scheduler. Validation rejects incompatible ports, overlapping input bindings and duplicate targets.

Values use a union for bool, uint16, uint32 and int32. `rt_node.params` points to an array allocated to exactly `field_count * sizeof(union rt_value)` at `object create`; entries are initialized to their field defaults. `rt_state` holds only the resolved mapping, while the module instance pointer lives in `rt_node.instance_data`. The node and complete runtime graph are passed explicitly to init and step. The module kind declares its exact `data_size`; `rt_apply()` allocates the summed aligned instance data exactly, capped at 1024 bytes. `rt_io_get()` returns an IO view with value pointer, type and direction and `rt_typed_io()` checks them. Init uses it to store concrete `bool *`, `uint32_t *` or `int32_t *` references. Init and step return the global numeric statuses `RT_OK`, `RT_INVALID_MAPPING`, `RT_INVALID_DATA` or `RT_NO_MEMORY`. An error leaves the graph STOPPED and the command layer translates the status. `step()` receives the immutable node and the complete `rt_runtime`, including `ticks`; instance data is read from `node->instance_data`. It runs once per tick without phase dispatch. Before the nodes run, `runtime.flags` receives `RT_EVENT_500MS`, `RT_EVENT_1S`, `RT_EVENT_2S` and `RT_EVENT_5S` at the corresponding 100 ms tick boundaries. The flags remain latched for the next 100 ms interval and are overwritten at the next tick; they are cleared on stop or apply. ARG writes set one global `runtime.arg_changed` flag and the first tick after apply starts with it set. `const_*` copies its same-name ARG→OUT pair only in that tick. `modbus_value_*` has ARG `default`, `min`, `max` and one OUT `value`, no step and no instance data; init clamps the default into OUT and Modbus writes OUT directly afterwards within the configured range. The runtime clears the flag after the complete tick. There are no per-ARG updated flags. There is no separate availability byte or hidden history. Runtime validity of a measurement must be an explicit value such as `telemetry.valid`. The generic `rt_reading` representation is created only for Shell and monitor output.

The control and VE.Direct paths use integer arithmetic and graph-sized storage. Configuration arrays for nodes, links, exposures and servers are allocated exactly as objects are created and freed on delete or replacement; UART channels are a fixed firmware table. Parameter arrays are allocated once at `object create` to their exact size. The runtime executes directly against `draft`; there is no running-config copy. On graph start, states, the exact per-node port map, output values, Modbus bindings and instance data are allocated exactly for the current nodes; only output values keep a validation cap. On the 64-bit host `rt_node` is 104 bytes, `rt_state` is 8 bytes, `rt_config` is 40 bytes and the complete `rt_runtime` is 56 bytes. BSS is 22592 bytes. The default graph allocates 220 bytes of parameters and 288 bytes of module instance data: manager 48, dynamic charger 24, simulated charger 56, MPPT 56, two min blocks 24 each and two clamp blocks 24 each. Each `const_*` instance uses 8 bytes; `modbus_value_*` uses no instance data. Clamp uses the same 24-byte math state but keeps its bounds in arguments rather than input pointers. The VE.Direct control and measurement snapshots occupy 44 bytes. A field descriptor is 40 bytes on this host and contains no Modbus address. Atomic Modbus writes validate the full request twice instead of staging a per-node candidate copy. An STM32 port must replace the native PTY and POSIX configuration storage backends and provide exact-size allocation; this host-only memory measurement is not a target build report.

## Backup charging demo

```mermaid
flowchart LR
    ENABLE["plc_enable"]
    CURRENT["plc_current"]
    VOLTAGE["plc_voltage"]
    CurrentMin["min gx_current"]
    CurrentLimit["clamp gx_current_limit<br/>0..60 A"]
    VoltageMin["min gx_voltage"]
    VoltageLimit["clamp gx_voltage_limit<br/>0..52.4 V"]
    Manager["charge_manager backup"]
    Child["charger_dynamic backup/aux"]
    Sim["ideal simulated_charger sim"]
    MPPT["virtual_mppt gx"]
    Valid["const gx_valid"]
    Modbus["Modbus RTU"]
    Venus["Cerbo GX / Venus OS"]

    ENABLE -->|enable| Manager
    CurrentLimit -->|setpoint_i| Manager
    VoltageLimit -->|setpoint_u| Manager
    Manager -.->|child ops| Child
    Child -->|target_i| Sim
    Child -->|target_u| Sim

    CURRENT --> CurrentMin
    MPPT -->|DVCC current limit| CurrentMin
    CurrentMin --> CurrentLimit
    CurrentLimit -->|current setpoint| Sim
    CurrentLimit -->|applied current| MPPT

    VOLTAGE --> VoltageMin
    MPPT -->|DVCC voltage limit| VoltageMin
    VoltageMin --> VoltageLimit
    VoltageLimit -->|voltage limit| Sim
    VoltageLimit -->|applied voltage| MPPT

    Sim -->|measured current| MPPT
    Sim -->|measured voltage| MPPT
    Valid -->|telemetry valid| MPPT

    Sim -->|FC03/04 current and voltage| Modbus
    CurrentLimit -->|FC04 current limit| Modbus
    VoltageLimit -->|FC04 voltage limit| Modbus
    ENABLE & CURRENT & VOLTAGE <-->|writable OUT values| Modbus
    MPPT -->|VE.Direct text and HEX| Venus
    Venus -->|VE.Direct HEX limits| MPPT
```

[The startup configuration](../firmware/examples/modular-site.conf) defines this demo. The effective current is `CLAMP(MIN(plc_current, GX DVCC current), 0, 60 A)` and the effective voltage is `CLAMP(MIN(plc_voltage, GX DVCC voltage), 0, 52.4 V)`. These clamped values directly drive the simulated charger setpoints and limits. `charge_manager` receives enable and the clamped setpoints, applies its own `max_u_mV`/`max_i_mA` and optional `rise_i_ma`, then calls each direct child charger through `rt_next_node()`. `rise_i_ma=0` means immediate change; the default is 500 mA/s and the target rises by at most that amount at each 1 s boundary, while reductions are immediate. `charger_dynamic` clamps the target by its own maxima and publishes target outputs. `charger_static` has only an enable output: after `delayed_on` it enables, reads `feedback_u_mV`/`feedback_i_mA`, detects CC/CV from the voltage threshold and keeps recalculated `limit_u`/`limit_i` internally without target outputs. The manager offers the remaining current budget to each child in `next` order. `set_target()` returns the accepted voltage and current through in/out pointers; accepted current is subtracted before the next child is offered. Current distribution therefore follows child order, with each charger bounded by its own limits. The simulated VE.Direct source is a backup branch in the [installation overview](system.md).

The `gx_current` and `gx_voltage` blocks take the minimum of each local and remote limit, followed by the two clamp blocks. The virtual MPPT accepts VE.Direct HEX register `0x2015` (`un16`, 0.1 A) as its current limit and `0x2001` (`un16`, 0.01 V) as its charge voltage set-point. Readback reports the effective clamped limits. Text `V` and `I`, HEX charger voltage `0xEDD5` (0.01 V) and charger current `0xEDD7` (0.1 A) all come from the measured charger outputs. `PPV` uses the live V/I product with a 64-bit intermediate. `VPV` remains a synthetic 64 V and the historical yield counters remain zero because this block models a charger, not a physical PV array. A fresh remote voltage command produces state 252 (external control); current-only control retains the local voltage and the internal charging state.

External current control is fail-safe: a missing or stale command makes the current limit zero after 60 seconds. Voltage control is optional until its first command, so current-only DVCC works. Once voltage is controlled, its independent 60-second expiry forces both voltage and current to zero. Returning to stand-alone clears both remote commands and restores the local limits. Physical charger and BMS drivers, board deployment and physical UART settings remain future work.

Inspect the requested and measured values with `show info backup` and `show info sim`. In Venus OS, `/Link/ChargeCurrent` and `/Link/ChargeVoltage` report the effective limits, `/Dc/0/Current` and `/Dc/0/Voltage` report measured values, `/Yield/Power` reports calculated power and `/State` reports the charger state.

SOC is not defined for a SmartSolar MPPT on VE.Direct. The text `SOC` field belongs to BMV/SmartShunt devices and `com.victronenergy.solarcharger` has no standard `/Soc` path. The MPPT therefore does not emit a fictitious SOC. The QEMU harness can instead install a separate managed battery service, `com.victronenergy.battery.vcbsim`, which publishes 75% SOC and BMS charge limits through Venus D-Bus. This is a Venus-side simulation component, not an MPPT VE.Direct extension or part of the STM32 runtime.

## Shell commands

Commands use full paths. Stop the simulation with `sim stop` before editing the graph. Use `sim start` to resolve and initialize the new graph. Live parameters can also be updated while the graph runs. `config validate` checks the draft and `config save` writes the validated draft graph and serial settings directly as replayable commands, without a full-config copy or merge. ARG values equal to their module defaults are omitted. While stopped it saves immediately. While running it coalesces requests and saves once after the next complete cycle, still under the runtime lock. Asynchronous write failures are logged. Restarting loads the saved file and starts the graph. Channels are a fixed firmware table addressed only by index. Their type is fixed and cannot be changed at runtime:

| Index | Name | Type |
| ---: | --- | --- |
| 0 | `uart1` | `UART` |
| 1 | `uart2` | `RS485` |
| 2 | `uart6` | `RS485` |

A type is always exactly one bit. Compatibility uses a bit mask:

```c
rt_channel_type_supports(index, RT_CHANNEL_UART | RT_CHANNEL_RS485)
```

Components claim a channel by index before use; a conflicting owner is rejected. They configure only the channel's UART settings; Modbus selects its channel by index and sets 19200 8N1. Each Modbus RTU server stores a channel index and owns its slave ID. Server settings and configuration save are Shell operations, not Modbus registers. Exposed fields are readable/writable regardless of which server receives the request. One physical UART belongs to one channel and one server can claim that channel. Changes to the channel assignment and slave ID take effect after saving and restarting.

| Command | Purpose |
| --- | --- |
| `object types`, `object list`, `object create <path> <type>` | Inspect object types and create root instances |
| `child create <parent> <name> <charger-type>` | Create a charger child under an existing parent |
| `object set <path> <parameter> <value>`, `object delete <path>` | Change draft configuration |
| `link connect <source> <input>`, `link disconnect <input>`, `link list [path]` | Manage draft links |
| `modbus expose <path\|wildcard> [start]`, `modbus unexpose <path\|wildcard>` | Immediately expand and publish I/O or ARG paths, or remove exposures |
| `channel count`, `channel list`, `channel info <index>` | Inspect the fixed channel table |
| `channel claim <index> <owner>`, `channel free <index>` | Claim or release a channel |
| `channel set <index> <baudrate\|mode> <value>` | Change UART settings of a channel |
| `modbus server add <name> <channel-index>` | Bind an RTU server to a fixed channel index |
| `modbus server set <name> <channel\|slave_id> <value>`, `modbus server delete <name>` | Configure a server for startup; channel is a numeric index |
| `modbus read <input\|holding> <address> <count>`, `modbus write <address> <word...>` | Read the exposed I/O map or write exposed ARG and OUT values locally |
| `show info [path]`, `show objects`, `show links` | Show aligned port and parameter tables, list instances or inspect links |
| `sim start`, `sim stop`, `sim status`, `sim order` | Run or stop the graph, show its state, or list nodes in execution order |
| `show running-config`, `show startup-config`, `config validate`, `config save` | Inspect, validate or persist commands |
| `monitor [--interval ms] [wildcard]` | Display a live table of matching I/O paths |

Use Tab to complete command names, subcommands and available I/O ports. With `VCB_EXTENDED_COMPLETION`, Tab also completes output→input paths for `link connect`, inputs for `link disconnect`, actual ARG names for `object set` and server fields. Disable that option to retain only basic dynamic-name completion. `VCB_MONITOR` controls the monitor renderer and its work queue. Both options are in the Victron Charger Board menu in menuconfig; Zephyr's existing `SHELL_TAB`, `SHELL_HISTORY` and `SHELL_HELP` options control their respective features independently. Use the arrow keys to navigate history and edit the command line. Commands support `-h` and `--help`. The built-in `select` command opens a command subtree. Alt+R restores the root.

`monitor` refreshes in place every 1000 ms by default. The pattern is a path wildcard such as `sim.out.*` or `backup.*.budget_mA`; the default is `*`. On every refresh the runtime walks the current graph, applies `rt_path_match()` and renders matching I/O rows directly as a table. No path list or value snapshot is stored. Use `+` to refresh faster, `-` to refresh slower and `q` or Ctrl+C to return to the shell. The native_sim shell keeps a TTY in non-canonical, no-echo mode so TAB completion and single-key input work without Enter. Monitor additionally disables terminal signals for Ctrl+C handling and restores the shell mode on exit. The saved host terminal settings are restored on process exit or caught SIGINT/SIGTERM. The pseudo-terminal regression test is `python3 "$VCB_APP/tests/terminal.py" build-vcb/zephyr/zephyr.exe`.

```text
monitor backup.*.target_i_mA
monitor sim.out.*
monitor *.telemetry.*
```

## Modbus I/O and ARG exposures

Modbus does not use object offsets or register banks.

- **FC04** reads exposed IN and OUT ports, read-only; exposed ARG fields are rejected.
- **FC03** reads exposed ARG and OUT fields; exposed IN fields are rejected.
- **FC06/FC16** write exposed ARG and OUT fields directly in the owning instance; exposed IN fields are rejected.
- UART settings, Slave ID and configuration save remain Shell-only.

`modbus expose <path|wildcard> [start]` expands immediately against the current draft graph. `*` matches any part of the path, including `.` and `/`. Each matched field receives the next address according to its type width; when `start` is omitted the first address is placed after the highest occupied end. Expanded paths are stored explicitly, so save never writes a wildcard. Duplicate paths and overlapping ranges are rejected. `modbus unexpose <path|wildcard>` removes matching exposures.

Modbus no longer creates wrapper objects. An exposed ARG is written directly in its owning instance, then the global ARG-change tick copies a same-name OUT value if one exists.

`modbus_value_bool/u16/u32/i32` have ARG `default`, `min`, `max` and one OUT `value`. On graph start the default is clamped into the configured range and written to OUT; FC03 and FC04 read it and FC06/FC16 write directly into it, rejecting values outside `min`/`max`. The output value is runtime-only, while the ARGs are persisted with the configuration. `const_bool/u16/u32/i32` have one ARG and one OUT `value`; their ARG cannot be exposed as holding and cannot be changed while the simulation is running, while their OUT follows the normal exposed output rules.

All exposed OUT fields are writable through FC03/06/16. A write validates ARG min/max before changing the draft configuration; OUT writes validate only their numeric type and boolean range. An invalid value changes nothing. FC16 validates every requested field first and only then applies the complete write.

The exposure map is the only address boundary. There is no per-server ACL; exposed fields are accessible through every RTU server and a non-exposed address returns an address exception.

The demo expands these exposures:

| Exposure | Address | Function |
| --- | ---: | --- |
| `sim.out.current_mA` | 1000–1001 | FC04 measured current |
| `sim.out.voltage_mV` | 1002–1003 | FC04 measured voltage |
| `gx_current_limit.out.value` | 1004–1005 | FC04 effective current limit |
| `gx_voltage_limit.out.value` | 1006–1007 | FC04 effective voltage limit |
| `plc_enable.out.value` | 3000 | FC03/04/06/16 OUT |
| `plc_current.out.value` | 3002–3003 | FC03/04/06/16 OUT |
| `plc_voltage.out.value` | 3004–3005 | FC03/04/06/16 OUT |

Both RTU servers now have identical access to the exposure map. Examples follow.

```text
show info sim
show info plc_enable
show info plc_current
show info gx_current_limit
show info gx_voltage_limit
modbus read input 1000 2
modbus read input 1002 2
modbus read input 1004 2
modbus read input 1006 2
modbus read holding 3002 2
modbus read holding 3004 2
modbus write 3002 0 12000
modbus write 3004 0 51000
modbus write 3002 0 30000
modbus write 3004 0 56000
modbus expose backup.in.*
modbus expose backup.max_i_mA
modbus unexpose backup.in.*
```

## VE.Bus MultiPlus block

`vebus_multiplus` claims a fixed RS485 channel by `channel.index` (default 1 = `uart2`), configures it for 256000 8N1 and runs a dedicated 20 ms Zephyr worker. It sends absorption voltage (setting 2), bulk current (setting 4) and AC input current limit (setting 6) using CommandWriteViaID flags `0x03`, so RAM only, never EEPROM. It polls RAM variables with command `0x30` and publishes `ac_in.u_mV/i_ma/p_w/f_mhz`, `ac_out.u_mV/i_ma/p_w/f_mhz`, `dc.u_mV/i_ma/p_w/soc_permille` and `temp_mc`. `standby` is an OUT bool for a future GPIO/PhotoMOS module.

The separate simulator connects to the native PTY:

```sh
python3 firmware/tests/vebus_sim.py /dev/pts/N
```

It emits 20 ms sync frames, answers RAM read requests and prints received RAM-only setting writes. Example graph: `firmware/examples/vebus-multiplus.conf`.

## Venus OS 3.87 QEMU bench

The modular runtime was connected to the actual Venus OS VE.Direct driver as `com.victronenergy.solarcharger.ttyUSB0`, serial `VCBSIM0001`. The bench verified the following values through Venus D-Bus, not only through the Zephyr Shell.

| Check | Observed result |
| --- | --- |
| Stand-alone telemetry | 52.4 V, 11.0 A with GX DVCC current 11 A; voltage clamp 52.4 V |
| Venus systemcalc current DVCC | `/Settings/Services/Bol=1` and `/Settings/SystemSetup/MaxChargeCurrent=5` produced 5 A and network mode 5 |
| Venus voltage control | Writing 52.0 V to the Venus `/Link/ChargeVoltage` path produced 52.0 V, 5.0 A and state 252 |
| GUI user voltage limit with managed battery | Changing 25.0 → 51.0 → 25.0 V propagated through systemcalc and VE.Direct to the MPPT each time |
| Live local limits | `plc_current=3000` produced 3.0 A; restoring 30 A returned 11.0 A under the 11 A GX DVCC limit |
| Zero limits | A zero current limit gave 52.4 V/0 A; a zero voltage limit gave 0 V/0 A |
| Independent voltage timeout | With current still refreshed, an unrefreshed voltage command expired after 60 seconds and produced 0 V/0 A |
| Power | 52.0 V × 5.0 A appeared as `/Yield/Power = 260 W` |
| SOC | `/Soc` is absent from the solarcharger service; the separate managed battery publishes 75% on `com.victronenergy.battery.vcbsim/Soc` |

The workspace script `outputs/venus-zephyr/install-battery` installs the managed battery into the running disposable Venus VM. Without a managed battery, MultiPlus or another charge-voltage source, Venus uses `/Settings/SystemSetup/MaxChargeVoltage` only as a cap on a BMS voltage; the user setting alone does not create `/Link/ChargeVoltage`. With the simulated BMS, systemcalc applies `MIN(BMS 56 V, user limit)` and refreshes the result over VE.Direct.

A one-shot voltage write is intentionally subject to the 60-second timeout. Normal DVCC with a managed battery refreshes voltage and current every few seconds. A bench without a BMS must either refresh the voltage command or return to stand-alone after the check.

## Build and run

From a Zephyr workspace with the native simulator toolchain installed, set `VCB_APP` to the absolute path of this repository's `firmware` directory.

```sh
west build -b native_sim/native/64 "$VCB_APP" -d build-vcb
cp "$VCB_APP/examples/modular-site.conf" /tmp/vcb-startup.conf
VCB_CONFIG=/tmp/vcb-startup.conf build-vcb/zephyr/zephyr.exe -rt -uart_stdinout
```

To change `VCB_EXTENDED_COMPLETION` or `VCB_MONITOR`, run `west build -t menuconfig`, or `ninja -C build-vcb menuconfig` for a Ninja build. With a Make generator, the equivalent is `make -C build-vcb menuconfig`. Rebuild after saving the configuration.

The simulator prints the host PTYs for fixed channels `uart1`, `uart2` and `uart6`. Modbus servers use channel indexes directly; the example binds internal to index 1 (`uart2`) and external to index 2 (`uart6`).

```text
modbus server add internal 1
modbus server set internal slave_id 1
modbus server add external 2
modbus server set external slave_id 10
```

Use the separate VE.Direct virtual UART `uart_1` to connect Venus OS. To rerun the Shell and RTU checks, run the command below outside the simulator.

```sh
python3 "$VCB_APP/tests/modular.py" build-vcb/zephyr/zephyr.exe
```

Build with `-- -DVCB_LEGACY_DEMO=ON` to run the [previous fixed-topology demo](zephyr-architecture.md).
