# Victron Charger Board

**v0.1 · First prototype sent for fabrication · Hardware validation pending**

This 100 × 100 mm, two-layer board connects an ESP32-S3-DevKitC-1 to a Victron Cerbo GX, a MultiPlus, a Mean Well NPP-1700 charger and a generator. It measures two external current sensors and switches low-voltage control signals. Charging current stays off the board.

The firmware goal is to report charger data to the Cerbo GX as a VE.Direct solar charger and respect DVCC limits. This release covers hardware only. Protocol compatibility and control behavior still need bench testing.

## Interfaces

| Function | Hardware |
| --- | --- |
| Cerbo GX | Enable contact input and VE.Direct UART routed to either the CH340N USB-C bridge or a four-pin connector |
| MultiPlus | Remote on/off relay and an isolated RS-485 interface for VE.Bus experiments |
| Mean Well | Remote on/off relay and optically isolated DC OK input |
| Generator | Separate START and STOP relays with a shared common |
| Current sensing | ADS1115 measuring the output and reference of each Hall sensor |
| Local controls | I²C OLED, one push button and two indicators in the RJ45 jack |

## Before powering up

Use **one 5 V source at a time**. USB-C VBUS, JP1 and the DevKit 5 V pin share a rail upstream of F101. The fuse does not prevent backfeeding between sources.

Keep external equipment disconnected until you have checked relay operation, especially the STOP relay K103. The ESP32 controls the outputs without a hardware enable interlock.

## Documentation

- [Connector pinout, GPIO assignments and assembly options](docs/hardware.md)
- [Prototype bring-up checklist](docs/bring-up.md)
- [Design references](docs/references.md)
- [v0.1 hardware files](hardware/v0.1/)
