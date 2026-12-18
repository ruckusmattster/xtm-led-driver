# Changelog

Design revisions, newest first. Board A's silkscreen says **rev 1**, Board B's **rev 2**. Nothing
has been fabricated yet.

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
