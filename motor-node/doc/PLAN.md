# Motor node — plan

A self-contained closed-loop stepper node: STM32G0B1 + TMC2209 + AS5600 on a
NEMA 17 back plate, controlled over CAN, programmed over USB-C. It replaces
the passive motor board (`hardware/motor-pcb`, rev A, kept as is) and moves
the motor driver off the control panel.

Status: **phase 4 done** (2026-11-23, branch `hw/motor-can-node`): node
schematic in `hardware/`, node firmware in `firmware/`, panel CAN side in `firmware/panel`, panel rev B
schematic in `hardware/blinds-pcb`. Phase 6: node placed, routing open. See the phase status further down.

## Why

Rev A carried the four coil wires and I2C in the same RJ45 cable. As
expected, the phase currents corrupt I2C. Moving the driver onto the motor
keeps coil currents and I2C on one small board. Only DC power and a
differential CAN pair go through the cable.

| Gains | Costs |
|---|---|
| I2C is ~5 mm of trace, can run at 400 kHz–1 MHz | A second firmware plus a protocol to keep in sync |
| No chopped phase current in the cable, safe to unplug | Dense 42 mm board, 4 layers, QFN/LQFP: needs PCBA or stencil + hot air |
| Deterministic stepping and 1 kHz encoder sampling, no WiFi jitter | Step generation must be rewritten (FastAccelStepper has no STM32 support) |
| DIAG/StallGuard and INDEX connected (no free ESP32 pins for them today) | TMC2209 heat plus motor heat on one board |
| VM, temperature, TMC flags, CAN error counters reported | Position persistence moves into the node's flash (wear levelling) |
| Several motors per bus; reusable in other projects | Classic CAN only (ESP32 TWAI): no CAN FD, no ST ROM CAN bootloader |
| Panel loses the StepStick module (tallest part) and 5 GPIOs | Panel needs a rev B |

## Decisions

| # | Decision |
|---|---|
| D1 | Board stays **42.3 × 42.3 mm** (motor outline), AS5600 centred on the motor side, 31 mm M3 pattern |
| D2 | **4 layers** (sig / GND / power+GND / sig). "Everything SMD" means **no plug-in modules**: TMC2209, MCU and transceiver are bare chips. THT connectors are fine |
| D3 | **No RJ45 on the node.** Two identical locking 4-pin connectors (BUS IN / BUS OUT, wired in parallel) for daisy-chaining. Panel rev B uses the same connector (see "Cable") |
| D4 | Repo restructure: `firmware/` → `firmware/panel/`; the node lives in a **self-contained top-level `motor-node/`** so it can later leave with `git subtree split --prefix=motor-node` |
| D5 | Node firmware: **PlatformIO + STM32duino**, with HAL/LL used directly for FDCAN, timers and flash |
| D6 | `hardware/motor-pcb` (rev A) stays untouched, it may still be fabricated |
| D7 | **MCU stays STM32G0B1, no WiFi on the node** (ESP32-S3 node considered and rejected on 2026-11-20). An antenna does not fit a 42 mm board on a steel motor inside an enclosure. WiFi TX peaks would need a 3.3 V buck. Two control paths need ownership rules, and every node would become a network device. WiFi stays at the edge of the bus: the panel is the gateway, and other projects can use a small CAN↔WiFi bridge (ESP32-C3/C6 + transceiver) |

## Repo layout (target)

```
firmware/panel/            ESP32 panel firmware (moved from firmware/)
hardware/blinds-pcb/       panel board (rev B changes, see below)
hardware/motor-pcb/        rev A passive motor board (frozen)
motor-node/                ← everything reusable, future own repo
  hardware/                KiCad project, libs, 3D, fab
  firmware/                STM32 PlatformIO project (+ bootloader config)
  protocol/                motor_can_protocol.h (header-only, no Arduino deps), PROTOCOL.md
  tools/                   its own copies of any script helpers (no ../blinds-pcb imports)
  doc/                     this plan, design notes, pinmap, bring-up
```

Rules so the extraction stays painless:
- Nothing under `motor-node/` references a path outside it. The rev A
  scripts import `../blinds-pcb/tools/gen_schematic/sch.py`; the node gets
  its own copy instead.
- Nothing about blinds goes into the node (no percent, no open/closed
  semantics), only ticks, steps, limits and parameters.
- The panel uses the protocol as a PlatformIO library:
  `lib_deps = symlink://../../motor-node/protocol` today, and a git URL
  once it is a separate repo.
- Keep node commits limited to `motor-node/` where possible: a cleaner
  subtree history.

## Bus: connector, pinout, cable

**Connector: Molex Micro-Fit 3.0, 2 × 2, right angle, THT** (≈ 5 A per
contact, positive latch, polarised, common and cheap). On the node:
J_IN and J_OUT, pin-for-pin in parallel. On the panel: one (it is always
the end of the bus). *To check:* the 2 × 2 pinout used by BTT/Klipper CAN
toolhead boards (EBB36/42, U2C); copying it lets off-the-shelf toolhead
cables work. Use it unless it puts CAN on non-adjacent pins.

Working pinout (power pair and CAN pair each on adjacent contacts):

| Pin | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| Signal | VM (12–24 V) | GND | CANH | CANL |

Alternatives considered: XT30(2+2) (good, used on newer BTT boards, less
common in shops here), JST-XH (no latch), JST-GH (1 A contacts, too small
for VM), M12 (bulky, expensive).

**Cable:** 4 conductors with CANH/CANL twisted together and VM/GND twisted
together. Easiest source is Cat5e: one pair for CAN, one pair for VM/GND
(24 AWG: ≈ 0.34 V drop at 1 A over 2 m, fine at 12 V). For longer runs or
24 V at higher current, 22–20 AWG for the power pair.

**Keeping RJ45 on the panel with an adapter (asked about):** not nonsense.
It is how wall-box installs work (RJ45 keystone → short pigtail), and it
allows any off-the-shelf patch cable. But it adds a connector pair, a part
in the motor enclosure, and the "not Ethernet" hazard. Since the panel is
being revised anyway, **native Micro-Fit on both ends** is the plan. If
the panel-to-window run ever needs to be long or go through a wall, add a
keystone pair then. The RJ45 side should use CiA 303-1
(1 CANH, 2 CANL, 3/6/7 GND, 4/5/8 VM).

**CAN:** classic CAN, 500 kbit/s, 11-bit IDs, sample point ≈ 87.5 %.
Split termination (2 × 60 Ω + 4.7 nF) on every board. On the node, a
**solder jumper, default closed**: open it on nodes in the middle of a chain.
The panel is always terminated.

## Node hardware

Hierarchical sheets, so blocks can be copied into other boards (the CAN
sheet goes into the panel too).

### power
```
J_IN/J_OUT VM ─ PTC ─ P-FET reverse protection ─ TVS ─┬─► TMC2209 VS: 100 µF SMD electrolytic + ceramics
                                                      ├─► VM divider → ADC (brown-out: save position)
                                                      └─► AP63205 buck → +5V ─┬─► CAN transceiver VCC
                                                                               └─ Schottky ─┐
USB VBUS ────────────────────────────────────────────────────────────── Schottky ─┴─► 3.3 V LDO → MCU, AS5600, TMC VIO, transceiver VIO
```
- The AP63205 is the panel's buck (same part and layout), with a smaller 4 × 4 mm
  inductor, because the load is ≈ 150 mA.
- With USB only, the MCU, AS5600 and console run, while the TMC2209 and transceiver are off.
  USB never back-feeds VM or the buck.
- All VM parts are rated ≥ 35 V so the board is reusable at 24 V. The TVS is a
  per-build choice (SMBJ15A for 12 V). At 24 V the TMC2209's 29 V absolute
  maximum leaves little margin: document it.
- BOR option byte ≈ 2.8 V.

### mcu: STM32G0B1CBT6 (LQFP48)
- 8 MHz HSE crystal (CAN timing), PLL → 64 MHz; USB from HSI48 + CRS.
- RESET and BOOT (PA14-BOOT0) SMD tact switches; SWD on a Tag-Connect
  TC2030 footprint (pads only).
- Pins validated in a committed CubeMX `.ioc`: USB PA11/PA12, FDCAN
  (e.g. PB0/PB1 as on the EBB boards), I2C, USART single-wire half-duplex
  for the TMC2209, STEP on a timer channel, INDEX on a timer input, DIAG on
  an interrupt, ADCs (VM, NTC, AS5600 OUT).
- 2 status LEDs (power/CAN, fault), or one RGB.
- Node ID in flash, default derived from the chip UID; optional 2-bit ID
  solder jumpers on spare pins.

### usb
16-pin USB-C 2.0 receptacle (device), **separate** 5.1 k on CC1 and CC2,
USBLC6-2SC6 on D+/D−, short matched pair over solid GND. Put it on an edge
reachable when mounted if the layout allows. Otherwise USB is for the
bench and updates go over CAN.

### can
TCAN1044AV or TJA1051T/3 (same SOIC-8 pinout: 1 TXD, 2 GND, 3 VCC 5 V,
4 RXD, 5 VIO, 6 CANL, 7 CANH, 8 STB → MCU GPIO). ±58 V bus-pin tolerance,
because CAN shares the cable with VM. CAN ESD diode (PESD2CAN / ESD2CAN24
class). Split termination with a jumper. Optional common-mode choke footprint.

### driver: TMC2209-LA (QFN-28)
- Sense 2 × 0.11 Ω 1206 (`TMC_R_SENSE` unchanged); charge pump 22 nF +
  100 nF; 5VOUT 2.2 µF + 100 nF; VIO 100 nF.
- VREF → GND through a 0 Ω, with a divider footprint left unfitted. Zero
  current until UART config (safe boot), and the divider allows standalone use elsewhere.
- PDN_UART → STM32 USART in half-duplex (no 1 kΩ trick); MS1/MS2 GND
  (address 0); SPREAD GND; CLK GND; ENN pull-up (off during boot).
- Exposed pad: via array into the inner GND planes; NTC next to it.
- Motor: **JST-XH 4-pin SMD** (S4B-XH-SM4-TB), same pinout as rev A J2
  (1 A1, 2 A2, 3 B1, 4 B2).
- TVS on VM near the chip.

### encoder: AS5600 (unchanged)
Centred on the motor side with 100 nF + 1 µF; 4.7 k pull-ups; DIR → MCU
GPIO (replaces JP1); OUT → ADC/timer (backup angle, magnet check). Same
magnet and air-gap rules as rev A (0.5–3 mm). Coil tracks ≥ 7 mm from U1.

### aux (reuse)
SMD JST-SH 4-pin: 3V3, GND, 2 GPIOs with ESD + RC (endstop/limit switch,
extra I2C sensor).

## Placement concept

- Motor side: only U1 (AS5600) and its two caps, on the axis.
- Outer side: J_IN and J_OUT side by side on one edge; motor XH on the
  opposite edge with the TMC2209 in that corner (short coil tracks, far
  from U1); MCU near the centre; USB-C on a free edge; buck and transceiver
  next to J_IN.
- Heights: Micro-Fit right-angle ≈ 9.9 mm, electrolytic ≈ 7.7 mm. Check
  against the motor mount before routing.
- Assembly: JLC PCBA. AS5600 had low LCSC stock (rev A): plan to consign it.
- Routing: interactive in KiCad (not the grid-router scripts). Order: buck
  → TMC power and pad → USB pair → crystal → CAN → rest.

## Firmware

### Node (`motor-node/firmware`)
- **Motion:** STEP from a timer interrupt, trapezoidal ramp, retarget while
  moving, position in microsteps.
- **Encoder:** AS5600 at 1 kHz over 1 MHz I2C; port of `MagneticEncoder`
  multi-turn unwrap.
- **Servo:** port from `blinds.cpp`: following-error stall window, settle
  and correct (max 3), ratio measurement, jog, soft limits (min/max
  ticks). StallGuard via DIAG as a second stall signal. Units: encoder
  ticks.
- **Driver:** TMCStepper over half-duplex USART, same settings as
  `FastStepper::configureDriver()`.
- **Persistence:** parameters plus position in a wear-levelled flash log;
  immediate save when VM drops.
- **Safety:** IWDG; if the host heartbeat is lost for > 500 ms while moving,
  stop; bus-off auto recovery; motor disabled until configured.
- **USB CDC console** in the style of today's serial console.
- **Boot:** ROM USB DFU (BOOT button, unbrickable) → Katapult-style
  bootloader (USB and CAN, first 8–16 KB) → application. The panel can update
  the node over CAN.
- Bonus: the board can run candleLight to become a USB-to-CAN sniffer.

### Protocol (`motor-node/protocol`)
`id = cmd (5 bit) << 6 | node_id (6 bit)`: the command sits in the high bits, so
ESTOP wins arbitration on any node (see [`PROTOCOL.md`](../protocol/PROTOCOL.md)).
- Motion: MOVE_ABS (ticks, vmax, accel), MOVE_REL, JOG, STOP, ESTOP,
  SET_POSITION, MEASURE_RATIO, CLEAR_ERROR.
- Config: PARAM_GET / PARAM_SET (id, value), PARAM_SAVE.
- Housekeeping: HEARTBEAT both ways (protocol and firmware versions),
  REBOOT, ENTER_BOOTLOADER.
- Telemetry broadcast: 25 Hz moving, 2 Hz idle. Ticks, raw angle, steps,
  state, error, VM, temperature, TMC flags, TEC/REC.
- The panel refuses a node with an incompatible protocol version and offers
  a firmware update.

### Panel (`firmware/panel`)
- `MotorAxis` interface under `Blinds`: `CanAxis` (real), `SimAxis`
  (today's SimStepper + SimMagneticEncoder, so the sim/ui/web tests keep
  working), optional `LocalAxis` (today's STEP/DIR code, for the
  breadboard).
- `Blinds` keeps percent, open/closed calibration, schedules; it pushes the
  calibrated range to the node as soft limits.
- TWAI on freed pins: TX GPIO17 (or 27), RX GPIO35. STEP/DIR/EN/UART leave
  `config.h`.
- UI/web: node diagnostics, "motor node offline" error, node firmware
  upload over CAN, `/api/driver` from telemetry.
- New test apps: `can` (scan, heartbeat), `node` (drive the node from the console).

## Panel rev B (`hardware/blinds-pcb`)

- Remove A1 + sockets, C11, C12, C13, R5, R6, RJ45 J2, phase routing.
  Keep R7/R8 and J3 as the local spare I2C.
- Add the CAN sheet (transceiver VCC from +5V, VIO 3.3 V, termination
  fitted, ESD), one Micro-Fit 2 × 2 instead of the RJ45, a PTC on the outgoing VM.
- Optional: P-FET/eFuse on GPIO26 so the ESP32 can power-cycle the node.
- Freed GPIOs: 14, 26, 27 and one of 17/35 (STB, node power, spare).
- Enclosure: the connector opening changes (`mech/panel_mech.py`).
- **Edit by hand in KiCad.** `place.py` and `route.py` must not be re-run (they
  would undo the hand edits; see `doc/pcb-layout.md`).

## Phases

| Phase | Work | Done when |
|---|---|---|
| 0 | Repo restructure (`firmware/panel`, `motor-node/`), protocol v0 draft | Panel firmware builds from its new path; `PROTOCOL.md` written |
| 1 | Node schematic + CubeMX `.ioc` pin check + BOM with LCSC checks | ERC clean, pins validated, design notes written |
| 2 | Node firmware on the host: STM32G0B1 skeleton (builds in CI) + hardware-independent logic (ramp generator, servo loop, state machine, parameters, protocol handling) tested on the PC against a simulated motor, encoder and bus | Native tests pass, G0B1 env builds |
| 3 | Panel CAN side: `MotorAxis` interface (CanAxis / SimAxis / LocalAxis), TWAI driver, loopback test on the existing ESP32 | Panel builds, loopback test passes, behaviour unchanged with LocalAxis |
| 4 | Panel rev B schematic | ERC clean |
| 5 | Hardware spike (when the parts arrive): Nucleo-G0B1RE + TMC2209 module + AS5600 breakout + transceiver boards ↔ ESP32 devkit + transceiver | Closed-loop move over CAN, stall detected, firmware update over CAN; findings folded back into the schematic |
| 6 | Node placement + 3D check against the motor mount, routing (4 layers). May start before phase 5 ends, frozen only after it | Clearances confirmed, DRC + parity clean |
| 7 | Panel rev B layout | DRC clean |
| 8 | Pre-order review, gerbers, BOM, CPL. **Gated on phase 5 passing** | Ordered |
| 9 | Bring-up: power at current limit → USB DFU → TMC UART → motor → AS5600 → CAN → panel | Each step passes its test command |
| 10 | Soak: 2 m cable, full current, hours of moves | CAN TEC/REC stay 0; AS5600 jitter same with coils on/off |
| 11 | Docs updated, rev A docs marked superseded | — |

The order was changed on 2026-11-20 so that the Nucleo spike (about 2 weeks for
delivery) no longer blocks the work. Phases 1–4 need no hardware. The spike
gates the PCB order, not the design.

Parts to order for phase 5: Nucleo-G0B1RE, 2× 3.3 V CAN transceiver boards
(SN65HVD230 or TJA1051), Micro-Fit 3.0 2×2 connectors + crimps + wire for a test
cable, and optionally a USB-CAN adapter (CANable or similar) for sniffing.

Status: **phase 0 done** (2026-11-20). Panel firmware builds from `firmware/panel`, protocol v0 in `protocol/PROTOCOL.md`, host test passes (C++11 and C++17).
**Phase 1 done** (2026-11-20): generated hierarchical schematic (`hardware/tools/gen_schematic.py`, 7 sheets),
netlist check 303/303 pins, ERC 0 violations, MCU pin check 0 problems, BOM in `hardware/doc/bom.md`
(LCSC numbers later), datasheet checks recorded in `hardware/doc/design-notes.md`. Open until the Nucleo
spike: nBOOT_SEL default and ROM USB DFU on the G0B1.
**Phase 2 done** (2026-11-23): `firmware/` with the node core in `lib/node_core` (37 native tests against a
simulated motor, encoder, TMC2209, flash and bus, including power cuts during flash writes) and STM32 drivers
(FDCAN, TIM3 step pulses, TMC2209 single-wire UART, AS5600 at 1 MHz, flash log, ADC, IWDG, ROM DFU entry).
`pio run -e node` and `-e nucleo` build without warnings. Untested on hardware until phase 5. Thermistor
corrected to B3380 in the schematic.
**Phase 3 done** (2026-11-23), build-verified only: `MotorAxis` under `Blinds` with `LocalAxis` (the old
closed loop moved over unchanged), `SimAxis` and `CanAxis` (heartbeat, auto-arm, parameter sync with
read-back, soft limits from the calibrated range, ratio read from the node, telemetry for `/api/driver`),
TWAI driver in `lib/can`, `blinds-can` env (`MOTOR_CAN=1`), `can` test app (loopback self-test of every
frame type + bus monitor). Envs `blinds`, `blinds-can`, the tests and the unit tests build. The loopback
has not been run on an ESP32 yet (needs a GPIO17→GPIO35 jumper or a transceiver). Left for later: node
firmware upload over CAN, the `node` console test, UI pages for node diagnostics.
**Phase 4 done** (2026-11-23): panel rev B schematic, regenerated from `tools/gen_schematic/layout.py`.
A1, its parts and the RJ45 removed; TJA1051T/3 (TXD 17, RXD 35, S on GPIO14 with a pull-up: silent until
the firmware starts the port), split termination always fitted, PESD2CAN, Micro-Fit 2×2 J2 with this
node's pinout. Optional node power switch fitted: PTC 1.5 A + Si2319CDS high-side switch with ≈ 1 ms soft
start, driven by a 2N7002 from GPIO26 (pulled up: node on by default). GPIO27 spare. ERC 0, netlist
check 0 problems. Panel firmware: `PIN_CAN_S` / `PIN_NODE_PWR` in `config.h`, `TwaiPort` drives S,
`CanAxis` keeps the node powered, `can` test app key `p` power-cycles the node; all envs build. The
panel PCB stays rev A until phase 7.
**Phase 6 in progress** (2026-11-24): placement done and committed.
- `hardware/tools/build_pcb.py` builds the 4-layer board: F signal, In1 GND, In2 +3.3V, B signal.
- `silk_pcb.py` does the silkscreen.
- `route_pcb.py` fans GND/+3.3V out to the planes, autoroutes with Freerouting, then widens the power
  tracks.
- Placement DRC: 0 errors, schematic parity 0.
- **Routing open:** Freerouting 2.1.0 leaves about 60 connections unrouted under every setting tried.
  Best so far (2026-11-27, not committed): GND plane on In1 only and In2 used as a third signal
  layer, 43 unconnected. Next: a grid router like the panel's, Freerouting 1.9.0 (needs a display)
  or hand routing.
- The mount check is reduced to the height notes in `hardware/README.md`, since the mount will be
  redesigned.

**Phase 7 done** (2026-11-27): panel rev B layout. The rev A board was edited in place by
`hardware/blinds-pcb/tools/pcb_revb/revb.py` (scripted instead of by hand; `place.py` and `route.py`
not re-run): TMC2209 module, its parts and the RJ45 removed, the 19 rev B parts placed in the
freed top-left corner (Micro-Fit J2 on the top edge), new connections routed with the panel's grid
router around the existing copper. DRC 0 errors, 0 unconnected, parity clean, no silkscreen
warnings. `mech/panel_mech.py` has no connector opening, so nothing to change there. The panel
`fab/` files are still rev A; phase 8 exports rev B. Details: `hardware/blinds-pcb/doc/pcb-layout.md`
("Rev B edit").

## To check during the schematic phase

- BTT/Klipper Micro-Fit 2 × 2 CAN pinout (adopt if sensible).
- STM32G0B1 FDCAN pin options and Katapult support for the chosen pins.
- TCAN1044AV / TJA1051T/3 LCSC stock; TMC2209-LA and STM32G0B1CBT6 stock.
- ESP32 TWAI errata for the panel's chip revision.
- Micro-Fit right-angle part number with board pegs, and its height.
