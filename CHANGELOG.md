# Changelog

Design revisions, newest first. Board A's silkscreen says **rev 1**, Board B's **rev 3**. Nothing
has been fabricated yet.

## Board A layout regenerated after the second review (19 December 2026)

`layout/out/board_a/` now includes the second review's layout-script changes and D1's new value.
KiCad 10.0.7, 206 parts, 1242 s: 0 DRC errors, 0 unconnected, 40 warnings (all silkscreen).

- The first run stopped at placement: with R12 and C29 added, R15 and C30 didn't fit in the
  feedback region, so they got their own, larger region.
- RT1 at (24.0, 56.6), 5.6 mm from Q1's centre (was 19 mm, off the tab copper), GND via at
  (19.4, 56.6). Its NTC1 track is 72 mm, mostly on L3 with 5 vias; acceptable for a slow,
  filtered node.
- RT2 3.7 mm from U2 (was 10.6 mm); RT3 just below U3 (was beside the LDOs).
- BUCK_FB is 8.9 mm on L1 with no vias (was 23.5 mm on L1 and L4, 2 vias, partly under SW).
- D1 is SMBJ51A in the board file and the CPL.

## Second review fixes (19 December 2026)

From a full review of the circuit, both layouts, both firmwares and the docs. Board A's layout
was regenerated afterwards (next entry up).

Circuit (netlist and BOMs regenerated; 206 + 43 parts, 0 ERC errors):

- **D1 is an SMBJ51A**, was SMBJ58A. The SMBJ58A clamps at up to 93.6 V at its rated pulse, above
  the LMR38020's 85 V absolute maximum on VIN; the SMBJ51A clamps at 82.4 V. Its 51 V standoff
  means the LRS-100-48 stays trimmed to 48 V (build guide, *The supply*). LCSC C1977356
  (Littelfuse SMBJ51A-HR).

Layout script (Board A):

- **RT1 is placed by hand just below Q1**, 0.8 mm from the tab copper and over the L4 heat
  spreader, with its own GND track and via. The autoplacer had put it 19 mm away at the board's
  west edge, where the FET derating, the trip and the build guide's heat check would all have
  read a cooler spot than Q1.
- **RT2 is placed by hand beside U2's body**, was 10 mm away by the input capacitors. **RT3** is
  autoplaced just below U3 instead of beside the LDOs. RT4 stays at the island's east edge.
- **R12 and C29 sit with R13–R15 at U2's FB pin.** They had been placed by C24, which made the FB
  node 23 mm long on two layers, partly under U2's SW pin; now VOUT is the long run, as LAYOUT.md
  already said.
- `run_layout.bat` and the footprint search look for KiCad 10 first, then 9.
- They also find a KiCad installed for one user only (`%LOCALAPPDATA%\Programs\KiCad`), take
  the footprints from the KiCad they run, and accept `KICAD_BIN` pointing at `kicad-cli.exe` itself.

Firmware (Board A, version unchanged):

- Compiler barriers in the UART ring buffers, so a byte's store can't be moved past the head
  update. Builds at 61,684 B; host tests unchanged.

Docs:

- Link loss drops to 20% *or stays lower* (README, build guide, Board B README); Board B has 43
  parts (HARDWARE.md, build guide); NTC positions, the +48V track widths into U2, Q2's temperature,
  the flash-save pause in protection (FIRMWARE.md known limitations), a bring-up check of Board B's
  green and blue LEDs, and STATUS.md's open items.

## Layouts regenerated on KiCad 10.0.7 (19 December 2026)

Both boards were laid out again to pick up the December review changes below. No change to the
netlists, BOMs or firmware.

- **`layout/out/` is current**: Board A (206 parts, 520 s) and Board B (43 parts, 85 s) both end
  with 0 DRC errors and 0 unconnected. Remaining DRC warnings are silkscreen (Board A: 38) and
  silkscreen and text height (Board B: 12).
- **The KiCad files are now in KiCad 10 format**, so KiCad 9 can't open them. The scripts handle
  KiCad 10's renamed rule-area setting (`SetDoNotAllowZoneFills`) and still fall back to the old
  name.
- **Previews are SVG**: the earlier PNGs are gone, and `render()` writes PNG next to them only
  when `rsvg-convert` is on the PATH.
- `docs/images/` (the README's board renders) were not regenerated and show the September layout.

## Board B rev 3: fixes from the Board B layout review (18 December 2026)

From an outside review of Board B's layout, each point checked against the board file first.
The layout outputs in `layout/out/board_b/` were rev 2 until the layout was regenerated on
19 December.

Circuit (netlist and BOMs regenerated; 43 parts, 0 ERC errors):

- **C2, 10 µF on +5V5_IN at J1**, and FB1 moved beside J1, so the ferrite filters at the connector
  and has a capacitor on its input side. In rev 2 FB1 sat about 30 mm from J1 with no capacitor before
  it.
- **R18 (LINK_TX) and R20 (BOOT0) are 1 kΩ**, was 100 Ω. With the module on USB, the ribbon in and
  Board A unpowered, those two lines idle high and pushed about 25 mA into Board A's pin clamps. At
  115200 baud 1 kΩ costs nothing, and BOOT0 driven high still reaches 3.0 V over Board A's 10k
  pull-down. R23 (NRST) stays 100 Ω: IO10 is open-drain and never drives high.

Layout script:

- **No vias or tracks within 3.6 mm of the M3 holes.** The stitching grid had put GND vias 0.31 mm
  from both drills, and others inside the hole courtyards, under the screw head. Rule areas now keep
  them out, the stitching grid and fan-out skip those squares, and `board_b.kicad_dru` gains a
  0.5 mm hole-clearance rule for unplated holes, so DRC catches it if it happens again. (Board A's
  nearest via to a mounting hole is 1.9 mm from the drill.)
- **D1** may now turn 180° and 270°, so it faces FB1 instead of making +5V5_F loop round it.
- **R11** (the encoder switch's pull-up) goes beside the switch pin; ENC_SW_RAW no longer crosses the
  bottom pour twice.
- **Fiducials** near three corners, at least 4 mm from the edges (rev 2 had two of them 10 mm apart in
  one corner, one 2 mm from the edge).
- **J1** moved 0.5 mm in, so its pin-1 mark no longer runs off the board edge.
- **Front silkscreen** names J3 (SYNC), J4's pins and the test pads TP1–TP3; the back says rev 3.
- **Plot setting** "subtract solder mask from silkscreen" is on for both boards. The Gerber export
  already did this (`--subtract-soldermask`), so the fab files were never affected.

Not changed: the encoder's mounting-lug holes. The repo already says to test-fit a real PEC11R on a
1:1 print; do that before ordering. Some references (R13, R20, D4 in rev 2) may still end up on the
fab layer only where there's no room.

## Board A parts and labels after the review (18 December 2026)

- **R12–R15** (buck feedback) are 0.1% thin film. With 1% parts the 38 V ceiling could land as low
  as 36.7 V; now only the regulator's own feedback tolerance remains.
- **C60** is C0G, which keeps its 22 nF at 30 V.
- **J1 and J2** keep one plug type, with large `48 V IN` / `LED OUT` labels on both sides of the
  board and pin polarity on the back. Their opposite pin 1s stay, so a swapped plug should do no harm.
  The layout script carries the labels, and the Gerbers and previews were regenerated on
  19 December.
- Bring-up step 6 adds a heat check in the closed fixture.

## Board A firmware 1.2: external review (18 December 2026)

Fixes from an independent review of firmware 1.1. No change to either board, the netlists, the
Gerbers or the BOMs; the review's hardware points are open items in [STATUS.md](STATUS.md).

- **Dead short with the comparator masked.** 1.1 masked COMP1 whenever a learned rise was
  unconfirmed, and its background short check can't see a dead short (the tap clamps), so a short
  in that window went unreported. Unconfirmed rises now mask it only for one 10 ms reading after
  the LED starved, and a new backstop reports a short when the tap stays clamped high for 50 ms.
- **Start-up probe at 5 µA.** After each 0.25 V step up, the probe now waits for the step to drain
  out of C60 and for the tap's RC before judging, so a module above the model is found fully even
  with C60 anywhere from 15 to 33 nF. Before, it could stop early with C60 above nominal.
- **Failed NTC.** An NTC reading open or shorted for 1 s is an over-temperature fault until it reads
  again; before, it silently disabled derating for its zone.
- **The confirmed V_f table saves itself**, light off, at most once an hour, when it has moved
  0.1 V from flash. Before, it was saved only with a settings save.
- **Shared state between the 4 kHz tick and the main loop.** The command queue, the LED model, the
  curve and calibration are changed with the tick held off; queued commands are taken before new
  faults, so a clear can't swallow a fault arriving with it; a comparator trip during a tick keeps
  V_out at its floor; a stale trip flag no longer fires after a later clear.
- **DAC read-back now runs during fades** too, every 4 ms.
- **Off during the tail** turns the light off at once; a fade to off takes the time asked, tail
  included (a 400 ms fade took 440 ms).
- **Link loss or identify while the light is starting** blinks at the level it was going to, not dark.
- **Calibration mode entered from a lit fixture** drops unconfirmed learning; headroom learning in
  calibration mode reads the raw channel's op-amp.
- **Low-current headroom** can no longer be set below 0.5 V or above the high-current one.
- **ADC scan order:** the cathode tap now follows VREFINT, so the sampling capacitor's charge from
  the previous channel pulls the 1 MΩ tap by about 6 mV per volt rather than following V_out's 2.8 V.
  The simulated board models this charge sharing.
- **Docs:** the short trip time is 80–220 µs with the tap's RC, not 50–100 µs; test counts corrected.
- Tests: `test_control` adds a `review` group (135 checks in all); run against 1.1's controller, it
  fails in 10 places.

## Board A firmware 1.1 and project review (18 December 2026)

No change to either board, the netlists, the Gerbers or the BOMs. Nothing here has run on hardware
yet.

Board A firmware 1.1:

- **Start-up probe.** V_out first rises only to what a small probe current needs, and the probe
  then tells the firmware where this LED really is: if it starves, V_out steps up until it
  conducts; if the cathode stays high, V_out steps down until it comes down, and a shorted LED,
  which never does, is reported as a short within about 40 ms. What the probe finds moves the
  learned table before the light goes on. In 1.0 a snap to a high level probed at the full level's
  V_out, which left the cathode high and could be reported as a short.
- **Open LED at any level** above about 50 µA, within about 1.5 s: the cathode starving with V_out
  at its ceiling *or* the learned correction near its 10 V limit. 1.0 only caught it near full output.
- **Nothing learned with the LED disconnected is kept.** The learned forward-voltage table has two
  copies: the one in use, and a confirmed one, the only one saved. Rises are confirmed only when
  the cathode settles at its target, which only a real LED can do; everything unconfirmed is thrown
  away on every fault, every turn-off, and at once when a lead that let go comes back. The
  comparator allows for unconfirmed rises, so a reconnected LED isn't reported as a short.
- **Fault policy.** A retry returns to the level the light had (after a short, fading up slowly
  from dark); `clear` leaves the light off; a level sent during a fault replaces the retry level,
  and link loss during a fault caps it at the link-loss level. Undervoltage and over-temperature no
  longer use up the three retries, a minute without a fault gives them back, and a dead DAC is
  asked again once a second rather than every millisecond.
- **Command queue.** Commands reach the 4 kHz tick through a queue of eight instead of a one-slot
  mailbox, so a clear and a level in the same millisecond both happen.
- **Console:** `vf` shows both tables; `vfreset` clears them (after moving a board to another
  module).
- **Tests:** `tests/test_control.c` runs the controller against a simulated board (`sim_board.h`),
  108 checks; 48 more learning checks in `test_core`. Each fix above was reverted one at a time to
  check a test fails without it.

Found in a review of the whole project:

- **Link-loss fallback stopped working after 24.9 days of uptime.** A HOLD's end time was compared
  on its own, so from day 24.9 to day 49.7 a hold that was never asked for read as still running.
  New `tests/test_link.c` (85 checks) runs the link code at several uptimes.
- **DAC driver.** Software chip-select is set before master mode (the other order can raise a mode
  fault that leaves the SPI unable to clock); SPI waits are bounded, so a dead SPI reports a DAC
  error (bit 32) instead of hanging; the control tick is held off while the DAC is re-initialised
  after a DAC fault.
- **Saving settings** kicks the watchdog between erasing and programming the flash page.
- **Board B no longer restarts every 15 minutes** without Home Assistant (`api: reboot_timeout: 0s`)
  or without Wi-Fi (`wifi: reboot_timeout: 0s`); the knob and the light don't need either.
- **Board B releases Board A's reset line before making it an output**, which could otherwise
  restart Board A at every Board B start.
- **End-to-end test made repeatable** on a PC that has been on for more than an hour, and with
  stale frames in the pseudo-terminal; it now runs in CI, along with a check that the committed
  hardware files match the design scripts.
- `flicker.py --fade` judges the middle of the fade against its own smooth trend and takes
  `--limit`; before, the fade's own start and end corners failed a perfect fade.
- JLC placement files: SOT-23 rotation follows the cited community table (+180°, was −90°). Check
  JLC's placement preview anyway.

## Board B rev 2: socketed ESP32-S3-Zero (30 September 2026)

- The ESP32-S3-WROOM-1 and its USB-C receptacle, USB ESD part, 3.3 V regulator and reset/boot
  circuit are replaced by a **Waveshare ESP32-S3-Zero-M** plugged into two 1 × 9 sockets on the
  back of the board: 17 fewer parts, no 0.5 mm-pitch USB-C to hand-solder, and a module that comes
  out to be flashed.
- The link to Board A moves from IO17/IO18 to **IO1/IO2**, keeping UART0 off Board A's line; every
  other signal keeps its GPIO. IO3, IO43 and IO44 go to a spare header, J4.
- New footprint `layout/lib/XTM.pretty/ESP32-S3-Zero_Socket` with an antenna copper keep-out;
  back silkscreen marks the module's name, both ends, and pins 5V and TX.
- Board B: 42 parts, 32 nets; layout 0 DRC errors, 0 unconnected.
- ESPHome config: 4 MB flash, new UART pins.

## Scripted layout (29–30 September 2026)

- Both boards laid out by `layout/` scripts in KiCad 9 with Freerouting 1.9.0: 0 DRC errors and
  0 unconnected on both.
- Ground fan-out before routing, router keep-outs around the cathode copper, clean-up of router
  leftovers, pour stitching with island removal held off, pad tracking by UUID.
- High-voltage clearances per IPC-2221B (0.5 mm with bare pads, 0.3 mm coated); L3 carries
  signals; Q1 gets 2.3 cm² + 2.8 cm² of copper and 39 vias (thermal estimate 50 °C/W, junction
  about 127 °C in 45 °C air).
- Gerbers, drill files and JLCPCB placement files exported to `layout/out/`.

## Phase 2 final check (29 September 2026)

- DAC80504 reference halved and gain doubled (REFDIV and GAIN strapped high); footprint TI
  RTE0016D with the 0.8 mm exposed pad.
- Main buck enable moved from PB9 (the ROM bootloader's CAN TX, which idles high) to PC13.
- WSL2512R1000FEA named as a stocked fallback for the WSK2512 0.1 Ω shunt.
- J4 is the FTSH-107-01-L-DV-K; round lug holes for the encoder; a tactile-switch footprint KiCad
  still ships.
- BOM corrections: encoder, inductor saturation currents, JLC classes and fees, stock notes,
  J1/J2 plugs.
- Thermal estimate redone on the real 90 × 60 mm outline.

## Phase 2 detailed design (27–29 September 2026)

- Every value on both boards, from `design/calc.py` and `design/sim/handover.c`.
- Crossover fix: keep-alive priming and a log-domain blend (simulated dip from 3.5% to 0.14% on
  a 10 s fade).
- 22 nF across the LED; free-running bucks; buck held off while the MCU is in reset; feedback
  network rescaled for the DAC's output range; C_C 2.2 nF on all channels; op-amp output
  monitors; 3 A input fuse; sequenced on/off with a voltage-mode tail to black.
- Schematics as code with a connectivity check; BOMs with verified part numbers.
- Board A firmware (C, STM32G431) and Board B firmware (ESPHome + external component), both
  tested on a PC.
- Bring-up, calibration and flicker-verification procedures.

## Phase 1 design review (26 September 2026)

- Forced-PWM buck instead of pulse-skipping; a fourth DC range (100 Ω) instead of PWM for the
  bottom decade; the headroom loop moves into an MCU on Board A with feed-forward.
- 100 W supply, a static blend without hysteresis, a fast short-circuit trip, a V_out floor, a
  zero bias and gate clamps.
- STM32G431 on Board A; UART over a 10-way ribbon; ESP-NOW for fixture sync.
