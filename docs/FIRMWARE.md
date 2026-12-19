# Firmware reference

Two firmwares: bare-metal C on Board A's STM32G431, which owns everything real-time, and an
ESPHome configuration with one external component on Board B's ESP32-S3, which owns the level
and the user interface. They talk over a framed UART on the ribbon.

Build and flash steps are in the [build guide](BUILD_GUIDE.md#10-build-the-firmware); each
firmware folder has its own README with the details
([Board A](../firmware/board-a/README.md), [Board B](../firmware/board-b/README.md)).

## Board A: STM32G431, C on ST's LL drivers

Version 1.2. About 62 KB of the 126 KB of flash (61.7 KB with GCC 13.2), built with CMake and
arm-none-eabi-gcc 12 or later.

### Structure

| Path | What |
| --- | --- |
| `src/main.c` | Start-up order and the main loop |
| `src/app/control.c` | The controller: 4 kHz tick, fault handling, headroom learning, blink sequences |
| `src/app/link.c` | Board B protocol and link-loss handling |
| `src/app/console.c` | Bring-up and calibration console on the STLINK's virtual COM port |
| `src/app/settings.c` | Parameters settable from Board B or the console |
| `src/core/` | Portable logic, covered by the host tests: brightness curve and light matching, channel calibration and blend, fade engine, LED model, framing, parameter storage |
| `src/hw/` | Everything that touches a register: ADC, DAC and comparator, the DAC80504, flash, UARTs |
| `third_party/` | CMSIS, the STM32G4 device files and LL headers, with their licences |
| `tests/` | Host tests: the core, the link code and the controller on a simulated board; see [tests](#board-a-tests) |
| `tools/calibrate.py`, `tools/flicker.py` | Calibration over the console; flicker analysis of scope captures |

### States

```mermaid
stateDiagram-v2
  [*] --> BOOT
  BOOT --> OFF
  OFF --> STARTING: level > 0
  STARTING --> ON: the probe pulls the cathode down
  ON --> TAIL: fading below the tail's end point
  TAIL --> OFF: dark
  ON --> OFF: off
  STARTING --> FAULT
  ON --> FAULT
  TAIL --> FAULT
  FAULT --> OFF: clear (stays off)
  FAULT --> STARTING: retry (back to the level)
  OFF --> RAW: calibration command
  RAW --> OFF: exit
```

### Turning on

1. V_out rises to what the LED model says a small probe current (the target current, at most
   1 mA) needs, with every sink still in its dead zone.
2. The probe current flows. C60 was charged as V_out rose, so the probe has to pull the cathode
   down through it. Once the cathode reading is within 1 V of its headroom target and has stopped
   moving, the light goes on: in under 10 ms above `b 0.3`, about 80 ms from the very bottom,
   where the probe is only 5 µA.
3. **The LED needs more than the table says** (a module above the datasheet's typical): the probe
   pulls the cathode to the floor. V_out steps up 0.25 V at a time, waiting each time for the
   cathode to settle, until it comes off the floor. A module 6 V above typical is found in about
   25 ms.
4. **The LED needs less than the table says** (a board moved to another module, say): the cathode
   stays high. After twice the time the probe needs to pull C60 down (20 ms to 2 s), V_out steps
   down 0.5 V every millisecond until the cathode comes down. A shorted LED never pulls the cathode
   down: once V_out is below any real forward voltage (15 V plus headroom), it is a short.
5. Whatever the probe found, less what the cathode is still off its target, moves the table at
   the probe's current, and the rest of the table in use moves at least as far (most of a module's
   difference from the model is the same at every current). Then the light goes on. An LED that
   doesn't conduct even 9 V up is left to the open-LED check.

From there the fade (or snap) runs, with V_out leading the current.

### The 4 kHz control tick (TIM6)

1. **Advance the fade.** A fade moves the position `b` on the brightness curve linearly in time,
   which is a constant rate in log(current). Snaps complete within 5 ms; fades run up to
   10 minutes.
2. **Split the current across the four sinks:** the log-ratio blend inside each crossover band,
   keep-alive currents on armed channels (subtracted from the active one), and arming ahead of a
   fade that will reach a band within 0.4 s.
3. **Write the DAC80504 codes** under a monotonic guard, through each channel's calibrated model.
4. **Lead or lag V_out:** rising current waits for V_out; falling current goes first. V_out's
   target is the learned forward voltage at that current plus headroom (1.0 V at full current,
   0.7 V at low current).

Below the tail's end point (5 µA by default) the sink holds and V_out keeps falling: the
voltage-mode tail that takes the light smoothly to dark.

### Protection

| Condition | Detection | Response |
| --- | --- | --- |
| Shorted LED | At turn-on: the probe can't pull the cathode down ([above](#turning-on)). While lit: COMP1 on the cathode tap (3.0 V), masked while V_out leads a change, and for one 10 ms reading after the LED starved with a rise still unconfirmed. Backstops in the background: V_out − V_cathode under 15 V for 20 ms (a partial short), and the tap clamped high for 50 ms whatever the mask (a dead short) | All four gate clamps from the comparator's interrupt in about 1 µs; 80–220 µs in all with the tap's 1 MΩ / 1 nF, depending on how hard the cathode is driven |
| Open LED | The cathode under 0.15 V for 200 ms with more than 50 µA asked for, and either V_out at its 38 V ceiling or the learned correction at that current 9 V or more: at any level, in the simulation 0.6–1.5 s after turning on | V_out to the floor; unconfirmed learning thrown away |
| Undervoltage | 48 V under 40 V for 20 ms | Off until it recovers |
| Buck | Power-good lost | Fault |
| Over-temperature | Four NTCs: derate from 95 / 90 / 90 / 75 °C, trip 15 °C higher. An NTC reading open or shorted for 1 s counts as too hot | Derate, then off until cool (and until a failed NTC reads again) |
| DAC | Register read-back every few ms (the reference alarm included) | Fault |
| Firmware | 50 ms independent watchdog; the buck held off in reset | Restart into a safe state |

**Fault policy.** Short, open, buck and DAC faults retry three times, then latch until cleared:
short and open 5 s apart, the buck and the DAC after 1 s (a DAC that still doesn't answer is asked
again each second). A minute without a fault gives the three retries back. Undervoltage and
over-temperature clear by themselves as often as they happen and don't count.

- **A retry** brings the light back to the level it was on, or going to, when the fault struck:
  with a 1 s fade, or after a short a slow fade from black (0.15 of the curve per second) so the
  learned table follows the LED on the way up. A light that was off or fading out stays off. A
  level sent during the fault replaces the retry level; link loss during a fault caps it at the
  link-loss level.
- **Clear** (console `clear`, or Home Assistant's Clear fault button) ends the fault and leaves the
  light off; it also gives the retries back.
- Commands from the main loop reach the 4 kHz tick through a queue of eight, so a clear and a level
  sent in the same millisecond both happen, in order.

### Background work

16× oversampled ADCs on DMA; headroom learning every 10 ms (below); the link; the console; the
status LED (D4); a deferred flash write.

### The learned forward-voltage table

V_out's target is the LED model (the datasheet's typical forward voltage and slope) plus a
correction learned per current, in 12 bins from 1 µA to 1.5 A, so V_out sits just the headroom
above this LED. Every 10 ms, with the light on, the cathode reading moves the correction at the
present current:

| Cathode | Reading | Change |
| --- | --- | --- |
| 3.0 V or more (tap clamped) | Far too much headroom | −0.2 V |
| Under 0.08 V, or the sink's op-amp at its rail | Starving | +0.2 V, **pending** |
| In between | Near the target | −10% of the error (half that on fades faster than 0.05 of the curve per second) |

Fades faster than the 1 s full-range rate only learn when the cathode is clearly high (1 V or
more above target).

There are two copies of the table. **In use** is what V_out follows. **Confirmed** is what is
saved to flash and what the controller falls back to. Lowering a correction is always safe and goes
into both (except the probe's spread to other currents, which waits to be confirmed like a rise).
Raising one only goes into the table in use: it is confirmed when the cathode settles
within 0.3 V of its target at that current, which only a real LED can make happen. A disconnected
LED starves for ever, so what it raises is never confirmed. Everything unconfirmed is thrown away
on every fault and every turn-off, and at once if the cathode jumps 1 V above target right after
starving (a lead that let go and came back). The correction is limited to ±10 V.

The confirmed table is saved by itself with the light off, at most once an hour, when any bin has
moved more than 0.1 V from what flash holds (flash is good for about 10,000 writes). `vf` on the
console prints both copies; `vfreset` (light off) clears them and saves.

### Storage

The last 2 KB flash page: magic `XTM1`, format version 1, CRC-32. It holds per-channel
calibration points, the dark current, the curve's end points, the link-loss level, the light
calibration and fleet reference, headroom settings and the confirmed forward-voltage table. A write
waits until the light is off or under 10 mA and not fading, because erasing flash stalls the CPU
for about 20 ms. A bad CRC at boot loads defaults and clears the Calibrated flag.

### Settings

Settable from Home Assistant or the console (`set id value`, `get id`, `params`):

| Id | Setting | Default |
| --- | --- | --- |
| 0 | Link-loss level, 0–1 on the brightness scale | 0.2 |
| 1 | Bottom of the curve (tail end point), amps | 5 µA |
| 2–5 | Light calibration: two (amps, lux) points | — |
| 6 | Fleet reference lux at full scale (0 = match on current) | 0 |
| 7, 8 | Headroom, high and low current | 1.0 V, 0.7 V |
| 9 | Full-scale current, amps (≤ 1.4) | 1.4 |
| 10 | Link timeout, seconds | 1.5 |
| 11 | Mean learned V_f correction (read-only) | — |
| 12 | This fixture's lux at full scale (read-only) | — |

The console commands are listed in the [build guide](BUILD_GUIDE.md#appendix-b-board-a-console).

### Board A tests

`make -C tests` runs three programs, all under AddressSanitizer and UBSan:

| Test | Checks | What |
| --- | --- | --- |
| `test_core` | 97,194 | The brightness curve and light matching, channel calibration and blend, the fade engine (every tick of a full-range fade), the LED model and its learning rules, framing, parameter storage |
| `test_link` | 85 | Link-loss detection, HOLD and the status flags at five uptimes, including either side of the 24.9 days where a signed millisecond difference wraps, and 26 days on from each |
| `test_control` | 135 | The controller on a simulated board (`sim_board.h`): V_out with its time constant, the LED's exponential current against C60, the sinks and body diodes, the cathode tap's RC and clamp, the ADC's charge sharing into the tap, COMP1's interrupt. Starts at every level, open and intermittent LEDs, shorts at start and while lit, a learned table from another module, modules 2 V below to 6 V above typical, C60 from 15 to 33 nF, fast fades, failed NTCs, the fault policy and the command queue |

`tests/test_control name...` runs some of its groups (`starts`, `open`, `intermittent`, `short`,
`bad_table`, `fault_levels`, `retries`, `shapes`, `fast_fades`, `misc`, `review`).

## The link between the boards

UART at 115200 8N1 over the ribbon. Each frame is `[type][seq][payload][CRC-16]`,
COBS-encoded and terminated by 0x00, with CRC-16/CCITT-FALSE over type to payload. It's defined
once, in [`src/core/link_protocol.h`](../firmware/board-a/src/core/link_protocol.h), and Board B
carries a verbatim copy; its tests fail if the copies drift.

| Message | Direction | Payload |
| --- | --- | --- |
| SET_LEVEL | B → A | Level 0–65535 (0 = off), fade time in ms |
| PING | B → A | None; Board B sends one every 200 ms |
| HOLD | B → A | Seconds to ignore link silence (a planned restart or OTA) |
| CLEAR_FAULT | B → A | None |
| IDENTIFY | B → A | Blink count |
| SET_PARAM, GET_PARAM | B → A | Parameter id, value, save flag |
| STATUS | A → B | Every 100 ms and after each command: target and current level, state, fault, flags, LED current and voltage, V_out, 48 V, four temperatures, firmware version, uptime, `level_link` |
| ACK, PARAM | A → B | Result; a parameter's value |

**Who owns the level.** Board B does. Board A echoes the last level it received from Board B in
every STATUS (`level_link`), so Board B re-sends only when that shows a problem: a lost frame,
Board A restarted, or Board A's link-loss fallback. A level typed on Board A's console stands
until Board B next changes the light.

**Link loss.** If Board A hears nothing for 1.5 s it blinks twice and drops to the link-loss
level (20%, or stays put if already lower; a blacked-out fixture stays dark). A planned Board B
restart sends HOLD first, so the light doesn't move; after a crash Board B restores the previous
level when it's back. When Board B starts and finds Board A already running, it adopts Board A's
level, so an OTA update never changes the light.

## Board B: ESPHome on the ESP32-S3-Zero

`firmware/board-b/xtm-common.yaml` is the device, shared by all four fixtures; `xtm-1.yaml` to
`xtm-4.yaml` set each one's name and API key. ESPHome 2026.9.0 or later, ESP-IDF framework.

### The `xtm_driver` external component

| File | What |
| --- | --- |
| `link_client.*` | The Board A link: framing, pings, level ownership, start-up, retries. No ESPHome code, so it's unit-tested on a PC |
| `sync_core.*` | The group sync logic, also ESPHome-free and unit-tested |
| `xtm_driver.*`, `xtm_light.*`, `xtm_entities.h`, `xtm_sync.*`, `xtm_wire.*` | The ESPHome glue: the hub, the light, entities, the ESP-NOW transport |
| `link_protocol.h`, `frame.h`, `frame_c.h` | Verbatim copies of Board A's files |
| `*.py` | ESPHome's code generation for each platform (light, sensor, number, switch, button...) |

**The light.** One dimmable light. Brightness goes to Board A as a 16-bit level on Board A's own
curve (so `gamma_correct` is 1.0), and a transition goes as a single "fade to X over T ms"
command that Board A runs. ESPHome's loop timing never touches the light.

**The knob.** One detent is 1% of the scale as an 80 ms fade, ×2 or ×4 when spun fast; up from
off starts at the bottom, down stops there. The push toggles with a 400 ms fade.

**Status LED** at 25 kHz, dimmed; the patterns are in the
[build guide](BUILD_GUIDE.md#the-status-led-on-board-b).

### Group sync over ESP-NOW

```mermaid
sequenceDiagram
  participant L as Lead (sync pressed)
  participant F1 as Follower
  participant F2 as Follower
  L->>F1: target + remaining fade (broadcast, HMAC)
  L->>F2: target + remaining fade
  Note over L,F2: repeated after 100 and 300 ms, then once a second
  F1->>F1: fade to the lead's level
  F2->>F2: fade to the lead's level
  Note over F2: turning F2's knob takes it out of the group
  Note over F1: no packet for 5 s → F1 lets go, keeps its level
```

Press sync on any fixture and it becomes the lead; press it on another and the lead moves there;
press it on the lead to end the group. Every packet carries an HMAC-SHA256 tag under the shared
`sync_key`, so other groups and anyone else's radio are ignored. ESP-NOW uses the Wi-Fi radio's
channel, so all fixtures in a group must be on the same access point. A fixture that restarts
while a group is running rejoins it.

### Entities

Light; LED current and voltage; driver output and 48 V input voltages; four temperatures; driver
state, fault, sync role and firmware; link, derating, calibrated and light-matched flags; clear
fault, identify and restart buttons; Board A's settings (link-loss level, bottom current,
full-scale current, fleet reference light, link timeout); a Sync lead switch.

### Tests

| Test | Checks |
| --- | --- |
| `make -C tests` | 89: the link client and sync logic, including 30% packet loss |
| `tests/host/run_host_test.py` | 43, end to end: ESPHome's Linux build of the component against a simulated Board A on a pseudo-terminal, driven through the native API as Home Assistant does (transitions, knob, settings, a lost frame, a Board A reset, link silence, planned and unplanned restarts, power-up restore) |
| `tests/host/check_sync_glue.py` | Compiles the ESP-NOW glue against ESPHome's real headers |

## Known limitations

Nothing here has run on hardware yet: the figures come from the simulated board.

- **An open LED below about 50 µA (`b` 0.18 at the default 1.4 A full scale) isn't reported.** Nothing flows and nothing is
  harmed; the light is just dark, and reconnecting it is normal. Above that it's reported within
  about 1.5 s at any level.
- **Leakage at the bottom of the range when hot.** The 68 nA of FET leakage budgeted at room
  temperature is already 1.4% of the 5 µA bottom; drain leakage grows steeply with temperature,
  and Q1 runs near 127 °C at full output in 45 °C air. Right after a long run at full output the
  bottom of a fade may sit brighter until Q1 cools. Measure it at bring-up (bottom current with
  Q1 hot) before relying on 5 µA; raising the **Bottom current** setting is the remedy.
- **The learned table is only as good as the simulation's LED.** It models the module's forward
  voltage as the datasheet's curve shifted and tilted; a real module's shape at the bottom of the
  range, and C60's real value, are the first things to check at bring-up (`vf` after a few fades).
- **A settings save pauses protection for up to 40 ms.** Erasing the parameter page (22 ms typical,
  40 ms worst case) stalls every fetch from the G431's single flash bank, and `hw_flash_store()`
  masks interrupts for it anyway. The 4 kHz tick and the comparator's short trip wait it out. Saves
  only happen with the light off, or below 10 mA with no fade running, so a short during one puts
  at most about 0.4 W into a sink, and the DAC holds the light steady meanwhile. A link frame
  arriving then may be lost; Board B's resends cover it.

## Not written yet

Reflashing Board A from Board B. The ribbon carries BOOT0 and NRST for it and the component
already drives both (the Restart driver button pulses NRST), but the STM32 bootloader client
isn't written: flash Board A with the STLINK.
