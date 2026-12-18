# Project status

Last updated 18 December 2026. Read this with the [README](README.md) before picking the project up.

## Where it stands

The design is complete and checked. Nothing has been fabricated.

- Both boards have generated netlists, BOMs, scripted KiCad 9 layouts, Gerbers and JLC placement
  files.
- Both firmwares build and pass their tests, and CI runs all of it on every push.
- Board A firmware is version 1.2 ([changelog](CHANGELOG.md)), with the fixes from an independent
  review in December 2026.
- The next step is ordering boards.

| Area | State |
| --- | --- |
| Circuit design and calculations | Done. `design/calc.py` asserts its limits |
| Schematics (as code) | Done. 0 ERC errors on both boards |
| Part numbers and BOMs | Every numbered part checked against a distributor or maker page (29 Sep 2026). 22 part types are bought by description |
| PCB layout | Done by script. 0 DRC errors, 0 unconnected. A KiCad 9 DRC run on 22 Oct 2026 showed only silkscreen warnings and schematic-parity notes (there is no KiCad schematic) |
| Board A firmware 1.2 | Builds (62 KB of 126 KB). 97,194 + 85 + 135 host-test checks pass. **Never run on hardware** |
| Board B firmware | All four fixture configs validate. Unit, end-to-end and ESP32-S3 builds pass in CI |
| Fabrication, assembly, bring-up, flicker tests | Not started |

## Open items before ordering

- **JLC placement rotations.** HSOP-8, QFN-48, SOD-123, SMB and the ESP32-S3-Zero sockets are
  unconfirmed. SOT-23 was corrected to +180° in firmware 1.1's commit. Check every part in JLC's
  placement preview before paying.
- **R125.** A brighter value was suggested earlier. It's optional and cosmetic.
- **Pre-order checklist.** Work through the build guide's
  [Appendix C](docs/BUILD_GUIDE.md#appendix-c-pre-order-checklist): footprints against
  datasheets, 1:1 prints with the tall parts laid on them, and mechanics.
- **Hardware points from the December 2026 review**, to decide before ordering:
  - **J1 and J2 are the same connector with opposite pin 1.** A swapped plug probably survives
    (the sink FETs see 48 V of their 60 V), but a different connector or pitch for the LED output
    would make it impossible.
  - **Buck feedback resistors R12–R15 have no tolerance given.** At 1%, plus the regulator's
    feedback tolerance, the 38 V ceiling could land near 36.7 V, below the 37 V a worst-case module
    needs at full current. 0.1% parts close most of that.
  - **C60 has no dielectric given.** C0G holds its 22 nF at 30 V; X7R can lose a third. Firmware
    1.2 copes with 15–33 nF, but C0G keeps it predictable.
  - **Q1 runs hot in a 45 °C enclosure.** At full output its tab copper reaches about 105 °C, inside
    NTC1's 95 °C derating band, so the fixture would derate at rated load. Decide the real enclosure
    temperature; options are less full-current headroom (setting 7), more copper or airflow, or
    higher NTC1 thresholds.
  - **Check D1's clamping voltage against the buck regulators' input rating** in their
    datasheets.

## Known risks once built

- **Board A's start-up probe and learned forward-voltage table are tested only on a simulated
  board** (`firmware/board-a/tests/sim_board.h`). Their thresholds meet real ADC noise and a real
  C60 for the first time at bring-up: steps 4–6 of the build guide, then `vf` on the console after
  a few fades.
- **An open LED below about 50 µA isn't reported.** Nothing flows and nothing is harmed. See
  [known limitations](docs/FIRMWARE.md#known-limitations).

## Next steps

1. Open both boards in KiCad 9 with the `.kicad_dru` rules loaded, and re-run DRC.
2. Work through the pre-order checklist.
3. Order the PCBs. If JLC assembles them, check the rotations in its preview.
4. Order the parts from `hardware/*/board_*-bom-*.csv`.
5. Assemble and bring up Board A (build guide steps 1–6), then Board B. Then calibrate and run the
   flicker tests.

## Working rules for this project

- **Part numbers.** Never invent one (LCSC, Digi-Key, Mouser or otherwise). If a part's existence
  or stock is uncertain, describe it so it can be searched for. A wrong part number costs a board
  revision.
- **No mains voltage on either board.** Power comes in as 48 V DC.
- **Secrets stay local.** `firmware/board-b/secrets.yaml` is never committed. Copy
  `secrets.yaml.example` and fill it in.
