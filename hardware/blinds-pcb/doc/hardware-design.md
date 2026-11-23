# Hardware design notes — control panel board

What each part of the circuit does and why its values were chosen, so every
decision can be checked. Companion files: [`pinmap.md`](pinmap.md) (pins and
connectors), [`bom.md`](bom.md) (parts), [`PLAN.md`](PLAN.md) (work log).

Status: **rev B schematic done (2026-11-23): CAN bus to the motor node
instead of the on-board stepper driver. The PCB is still the rev A layout**
until the rev B layout is done; sections 4, 5 and 9 describe rev B.
Rev A (schematic and PCB) was reviewed before ordering on 2026-11-15.
Items marked *to check* are open; most are checks on parts you already own.
Layout notes: [`pcb-layout.md`](pcb-layout.md).

## Overview

```
12 V jack ─ fuse ─ diode ─ TVS ─┬─────────────── +12V ──► PTC + switch ──► motor node (J2)
                                 │                  └────► 12 V sense divider ─► GPIO36
                                 └─ AP63205 buck ─ +5V ─┬─► WS2812 ring + level shifter
                                                         └─ diode ─► NodeMCU 5V pin
                                                         └─► CAN transceiver VCC
                                                                       └─ on-board regulator ─ +3V3 ─► knob, LCD,
                                                                          transceiver VIO, sensors
```

Three rails:

| Rail | Source | Loads | Worst case |
|---|---|---|---|
| +12V | Wall adapter, 12 V 2 A | Motor node (via J2), buck | Node ≈ 1 A + buck input ≈ 0.6 A |
| +5V | AP63205 buck (2 A) | NodeMCU, 10 LEDs, level shifter, | ≈ 1.2 A |
| +3V3 | NodeMCU's own regulator | ESP32, transceiver VIO, pull-ups, LCD | Small external loads only |

## 1. Power input

**Chain:** barrel jack → PTC fuse → series Schottky → TVS → `+12V`.

- **Barrel jack DC005-T20** (3 A, 2.0 mm pin, takes 5.5 × 2.1 plugs). The
  first choice, C16214, is rated only 1 A. The plated slots of J1 are
  3.6 mm long, so either jack fits.

- **PTC fuse, 2 A hold, 33 V.** Opens on a short and resets when it cools.
  The voltage rating must exceed the supply; 16 V parts are too marginal for
  a 12 V adapter that may idle at 13 V or more.
- **SS54 series Schottky.** If a centre-negative adapter is plugged in,
  nothing conducts. Cost: about 0.4–0.5 V drop, so `+12V` is really ≈ 11.5 V.
  The motor does not care. Power lost at 1.5 A ≈ 0.7 W, fine for an SMA part
  with some copper around it.
- **SMBJ15A TVS.** Plugging a live adapter into ceramic capacitors can ring
  to nearly twice the input voltage. The TVS ignores anything up to 15 V and
  clamps spikes at roughly 24 V, below the motor node's TMC2209 (28 V) and AP63205 (35 V
  absolute maximum) limits.
- **Order matters:** the TVS sits after the diode so a reversed supply cannot
  forward-bias it.

## 2. 5 V buck (AP63205WU)

A buck converter instead of a linear regulator because dropping 12 V to 5 V
at 1 A linearly would burn 7 W; the buck loses about 0.5 W.

Values come straight from the datasheet (Diodes DS41326, Table 3, fixed 5 V):

| Part | Value | Why |
|---|---|---|
| Inductor | 4.7 µH, shielded, Isat ≥ 3 A | Datasheet value. Saturation current must exceed the 2 A load plus ripple. Shielded keeps noise away from the knob and I2C. |
| Input cap | 2 × 10 µF 50 V (1206) + 100 nF | Datasheet asks 10 µF. A 10 µF ceramic has roughly half its capacitance left at 12 V bias, hence two, and 50 V rated. |
| Output cap | 2 × 22 µF 16 V | Datasheet value. |
| Bootstrap cap | 100 nF, BST to SW | Datasheet value; powers the internal high-side switch driver. |
| FB (pin 1) | Wired directly to the 5 V output | Fixed-output part: no feedback divider. |
| EN (pin 2) | Tied to VIN | Datasheet: "attach to VIN or leave open for automatic startup". Rated to 35 V. |

Pinout (TSOT-26): 1 FB, 2 EN, 3 VIN, 4 GND, 5 SW, 6 BST.

**This is the one block where layout matters a lot** (see PCB notes): input
capacitor tight against VIN/GND, short SW node, ground plane underneath.

## 3. NodeMCU supply

- `+5V` reaches the NodeMCU 5V pin through a **DSK34 Schottky** (3 A,
  SOD-123FL on the SOD-123 pads). Without it, plugging in USB while the
  12 V adapter is off would power the LED ring and back-feed the buck output
  from your computer's USB port. With it, USB only powers the NodeMCU. It
  drops about 0.37 V at 0.5 A, so the pin sees about 4.6 V.
- **Headroom.** The NodeMCU's AMS1117-type regulator needs about 1.1 V, so
  4.6 V is enough but not lavish. That is why D5 has its own track straight
  from C21 (the buck side of the `+5V` net) instead of sharing the LED ring's
  arc: LED current and its PWM ripple stay off the ESP32's supply.
- 10 µF + 100 nF at the 5V pin, 100 nF at the 3V3 pin.
- This NodeMCU has **no diode** between its USB 5 V and the 5V pin (confirmed
  by the owner). So with both supplies connected, whichever is higher feeds
  the module, and D5 keeps USB away from the buck and LEDs. One case to
  avoid: 12 V on and the USB cable in a switched-off computer — about 4.6 V
  would then reach that computer's USB port.

## 4. CAN transceiver (TJA1051T/3) — rev B

Rev B moves the stepper driver and the encoder to the motor node
([`../../../motor-node/`](../../../motor-node/README.md)); the panel only
talks to it over CAN (500 kbit/s, protocol in `motor-node/protocol/`). The
rev A TMC2209 module, its sockets, bulk capacitor and UART parts are gone.

| Pin | Connects to | Why |
|---|---|---|
| TXD / RXD | GPIO17 / GPIO35 | ESP32 TWAI controller. Same pins as the rev A TMC UART, so firmware and breadboard agree. |
| VCC | `+5V`, 100 nF + 10 µF (C33, C34) | The bus driver needs 5 V; the buck has plenty of margin. |
| VIO | `+3V3`, 100 nF (C35) | Logic thresholds and RXD level follow VIO, so RXD is safe for the ESP32. |
| S | GPIO14, 10k pull-up (R19) | High = silent (receive only). The transceiver cannot disturb the bus while the ESP32 boots, is flashed or crashes; the firmware drives S low when the CAN port starts. |
| CANH / CANL | J2 pins 3 / 4, TP6 / TP7 | |

**Termination.** The panel is always one end of the bus, so it is always
terminated: split termination, 2 × 62 Ω (R17, R18) with 4.7 nF (C32) from
the midpoint to GND. It equals 124 Ω for the differential signal and filters
common-mode noise. 1206 resistors because a shorted bus wire puts up to 5 V
across them. The last motor node terminates the other end.

**ESD.** PESD2CAN (D16) on CANH/CANL at the connector: the cable is the
part people touch.

## 5. Motor node power switch — rev B

The node gets its motor supply through the same connector:

```
+12V ─ F2 1.5 A PTC ─ Q2 Si2319CDS (P-FET, source to F2) ─► J2 pin 1 (BUS_VM)
                        gate: R20 10k to source, R21 10k to Q3 drain,
                              C36 47 nF gate–drain
GPIO26 (R22 10k pull-up) ─► Q3 2N7002 gate, source to GND
```

- **On by default.** R22 pulls Q3's gate high, so the node is powered from
  reset; the firmware pulls GPIO26 low to power-cycle a stuck node (test
  app key `p`) or to save power.
- **Gate drive.** R20/R21 divide 12 V to Vgs ≈ −6 V: fully on (Si2319CDS
  Rds(on) under 0.1 Ω) and far from its ±20 V gate limit, even at 15 V input.
- **Soft start.** C36 makes Q2 ramp the output in about 1 ms, so the
  inrush into the node's ≈ 100 µF bulk capacitor stays near 1.5 A instead of
  a short-circuit spike that would droop +12V and reset the buck.
- **Fuse.** F2 (1.5 A hold) protects the cable and connector from a short at
  the node; the node has its own fuse too. The node's motor current comes
  through here, so keep the node's motor current setting at or below about
  1 A RMS (supply current is lower than phase current).

## 6. LED ring (10 × WS2812B)

- **Why a level shifter.** A WS2812B powered from 5 V wants at least 3.5 V
  for a logic high. The ESP32 gives 3.3 V: it often works on the bench and
  then flickers. The **74AHCT1G125** runs from 5 V, accepts 3.3 V as high
  (TTL thresholds — that is the "T" in AHCT) and outputs a clean 5 V. Its
  enable pin is tied to GND (always on).
- **10k pull-down** on the buffer input keeps the LEDs dark while the ESP32
  pin floats during boot.
- **100 Ω series resistor** after the buffer damps ringing on the trace.
- **100 nF at every LED**, plus one **470 µF** capacitor where 5 V enters the
  ring.
- **Current.** Up to 60 mA per LED at full white → 0.6 A for ten. Limit it in
  firmware (for example FastLED's `setMaxPowerInVoltsAndMilliamps`).
- The last LED's DOUT goes to a test pad, handy for debugging or extending.

## 7. Knob (ALPS EC35A1520402) and centre button

- Encoder outputs A and B each get the filter commonly used with mechanical
  encoders: **10k pull-up**, then **10k in series with 10 nF to GND**. The
  RC (0.1 ms) removes the fastest contact noise without slowing fast turns.
  The EC35A datasheet allows up to 5 ms of chatter, so the firmware's
  quadrature decoding still does the real debouncing, as it does today.
- Common pin C and the metal mounting tabs go to GND.
- 15 pulses / 30 detents → 2 transitions per detent, which matches
  `KNOB_TRANSITIONS_PER_DETENT 2`.
- **Centre button:** a tact switch on the knob axis, pressed by the floating
  screen riser described in the PDF. 10k pull-up + 100 nF. The pull-up is
  mandatory here because GPIO34 has none inside.

## 8. Display connector (GC9A01)

8-pin JST-PH (2.0 mm, SMD, side entry) in the module's own order (BLK, CS,
DC, RES, SDA, SCL, VIN, GND). It is surface-mount so that it can sit on the
back under the knob, 18 mm from the wire slot; a through-hole part would
have to stay outside the LED ring. BLK is driven directly by PWM from GPIO25, as it is today. VIN is
fed from 3V3, as on the breadboard; 10 µF + 100 nF sit at the connector.

## 9. Motor node bus connector (J2, Micro-Fit 2×2)

Molex Micro-Fit 3.0, 2 × 2, right-angle (43045-0421), the same family as the
motor node's IN/OUT connectors: 1 VM, 2 GND, 3 CANH, 4 CANL. Latching, keyed,
5 A per contact. Cable: CANH/CANL as a twisted pair, VM/GND in 20–22 AWG.
Turn the node off (GPIO26) or the 12 V before plugging or unplugging it.

The spare I2C header (J3, with R7/R8 pull-ups and C14) stays for future
sensors; the encoder no longer comes to the panel.

## 10. Sensing and extras

- **12 V sense.** 100k over 22k divides 12 V to 2.16 V (15 V → 2.70 V), inside
  the ESP32 ADC range. 100 nF across the lower resistor filters noise. Use:
  the firmware can notice power dropping and save the blind position before
  the rails collapse, and can report supply voltage.
- **Ambient light.** TEPT4400 3 mm phototransistor (Q1) from 3V3, with 4.7k
  (R14) to GND; the voltage on GPIO39 rises with light. It is a through-hole
  part mounted lying flat at the board edge, so it looks sideways through the
  opening on the side of the enclosure, which is not visible from the front.
  R14 sets the sensitivity: tune it on the finished unit. Datasheet: about
  200 µA at 100 lx (15–70 µA at 20 lx, three bins), so with 4.7k the reading
  reaches the ADC's usable top (about 2.45 V at 11 dB) near 250 lx. Use 2.2k
  if the opening sees daylight. *To check:* pad 1 (square) is the collector;
  compare with the C/E marking of the part before bending the leads.
- **RESET and BOOT buttons**, side-mounted: RESET pulls the NodeMCU EN pin to
  GND, BOOT pulls GPIO0 to GND.
- **Spare I2C header** (3V3, GND, SDA, SCL) for future sensors.
- **Power LEDs** on 12 V (4.7k → ≈ 2 mA) and 5 V (1k → ≈ 3 mA).
- **Test points** on +12V, +5V, +3V3, GND, LED DOUT, CANH and CANL.

## PCB notes (for the layout phase)

| Topic | Rule |
|---|---|
| Stack | 2 layers, 1.6 mm, 1 oz copper; bottom layer mostly solid GND |
| Track widths | +12V and motor phases 1.0 mm; +5V 0.6–0.8 mm; signals 0.25 mm |
| Clearance / vias | 0.2 mm minimum; vias 0.6 mm pad / 0.3 mm drill |
| Buck | Copy the datasheet layout: input caps touching VIN/GND, tiny SW copper, inductor next to SW, GND vias at the caps, no signals under the inductor. GND pads of U1, C1–C3, C5, C6 and D2 join the zones solidly (no thermal spokes) |
| CAN | Transceiver close to J2; CANH/CANL as a short pair through the termination and D16 to the connector; C33/C35 at the pins |
| Antenna | NodeMCU antenna end hangs over the board edge or over a copper-free zone; keep it away from the encoder's metal body and the LCD |
| Encoder lugs | ALPS marks four "wiring prohibited" squares on the diagonals (r 14.3–18.2, 4.4 mm wide), where the metal lugs sit on the front. They are keep-out rule areas on F.Cu: no tracks or vias, GND fill allowed |
| Noisy vs quiet | Bus VM and CAN traces away from knob and ADC traces |
| Hand soldering | `_HandSolder` footprints, thermal reliefs on GND pads, no parts closer than ~1 mm |
| Mechanics | Encoder bore features from the PDF (centre switch, guide-pin holes, wire slot); 10 LEDs every 36° |

## Bring-up order

0. Before soldering: check the NodeMCU's module is a **WROOM**-32 (on a
   WROVER, GPIO16/17 belong to the PSRAM) and check Q1's collector lead.
1. Without NodeMCU or LCD: apply 12 V from a current-limited supply
   (≈ 100 mA limit). Check +12V ≈ 11.5 V and +5V = 5.0 V.
2. Plug in the NodeMCU; check 3V3. Flash over USB with it socketed.
3. Run the test firmwares in order: `knob`, `display`, then the LED ring.
4. Run `can`: the loopback test passes through the transceiver without a
   jumper. Measure 60 Ω between TP6 and TP7 with a terminated node
   attached (about 124 Ω alone), and 12 V on J2 pin 1; key `p` must drop
   it for 500 ms. Then attach the motor node and run `can` bus mode.

## Sources

- Diodes Inc. AP63200/1/3/5 datasheet (DS41326): pinout, Table 3, EN, layout.
- BigTreeTech TMC2209 wiki (global.bttwiki.com/TMC2209.html): header pinout,
  sense resistor, VREF.
- Watterott SilentStepStick TMC2209 pin configuration: EN, MS1/MS2, SPREAD.
- ALPS EC35A datasheet: `doc/datasheets/EC35A1520402_ALPS_ELECTRIC.pdf`.
- BIGTREETECH TMC2209 V1.3 user manual: pin description, factory UART pin.
- LCSC datasheets: DC005-T20 (C111567), DSK34 (C727076), TEPT4400 (C132178),
  Kinghelm KH-RJ45-56 (C2683359, the jack that did not fit).
- Earlier design conversation: `Curtain control panel hardware design.pdf`.
