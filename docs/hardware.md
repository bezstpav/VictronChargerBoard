# v0.1 hardware map

![Victron Charger Board v0.1 hardware block diagram](diagrams/hardware-v0.1.svg)

[View the complete v0.1 system](diagrams/system-v0.1.svg) · [Compare revisions](system.md)

Pin numbers follow the EasyEDA pads. Check pin 1 on the board before wiring. NC means normally closed on a relay and unused on a data connector.

## Field wiring

| Connector | Purpose | Pin 1 | Pin 2 | Pin 3 | Pin 4 |
| --- | --- | --- | --- | --- | --- |
| JP1 | Power | VBUS, 5 V | GND | — | — |
| J104 | Enable and DC OK | Fused +5 V | CONTACT | MW_OK | MW_GND |
| J105 | MultiPlus K101 | NC | COM | COM | NO |
| J117 | Mean Well K104 | NC | COM | COM | NO |
| J113 | Generator | K103 NO | Shared COM | K102 NC | K102 NO |
| J107 | Hall sensor 1 | Fused +5 V | GND | OUT | REF |
| J109 | Hall sensor 2 | Fused +5 V | GND | OUT | REF |
| OLED101 | Display | GND | 3.3 V | SCL | SDA |
| J110 | External button | GND | PAGE | — | — |
| J102 | VE.Direct, board perspective | GND | RX | TX | NC |
| J118 | RS-485 test header | A | B | — | — |

Close a dry contact across J104 pins 1 and 2 for enable. Keep the Mean Well return on pin 4 separate from logic ground. J105 and J117 each duplicate COM. J113 instead joins the two relay commons on pin 2. For [generator wiring](v0.1-generator.md), use pin 1 as the external common in pulse mode and leave pin 2 open. Use pin 2 as the external common only in maintained RUN mode.

The ADS1115 uses address 0x48. H1 OUT and REF feed AIN0 and AIN1. H2 OUT and REF feed AIN2 and AIN3. Calibrate each sensor before interpreting the difference as current.

## ESP32-S3-DevKitC-1

U101 has two rows of 22 pins on a 2.54 mm pitch, 22.86 mm apart. Numbers below are GPIO numbers.

| Function | Signals in order | GPIO in order |
| --- | --- | --- |
| VE.Direct | VD_TX, VD_RX | 4, 5 |
| VE.Bus | BUS_TX, BUS_RX, DIR | 17, 18, 6 |
| RJ45 indicators and standby | STATUS, STB_CMD | 14, 13 |
| MultiPlus and Mean Well | K1_CMD, MW_CMD | 10, 11 |
| Generator K102 selector and K103 gate | K2_CMD, K3_CMD | 1, 12 |
| Active-low inputs | EN_N, DC_OK_N, PAGE | 7, 2, 21 |
| ADC I²C | SDA, SCL | 8, 9 |
| Display I²C | DISP_SDA, DISP_SCL | 15, 16 |

Enable only the internal pull-ups for the three active-low inputs. The ULN2003LV sinks coil current when its input is high. D112 and D114 indicate coil drive only. Firmware must handle enable, watchdog recovery and mutually exclusive START and STOP commands.

## VE.Direct routing

| Intended configuration | Fit | Leave open |
| --- | --- | --- |
| USB-C J120 via CH340N, default | R111, R112 | R109, R110 |
| Direct UART on J102 | R109, R110 | R111, R112 |

Fit one 220 Ω pair only. U120 pins 5 and 8 share the DevKit 3.3 V rail. The bridge can therefore be powered with USB unplugged. USB-C CC1 and CC2 have independent 5.1 kΩ pull-downs R171 and R172. J120 connects to the application UART. Use the DevKit for programming.

## VE.Bus connector J103

| RJ45 pin | PCB connection |
| --- | --- |
| 1, 2, 8 | Unused |
| 3 | ISO_GND |
| 4 | A through R174 (10 Ω) |
| 5 | B through R173 (10 Ω) |
| 6 | STB through R175 (100 Ω) and U2 to ISO_GND |
| 7 | PANEL_DETECT through R176 (100 Ω) and solder link U1 to ISO_GND |

This table describes the board wiring. Confirm the cable and target device pinout before connection. The board draws no power from the RJ45. Keep R115 (120 Ω) unpopulated for VE.Bus. U103 provides receiver fail-safe behavior. U1 is a hardware option independent of the ESP32.

## Archive notes

Open [VictronChargerBoard-v0.1.epro2](../hardware/v0.1/VictronChargerBoard-v0.1.epro2) in EasyEDA Pro to edit the five schematic sheets and PCB1. The original MPPT Charger archive retains its Czech sheet names to preserve the exported project byte for byte.

The [five-sheet schematic](../hardware/v0.1/schematic.pdf), [PADS netlist](../hardware/v0.1/schematic.asc), [Specctra routing export](../hardware/v0.1/PCB1.dsn) and [component list](../hardware/v0.1/components.csv) come from EasyEDA Pro 4.1.128. The routing export captures placement, pads, connectivity and tracks. Use the original fabrication files for any comparison with the order.

The schematic and PCB exports agree on all 74 nets after accounting for the two physical pads each for J120 pins 13 and 14 on GND. The EasyEDA PCB design rule check reported zero errors and zero warnings. These checks do not verify electrical behavior, isolation ratings or the assembly order.

Of 82 PCB positions, 72 are included in the design BOM. The ten exclusions include U101 and OLED101 for separate installation, optional headers JP1, J110 and J118, alternate UART resistors R109 and R110, termination R115, protection device D1 and solder link U1. Confirm actual assembly against the delivered boards.
