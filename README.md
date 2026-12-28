# Victron Charger Board

**v0.1 · First prototype sent for fabrication · Hardware validation pending**

This 100 × 100 mm, two-layer board connects an ESP32-S3-DevKitC-1 to a Victron Cerbo GX, a MultiPlus, a Mean Well NPP-1700 charger and a generator. It measures two external current sensors and switches low-voltage control signals. Charging current stays off the board.

The firmware goal is to report charger data to the Cerbo GX as a VE.Direct solar charger and respect DVCC limits. The v0.1 release covers hardware only. The separate experimental native_sim runtime includes an ideal adjustable charger and has passed Venus OS QEMU checks for live telemetry and DVCC current/voltage control. Physical board firmware, protocol compatibility and control behavior still need hardware bench testing.

## Interfaces

| Function | Hardware |
| --- | --- |
| Cerbo GX | Enable contact input and VE.Direct UART routed to either the CH340N USB-C bridge or a four-pin connector |
| MultiPlus | Remote on/off relay and an isolated RS-485 interface for VE.Bus experiments |
| Mean Well | Remote on/off relay and optically isolated DC OK input |
| Generator | Two relays for [momentary START/STOP or maintained RUN](docs/v0.1-generator.md) |
| Current sensing | ADS1115 measuring the output and reference of each Hall sensor |
| Local controls | I²C OLED, one push button and two indicators in the RJ45 jack |

## Before powering up

Use **one 5 V source at a time**. USB-C VBUS, JP1 and the DevKit 5 V pin share a rail upstream of F101. The fuse does not prevent backfeeding between sources.

Keep external equipment disconnected until you have checked relay operation, especially the STOP relay K103. The ESP32 controls the outputs without a hardware enable interlock.

## Documentation

- [Zephyr modular runtime and PC simulation](docs/zephyr-runtime.md)
- [Venus OS system simulator and VE.Bus integration](firmware/tests/system_sim/README.md)
- [Connector pinout, GPIO assignments and assembly options](docs/hardware.md)
- [Prototype bring-up checklist](docs/bring-up.md)
- [Design references](docs/references.md)
- [v0.1 hardware files](hardware/v0.1/)

## Proposed v0.2 design

The [STM32G0B1 pin allocation](docs/future/v0.2-stm32-pinout.md) assigns local control to the STM32 and leaves Wi-Fi, MQTT and web access to an optional ESP32-C3. The proposal has not been validated in STM32CubeMX or on hardware. The [v0.1 fabrication snapshot](https://github.com/bezstpav/VictronChargerBoard/tree/v0.1) remains unchanged.
