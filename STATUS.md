# Project status

Last updated 19 December 2026. Read this with the [README](README.md) before picking the project up.

## Where it stands

The design is complete and checked. Nothing has been fabricated.

- Both boards have generated netlists, BOMs, scripted layouts, Gerbers and JLC placement files.
  The layouts were regenerated on 19 December 2026 with KiCad 10.0.7, so they include the December
  review changes (Board A rev 1 labels and values, Board B rev 3).
- Both firmwares build and pass their tests, and CI runs all of it on every push.
- Board A firmware is version 1.2 ([changelog](CHANGELOG.md)), with the fixes from an independent
  review in December 2026.
- A second review on 19 December 2026 moved Board A's NTCs and buck feedback parts in the layout
  script and changed D1 to an SMBJ51A. **Board A's files in `layout/out/` predate those changes**:
  re-run its layout before ordering (first open item below).
- The next step is that re-run and the pre-order review, then ordering boards.

| Area | State |
| --- | --- |
| Circuit design and calculations | Done. `design/calc.py` asserts its limits |
| Schematics (as code) | Done. 0 ERC errors on both boards |
| Part numbers and BOMs | Every numbered part checked against a distributor or maker page (29 Sep 2026). 18 part types are bought by description |
| PCB layout | Board A needs one re-run for the 19 Dec layout-script changes (RT1, RT2, RT3, R12/C29); Board B is current. Otherwise done by script and current with the December review changes. Regenerated 19 Dec on KiCad 10.0.7: 0 DRC errors and 0 unconnected on both (38 and 12 warnings, silkscreen and text size). The KiCad files are in KiCad 10 format |
| Board A firmware 1.2 | Builds (62 KB of 126 KB). 97,194 + 85 + 135 host-test checks pass. **Never run on hardware** |
| Board B firmware | All four fixture configs validate. Unit tests, the end-to-end test and the ESP32-S3 build pass in CI (last green run 19 Dec) |
| Fabrication, assembly, bring-up, flicker tests | Not started |

## Open items before ordering

- **Re-run Board A's layout** (`layout\run_layout.bat board_a`, KiCad 10 and Java 21). The 19 Dec
  review changed `layout/board_a_layout.py`: RT1 is placed by hand just below Q1 (it had landed
  19 mm away, off the tab copper), RT2 beside U2, RT3 just below U3, and R12/C29 join the rest of
  the feedback network at U2's FB pin so the FB node is short. Check for 0 DRC errors and 0
  unconnected, that RT1 sits below Q1 with its GND via at x 19.4, and that BUCK_FB is now a few
  millimetres long. D1's new value reaches the board file and the CPL on the same run.
- **JLC placement rotations.** HSOP-8, QFN-48, SOD-123, SMB and the ESP32-S3-Zero sockets are
  unconfirmed. SOT-23 was corrected to +180° in firmware 1.1's commit. Check every part in JLC's
  placement preview before paying.
- **R125.** A brighter value was suggested earlier. It's optional and cosmetic.
- **Pre-order checklist.** Work through the build guide's
  [Appendix C](docs/BUILD_GUIDE.md#appendix-c-pre-order-checklist): footprints against
  datasheets, 1:1 prints with the tall parts laid on them, and mechanics.
- **Hardware points from the December 2026 review**, to decide before ordering:
  - **J1 and J2:** decided to keep one plug type with very obvious silkscreen. The layout now
    labels them `48 V IN` and `LED OUT` in large letters on both sides, with pin polarity on the
    back. Their pin 1s stay opposite, so a swapped plug should do no harm. Check the labels in the
    regenerated previews and in KiCad: clear of pads and legible.
  - **R12–R15** are now 0.1% thin film (Yageo RT0603 series). The 7.32k and 8.25k have no LCSC
    listing, so JLC can't place them: hand-solder them or order them for JLC's global sourcing.
    Check stock before ordering; the 7.32k's stock wasn't confirmed.
  - **C60** is now C0G (KEMET C1206C223J1GECAUTO, about £0.40 each). Not stocked at LCSC either.
  - **Q1's temperature in the closed fixture** is unmeasured. At full output in 45 °C air it would
    reach the 95 °C derating point. Measure it at bring-up (build guide step 6, *Heat in the
    fixture*) and add vents, a fan or an insulated heatsink if it runs over 90 °C.
  - **D1 is now an SMBJ51A** (82.4 V clamp, under the LMR38020's 85 V absolute maximum; the
    SMBJ58A clamped at up to 93.6 V). Its standoff is 51 V, so the LRS-100-48 stays trimmed to
    48 V: measure it before connecting Board A. LCSC C1977356 is Littelfuse's SMBJ51A-HR; check
    stock.
- **Board B rev 3** ([changelog](CHANGELOG.md)): input capacitor and ferrite at J1, 1 kΩ on the
  link's TX and BOOT0, no vias near the mounting holes, fiducials spread out, front labels. The
  netlist, BOMs and layout are all updated. Check Board B in KiCad 10: C2 and FB1 beside J1, D1
  facing FB1, R11 by the encoder, the front labels clear of pads, and no via within 3.6 mm of H1
  or H2. The board renders in `docs/images/` are still from the September layout.
- **Open the boards in KiCad 10.** The committed `.kicad_pcb` and `.kicad_pro` files were saved
  by 10.0.7 and KiCad 9 won't read them. `layout/run_layout.bat` and the footprint search now
  look for KiCad 10 first and fall back to 9 ([layout README](layout/README.md#what-you-need)).

## Known risks once built

- **Board A's start-up probe and learned forward-voltage table are tested only on a simulated
  board** (`firmware/board-a/tests/sim_board.h`). Their thresholds meet real ADC noise and a real
  C60 for the first time at bring-up: steps 4–6 of the build guide, then `vf` on the console after
  a few fades.
- **Board B's green and blue status LEDs may be dim** (3.1 V LEDs on 3.3 V through 220 Ω).
  Check at bring-up and change R16/R17 to 47–100 Ω if needed (build guide step 7).
- **Q2 runs warm when parked at 140–160 mA**: about 95 °C junction in 45 °C air, estimated, and
  no NTC sees it. Fine on paper; avoid hours at exactly that level in a hot fixture until measured.
- **A settings save pauses the short trip for up to 40 ms** (light off or under 10 mA only). See
  [known limitations](docs/FIRMWARE.md#known-limitations).
- **An open LED below about 50 µA isn't reported.** Nothing flows and nothing is harmed. See
  [known limitations](docs/FIRMWARE.md#known-limitations).

## Next steps

1. Re-run Board A's layout, then open both boards in KiCad 10 with the `.kicad_dru` rules
   loaded, re-run DRC and look over the new connector labels, RT1 below Q1, the short FB node and
   Board B's rev 3 placement.
2. Work through the pre-order checklist.
3. Order the PCBs. If JLC assembles them, check the rotations in its preview.
4. Order the parts from `hardware/*/board_*-bom-*.csv`.
5. Assemble and bring up Board A (build guide steps 1–6, including the heat check in the closed
   fixture), then Board B. Then calibrate and run the flicker tests.

## Working rules for this project

- **Part numbers.** Never invent one (LCSC, Digi-Key, Mouser or otherwise). If a part's existence
  or stock is uncertain, describe it so it can be searched for. A wrong part number costs a board
  revision.
- **No mains voltage on either board.** Power comes in as 48 V DC.
- **Secrets stay local.** `firmware/board-b/secrets.yaml` is never committed. Copy
  `secrets.yaml.example` and fill it in.
