# Grid-connected system overview

The **2 × three-phase main system** connects to the utility grid and supplies the site. Cerbo GX controls two solar MPPT chargers. The grid connection does not specify an export policy.

**Generator charging is backup only.** The separate MultiPlus-II 48/3000/35 serves as an emergency backup or charger. The generator feeds its AC input. The Mean Well NPP-1700-48 takes AC power from AC-OUT-2. During backup charging, the controller should prioritize the MultiPlus-II and add Mean Well charging within the available GX limits.

H1 is shown on the combined backup charging branch. This proposed position excludes the solar chargers and the main system. Confirm sensor placement, the BMS connection and switching arrangements on site. The blue lines show logical control paths without specifying the MPPT communication protocol. VE.Direct charger emulation and DVCC behavior remain unverified.

## v0.1 — ESP32-S3 prototype

![v0.1 grid-connected system and backup generator charging](diagrams/system-v0.1.svg)

The [v0.1 controller](hardware.md) shares one UART between the USB bridge and physical VE.Direct connector. It supports [generator control contacts](v0.1-generator.md) without a dedicated running feedback input.

## v0.2 — proposed STM32 controller

![v0.2 grid-connected system and backup generator charging](diagrams/system-v0.2.svg)

The [STM32 proposal](future/v0.2-stm32-pinout.md) adds separate VE.Direct UARTs, generator running feedback on PC6 and isolated external Modbus RTU. An optional ESP32-C3 provides network services. USB-C 1 retains the GX bridge. USB-C 2 connects directly to the STM32. Both ports and the external 5 V input feed the board through separate ideal diodes. The isolated CAN port is separate from the battery BMS connection. The diagram shows the default Mean Well installation. Other sites can use the [Huawei R4850G2 option](future/v0.2-stm32-pinout.md#isolated-can-and-auxiliary-charger-options) with a dedicated CAN link and a verified K104 enable harness. The site charging paths remain unchanged.
