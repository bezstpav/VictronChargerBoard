# Design references

## Victron interfaces

- [VE.Direct protocol, revision 3.34](https://www.victronenergy.com/upload/documents/VE.Direct-Protocol-3.34.pdf) covers serial settings and frame formats.
- [Venus GX reference schematic, page 2](https://raw.githubusercontent.com/victronenergy/venusgx-hardware/master/VE_BBB_Cape_v0.80_released.pdf#page=2) shows the MK3 interface used as a circuit reference.
- [MK2 protocol, revision 3.14](https://www.victronenergy.com/upload/documents/Technical-Information-Interfacing-with-VE-Bus-products-MK2-Protocol-3-14.pdf#page=5) describes standby and panel behavior. An RS-485 transceiver alone does not implement MK2 or MK3.
- [VE.Bus parallel and three-phase installation guide](https://www.victronenergy.com/live/ve.bus:manual_parallel_and_three_phase_systems) gives Victron wiring and termination guidance.

## Components and connected equipment

- [Espressif ESP32-S3-DevKitC-1](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.1.html) — module headers and power options.
- [Mean Well NPP-1700](https://www.meanwell.co.uk/assets/pdf/NPP-1700.pdf#page=8) — remote control, mode selection and DC OK.
- [Chipanalog CA-IS3092W](https://e.chipanalog.com/Public/Uploads/uploadfile/files/20250305/CAIS30923098datasheetVersion1.13en20241216.pdf#page=18) — transceiver operation and receiver fail-safe behavior.
- [TI ADS1115](https://www.ti.com/lit/ds/symlink/ads1115.pdf) — differential channel selection and input limits.
- [TI ULN2003LV](https://www.ti.com/lit/ds/symlink/uln2003lv.pdf) — relay driver input bias and clamp connections.
- [Hongfa HFD2/005-S, C42415145](https://jlcpcb.com/partdetail/C42415145) — relay coil and contact diagram.
