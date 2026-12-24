# v0.1 bring-up checklist

All checks are pending. Start with the charger, inverter, generator and GX disconnected.

## Unpowered checks

- [ ] Verify U101 orientation and row spacing. Check the OLED pin order before installation.
- [ ] Confirm the fitted UART resistor pair. Never populate both routes. Inspect R115 and the U1 solder link.
- [ ] Check for shorts between VBUS, +5 V, +3V3 and GND. Verify F101 continuity and check that ISO_GND is separate from GND.
- [ ] Identify the actual relay model and verify its pinout. K103 has +5 V on pin 16 and the driver on pin 1. K101, K102 and K104 have the opposite polarity. For the specified Hongfa HFD2/005-S, the wiring diagram marks pin 1 positive. Check the coil specification before energizing K103.
- [ ] Check the resting contacts at J105, J117 and J113. Use these outputs only for low-voltage control signals. No mains isolation rating has been established for the assembled PCB.

## Powered checks

- [ ] Use a single current-limited 5 V source. Measure both sides of F101 and the DevKit 3.3 V output. Check peak demand with Wi-Fi and relays active before relying on GX USB power.
- [ ] Confirm that no relay pulses during boot, reset or watchdog recovery. Exercise each output separately and verify contact continuity at the terminal. Verify the [J113 contact paths](v0.1-generator.md) for the selected mode. In pulse mode, verify that K103 opens before K102 changes state.
- [ ] Test the enable contact, DC OK input and PAGE button. Verify that loss of enable causes the intended safe state.
- [ ] Scan both I²C buses. Check ADC readings with known sensor outputs and references, including zero current.
- [ ] Test USB in both plug orientations. Confirm CH340N enumeration, UART direction and non-inverted 19200 baud 8N1 frames before checking GX detection.
- [ ] For direct UART operation, verify voltage levels and TX/RX crossover before fitting the alternate resistor pair.
- [ ] Confirm VE.Bus pin numbering and polarity against the actual device and cable. Verify receive mode at reset and test standby and panel detect separately. Do not rely on releasing STB to shut down the inverter.
- [ ] Verify DVCC limits, communication loss and restart behavior before allowing unattended charging.
