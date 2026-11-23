# Bill of materials — control panel board

Everything is chosen to be **hand-solderable**: 0805 passives, SOT-23-class
ICs, mostly through-hole connectors. Parts are listed per block; the reference
designators (R1, C1, …) are in the table at the end and in the schematic.

**LCSC column:** "✔" = number and package checked in the jlcsearch index of the
JLCPCB/LCSC catalogue (2026-11-12, the rest on 2026-11-15; J1, J2, D5 changed in
the pre-order review of 2026-11-15). Stock changes:
look at lcsc.com when ordering. The order list is `fab/lcsc-order.csv`.
Equivalent parts from any shop are fine as long as value, voltage rating and
package match.

## Power input and 5 V buck

| Part | Value / type | Package | Qty | LCSC | Notes |
|---|---|---|---|---|---|
| DC barrel jack | DC005-T20, 5.5 mm, 2.0 mm pin, 3 A, centre positive | THT | 1 | C111567 ✔ | Takes common 5.5 × 2.1 plugs. Replaces C16214 (rated only 1 A). J1's slots were widened to 3.6 mm, so both jacks fit (DC005-T20 blades are about 2.9 mm wide). For 5.5 × 2.5 plugs the same series has DC005-T25 (C111573): check its drawing |
| Resettable fuse (PTC) | 2 A hold, 33 V — 1812L200/33GR | 1812 | 1 | C18198343 ✔ | Must be rated above 12 V; the common 16 V ones are too close |
| Series Schottky | SS54, 40 V 5 A | SMA | 1 | C7420369 ✔ | Reverse-polarity protection |
| TVS diode | SMBJ15A, 15 V stand-off | SMB | 1 | C726824 ✔ | Clamps plug-in spikes |
| Buck regulator | AP63205WU-7, fixed 5 V 2 A | TSOT-26 | 1 | C2071056 | Number confirmed by the owner |
| Inductor | 4.7 µH shielded, Isat ≥ 3 A — FNR6045S4R7MT | 6 × 6 mm | 1 | C168067 ✔ | Low stock (862); any 6×6 shielded 4.7 µH ≥ 3 A works. LCSC listing: 3.6 A / 5.5 A (saturation / rated) |
| Input capacitor | 10 µF 50 V X5R — CL31A106KBHNNNE | 1206 | 2 | C13585 ✔ | Two, because ceramics lose capacitance under DC bias |
| Output capacitor | 22 µF 16 V — CL21A226MOQNNNE | 0805 | 2 | C98190 ✔ | |
| Bootstrap + bypass | 100 nF 50 V X7R — 0805B104K500NT | 0805 | 2 | C38141 ✔ | One BST–SW, one on VIN |

## NodeMCU

| Part | Value / type | Package | Qty | LCSC | Notes |
|---|---|---|---|---|---|
| Female header | 1 × 19, 2.54 mm | THT | 2 | C2932678 ✔ | Socket for the 38-pin NodeMCU; check row spacing of your board first |
| Feed Schottky | DSK34, 40 V 3 A | SOD-123FL | 1 | C727076 ✔ | Between +5V and the NodeMCU 5V pin. About 0.37 V at 0.5 A (B5819W, C8598: about 0.45 V). Its leads fit the SOD-123 pads; a B5819W still works there |
| Decoupling | 10 µF (as above) + 100 nF | 1206 / 0805 | 1 + 2 | — | 5V pin and 3V3 pin |
| RESET, BOOT buttons | Right-angle 6 mm tact switch (C&K PTS645V type) | THT | 2 | C285519 ✔ | PTS645VK392LFS, in stock 2026-11-15. Actuator 3.85 mm (footprint is named for the 3.15 mm version, same pins) |

## CAN bus and node power (rev B)

Rev B removes the TMC2209 module, its sockets and parts (A1, C11–C13, R5, R6)
and the RJ45 (old J2). LCSC numbers for these parts are not checked yet.

| Part | Value / type | Package | Qty | LCSC | Notes |
|---|---|---|---|---|---|
| CAN transceiver | NXP TJA1051T/3 | SOIC-8 | 1 | — | Same part as the motor node. VCC 5 V, VIO 3.3 V |
| Transceiver bypass | 100 nF + 10 µF on VCC, 100 nF on VIO | 0805 / 1206 | 2 + 1 | C38141 ✔ / C13585 ✔ | |
| S pull-up | 10 kΩ | 0805 | 1 | C17414 ✔ | Silent until the firmware drives GPIO14 low |
| Split termination | 62 Ω 1 % | 1206 | 2 | — | Always fitted: the panel is one end of the bus |
| Termination cap | 4.7 nF 50 V C0G/X7R | 0805 | 1 | — | Midpoint to GND |
| ESD clamp | Nexperia PESD2CAN | SOT-23 | 1 | — | Any CAN TVS with the SOT-23 1 = CANH, 2 = CANL, 3 = GND pinout fits |
| Bus fuse | 1.5 A hold PTC, ≥ 30 V | 1812 | 1 | — | Feeds the node's VM |
| Node power switch | Vishay Si2319CDS P-MOSFET, −40 V | SOT-23 | 1 | — | High-side switch on the VM going out |
| Switch driver | 2N7002 | SOT-23 | 1 | — | Gate on GPIO26 |
| Switch resistors | 10 kΩ | 0805 | 3 | C17414 ✔ | P-FET gate–source, gate drive, GPIO26 pull-up |
| Soft-start cap | 47 nF 50 V X7R | 0805 | 1 | — | Gate–drain, about 1 ms ramp |
| Bus connector | Molex Micro-Fit 3.0 2×2 right-angle, 43045-0421 | THT | 1 | — | Mates with 43025-0400 housings, same as the motor node |
| Test pads | CANH, CANL | SMD pad | 2 | — | |

## LED ring

| Part | Value / type | Package | Qty | LCSC | Notes |
|---|---|---|---|---|---|
| Addressable LED | WS2812B | 5050 | 10 | C114588 | Already in hand |
| LED bypass | 100 nF | 0805 | 10 | C38141 ✔ | One per LED |
| Level shifter | SN74AHCT1G125DBVR | SOT-23-5 | 1 | C7484 ✔ | Must be AHC**T** (TTL thresholds) |
| Shifter bypass | 100 nF | 0805 | 1 | C38141 ✔ | |
| Series resistor | 100 Ω | 0805 | 1 | C17408 ✔ | After the buffer |
| Pull-down | 10 kΩ | 0805 | 1 | C17414 ✔ | On the ESP32 side |
| Ring bulk cap | 470 µF 16 V electrolytic | THT 8 × 12 mm | 1 | C2943989 ✔ | |

## Knob, button, sensors

| Part | Value / type | Package | Qty | LCSC | Notes |
|---|---|---|---|---|---|
| Ring encoder | ALPS EC35A1520402 | THT | 1 | — | You already have it |
| Centre tact switch | TS-1187A (5.1 × 5.1 mm) | SMD 4-pad | 1 | C318889 ✔ | Pick the actuation force you like (160–260 gf) |
| Pull-ups | 10 kΩ | 0805 | 3 | C17414 ✔ | Knob A, B, switch |
| Filter resistors | 10 kΩ | 0805 | 2 | C17414 ✔ | Knob A, B series |
| Filter caps | 10 nF 50 V X7R — CL21B103KBANNNC | 0805 | 2 | C1710 ✔ | Knob A, B |
| Switch debounce cap | 100 nF | 0805 | 1 | C38141 ✔ | |
| Ambient light sensor | Vishay TEPT4400, 3 mm ambient-light phototransistor | THT, lying flat | 1 | C132178 ✔ | Side-looking: placed at the board edge, facing the side opening of the enclosure |
| Light sensor load | 4.7 kΩ | 0805 | 1 | C17673 ✔ | Starting value. TEPT4400: about 200 µA at 100 lx, so with 4.7k the ADC reaches its usable top (about 2.45 V) at roughly 250 lx. Use 2.2k if the sensor sees bright daylight; raise it if readings stay low |
| 12 V sense divider | 100 kΩ + 22 kΩ | 0805 | 1 + 1 | C149504 ✔ / C17560 ✔ | |
| 12 V sense filter | 100 nF | 0805 | 1 | C38141 ✔ | |

## Connectors and indicators

| Part | Value / type | Package | Qty | LCSC | Notes |
|---|---|---|---|---|---|
| LCD connector | JST-PH 8-pin, side entry, SMD (S8B-PH-SM4-TB) | SMD, 2.0 mm pitch | 1 | C265121 ✔ | Same PH family as the plug on the display. Was a THT JST-XH (C10385) until 2026-11-14 |
| I2C header | JST-XH 4-pin (B4B-XH-A) | THT | 1 | C594232 ✔ | |
| I2C pull-ups | 10 kΩ | 0805 | 2 | C17414 ✔ | For whatever is plugged into the spare header |
| Outgoing 3V3 bypass | 100 nF | 0805 | 1 | C38141 ✔ | At the I2C header |
| LCD bypass | 10 µF + 100 nF | 1206 / 0805 | 1 + 1 | — | |
| Power LEDs | Red KT-0805R (12 V), green KT-0805G (5 V) | 0805 | 2 | C2295 ✔ / C2297 ✔ | |
| LED resistors | 4.7 kΩ (12 V), 1 kΩ (5 V) | 0805 | 1 + 1 | C17673 ✔ / C17513 ✔ | About 2 mA each |

## Totals of the common passives

| Value | Package | Qty |
|---|---|---|
| 100 nF 50 V X7R | 0805 | 21 |
| 10 kΩ | 0805 | 12 |
| 10 µF 50 V | 1206 | 5 |
| 4.7 kΩ | 0805 | 2 |
| 22 µF 16 V | 0805 | 2 |
| 10 nF | 0805 | 2 |
| 62 Ω 1 % | 1206 | 2 |
| 1 kΩ, 100 Ω, 22 kΩ, 100 kΩ, 4.7 nF, 47 nF | 0805 | 1 each |

Buy spares of everything small: 0805 parts are cheap and easy to lose.

## Reference designators

| Refs | Part | Block |
|---|---|---|
| J1, F1, D1, D2 | DC jack, PTC fuse, SS54, SMBJ15A | 1 Power input |
| U1, C1–C2 (10 µF), C3 (100 nF), C4 (100 nF bootstrap), L1, C5–C6 (22 µF) | Buck | 2 5 V buck |
| R1 + D3 (12 V LED), R2 + D4 (5 V LED), R3 (100k), R4 (22k), C7 | Indicators, 12 V sense | 3 |
| TP1 +12V, TP2 +5V, TP3 +3V3, TP4 GND, TP5 LED_DOUT, TP6 CANH, TP7 CANL | Test pads | 4 |
| U2, SW2 (RESET), SW3 (BOOT), D5 (DSK34), C8 (10 µF), C9, C10 | NodeMCU | 5 |
| U4 (TJA1051T/3), C33 (100 nF), C34 (10 µF), C35 (100 nF VIO), R19 (10k S pull-up), R17–R18 (62 Ω), C32 (4.7 nF), D16 (PESD2CAN) | CAN transceiver | 6 |
| J2 (Micro-Fit 2×2), F2 (1.5 A PTC), Q2 (Si2319CDS), Q3 (2N7002), R20–R22 (10k), C36 (47 nF), R7–R8 (10k I2C pull-ups), C14, J3 (spare I2C) | Motor node bus + spare I2C | 7 |
| SW1 (EC35), R9 + R11 (10k series), R10 + R12 (10k pull-ups), C15–C16 (10 nF), SW4, R13, C17 | Knob + centre button | 8 |
| J4, C18 (10 µF), C19 | LCD | 9 |
| Q1, R14 | Ambient light | 10 |
| U3, R15 (10k pull-down), R16 (100 Ω), C20, C21 (470 µF), D6–D15, C22–C31 | LED ring | 11 |
