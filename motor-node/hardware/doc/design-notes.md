# Motor node — hardware design notes

What each block does and why its values were chosen. Pins:
[`pinmap.md`](pinmap.md). Parts: [`bom.md`](bom.md). Plan and phases:
[`../../doc/PLAN.md`](../../doc/PLAN.md).

Status: **schematic draft (phase 1)**. Placement and routing are phase 6. The
Nucleo spike (phase 5) may still change values. Items marked *to verify* need
hardware or a datasheet check before ordering.

Datasheets checked (copies in hand): TMC2209 rev 1.03 (2019-06-26), AS5600
ams v1-00 (2014-08-11), TJA1051 (NXP), STM32G071x8/xB DS12232 rev 4. The
G071 datasheet shares the G0 family's power and boot sections; G0B1-specific
pin functions come from ST's open pin data (see pinmap.md).

Passives are 0603 unless noted (JLC PCBA, dense 42 mm board).

## Overview

```
J1/J2 VM ─ F1 PTC ─ Q1 P-FET (reverse) ─┬─ D1 TVS ─┬─► VM: TMC2209 VS, C bulk 100 µF + ceramics
(bus, passes                              │          ├─► R divider 100k/10k → PA0 (VM_SENSE)
 straight through)                        │          └─► U2 AP63205 buck → +5V ─┬─► U5 TJA1051 VCC
                                          │                                     └─ D2 Schottky ─┐
USB VBUS ─────────────────────────────────────────────────────────────── D3 Schottky ─┴─► +5V_SYS ─ U3 AP2112K-3.3 → +3V3
```

| Rail | Source | Loads | Budget |
|---|---|---|---|
| VM (12 V nominal, 24 V max, see driver) | bus | TMC2209 motor supply, buck | motor ≤ 1.5 A |
| +5V | AP63205 (2 A part, ≈ 0.1 A used) | CAN transceiver VCC (≤ 70 mA dominant), LDO | ≈ 120 mA |
| +5V_SYS | +5V or USB VBUS through Schottkys | LDO input | |
| +3V3 | AP2112K-3.3 (600 mA) | MCU (≈ 25 mA), AS5600 (≈ 7 mA), TMC VIO, transceiver VIO, LEDs, aux (≤ 100 mA) | ≈ 150 mA worst case |

With USB only: +5V_SYS and +3V3 are up, so the MCU, encoder and console run.
VM and +5V are off, so the driver and CAN transceiver are unpowered. D2 stops
USB from back-feeding the buck output, and nothing feeds VM from USB.

## Power

- **F1 PTC, 1.5 A hold, ≥ 30 V** (1812). Protects this node's branch only.
  The bus VM goes through J1↔J2 directly, so one node's fault does not cut
  the nodes behind it.
- **Q1 P-MOSFET reverse protection (−40 V, VGS ±20 V, SOT-23, e.g.
  Si2319CDS).** Drain to the input, source to VM, gate to GND through
  10 k, and a 12 V zener (D4) from gate to source keeps VGS under 20 V at
  24 V. Loss at 1.5 A and about 65 mΩ is ≈ 0.15 W. A Schottky would lose
  0.7 W, too much next to the driver.
- **D1 TVS SMBJ15A** for 12 V builds. It clamps at about 24 V, under the
  TMC2209's 29 V operating maximum (absolute maximum 32 V with an inductive
  load, 33 V peak: datasheet sections 19 and 20.1). A 24 V build needs a different clamp, and the
  TMC2209 margin there is thin (see Driver). This board is specified for 12 V
  first.
- **Bulk 100 µF 35 V SMD electrolytic** (6.3 × 7.7 mm) plus 2 × 100 nF at the
  VS pins. It absorbs the motor's regenerated energy and the plug-in surge, and
  it is the hold-up for the brown-out save.
- **VM sense: 100 k / 10 k** (ratio 11, 30 V → 2.73 V), 100 nF filter →
  PA0. The ADC analog watchdog fires when VM drops under a threshold. Firmware
  then disables the driver and writes the position. Hold-up estimate: 100 µF
  from 12 V down to the buck's ≈ 5.5 V gives ½·C·(12² − 5.5²) ≈ 5.7 mJ. At
  ≈ 0.5 W with the motor off that is ≈ 11 ms, enough for one flash
  double-word write (≈ 100 µs). *To verify* on hardware.
- **U2 AP63205WU buck**: same part and values as the panel (DS41326 Table 3,
  fixed 5 V). 2 × 10 µF 50 V 1206 + 100 nF in, 2 × 22 µF out, 100 nF BST,
  EN tied to VIN. The inductor is 4.7 µH shielded, and a ≈ 4 × 4 mm part is
  enough at this load (Isat ≥ 1.5 A).
- **D2, D3 Schottky** (SOD-123, 1 A, e.g. B5819W). Each drops ≈ 0.3 V at
  0.1 A, leaving ≈ 4.7 V for the LDO.
- **U3 AP2112K-3.3** (dropout ≈ 0.25 V at 600 mA, far less at 0.15 A),
  1 µF in, 4.7 µF out (ceramic-stable).
  The TMC2209's own 5VOUT regulator is not used for anything else: the
  datasheet limits it to 25 mA including the internal load.
- **BOR**: option byte BOR level ≈ 2.8 V (firmware sets it once).

## MCU

- Decoupling: 100 nF + 4.7 µF on VDD/VDDA, 100 nF + 1 µF on VREF+
  (DS12232 Figure 13, power supply scheme). VBAT (1.55–3.6 V range) is tied to
  +3V3 with 100 nF. There is no backup battery.
- **HSE 8 MHz crystal** (3225), needed for an accurate CAN bit time. Load
  caps C = 2·(CL − C_stray), so a 12 pF crystal with about 3 pF stray takes
  18 pF. The caps follow the chosen crystal's CL (BOM).
- USB clock from HSI48 + CRS, synchronised to USB SOF. No 48 MHz crystal.
- NRST: 100 nF to GND + RESET button. BOOT button: PA14 to 3V3 through 1 k
  (see the BOOT0 note in pinmap.md).
- LEDs: green status (PC6), red fault (PC7), 1 k each (≈ 1.3 mA).
- Node-id jumpers JP2/JP3 (PC13/PC14 to GND, open by default). They are an
  optional override of the id stored in flash.
- Debug UART pads on PA9/PA10 for bring-up before USB works.

## USB

- USB-C 16-pin receptacle, device only: **separate** 5.1 k on CC1 and CC2
  (one shared resistor breaks C-to-C cables).
- Both D+ pins and both D− pins joined at the connector.
- USBLC6-2SC6 ESD array, VBUS pin to VBUS.
- No series resistors: the G0B1 USB PHY has them built in, plus the D+
  pull-up.
- VBUS 1 µF (spec allows ≤ 10 µF), shield to GND through 1 M ∥ 4.7 nF.
- A USB device must never drive VBUS: D3 only lets current flow from VBUS
  into the board.

## CAN

- **TJA1051T/3** (SOIC-8): 1 TXD, 2 GND, 3 VCC 5 V, 4 RXD, 5 VIO 3.3 V,
  6 CANL, 7 CANH, 8 S. Verified against the NXP TJA1051 datasheet (Table 3, pin
  description; section 7.1.2: a HIGH level on S selects Silent mode, with the
  transmitter off and the receiver on; section 7.2: TXD has an internal pull-up
  to VIO and S an internal pull-down; limiting values: CANH/CANL −58 V to
  +58 V; TXD dominant time-out). TCAN1044AV is a drop-in alternative (pin 8 = STB,
  same polarity: high = not transmitting). Bus pins ±58 V on the TCAN1044AV and
  −58/+58 V on the TJA1051T/3, which matters because CAN shares the cable with VM.
- Pin 8 (`CAN_S`) is pulled up by 10 k. The transceiver stays passive through
  reset and the bootloader until firmware drives PB3 low. Katapult can do that
  with its "GPIO pins to set at startup" option (`!PB3`).
- VCC 100 nF + 4.7 µF, VIO 100 nF.
- **Split termination** 2 × 62 Ω 1 % (1206) + 4.7 nF to GND, enabled by
  solder jumper JP1 (**default closed**). Open it on nodes in the middle of
  the chain.
- **ESD**: PESD2CAN-class dual TVS (SOT-23) on CANH/CANL. Its 24 V working
  voltage covers a 12 V VM short to a CAN wire. A 24 V system needs a
  higher-voltage part.
- Common-mode choke: left out (500 kbit/s, short cables, and no room). It can
  be added in a later revision if the soak test shows errors.

## Driver (TMC2209-LA, QFN-28)

- VS (pins 22, 28) ← VM, 100 nF at each pin, the bulk capacitor next to them.
- Verified against TMC2209 datasheet rev 1.03 (section 2.2 pin table, section 3
  sample circuits, section 22.1 package drawing).
- Charge pump: 22 nF 50 V CPO–CPI ("Tie to CPO using 22nF 50V capacitor"), 100 nF
  VCP–VS. VCP sits at about VS + 5 V, so the cap sees about 5 V. A 16 V part
  is enough, and 50 V is used anyway so both caps are the same part.
- 5VOUT: 2.2 µF (the datasheet asks for 2.2–4.7 µF ceramic) + 100 nF. VCC_IO ← +3V3, 100 nF.
- Sense: BRA/BRB → 2 × 0.11 Ω 1206 (`TMC_R_SENSE` = 0.11, unchanged).
- **VREF → GND through 0 Ω (R fitted), with the divider's top resistor from
  +3V3 left unfitted.** GCONF.I_scale_analog resets to 1 (section 5.1), and the
  full-scale current then scales as VREF / 2.5 V (section 9). An open VREF
  would give 100 %, so the pin is held low: zero current until the firmware
  configures the driver over UART (I_scale_analog = 0: internal reference from
  5VOUT, and VREF is then ignored). The datasheet calls VREF < 0.5 V "not
  recommended" for running. Here it is only the parked state, and ENN (below)
  is the primary off switch. Fitting the divider makes the board usable
  standalone.
- **PDN_UART** ← USART2_TX in half-duplex, through 1 k (the datasheet's
  Figure 4.1 puts 1 k between the MCU TXD and PDN_UART). A 10 k pull-up to 3V3
  sits on the MCU side, for idle high as the USART needs in single-wire mode.
  PDN_UART has no internal pull resistor. The pull-up holds PDN high at power-up,
  which disables standstill current reduction until the UART sets
  `pdn_disable`. That does not matter, because ENN keeps the bridge off.
- MS1 = MS2 = GND (UART address 0; both have internal pull-downs), SPREAD =
  GND (StealthChop by default, UART overrides it), CLK = GND ("Tie to GND using
  short wire for internal clock"), STDBY (pin 20, 100 k internal pull-down;
  high = driver regulator off) = GND. Pin 25 is unused and left open. The
  datasheet allows tying it to GND, so layout may do that if it helps routing.
- ENN 10 k pull-up: high = all outputs floating, so the driver is off in reset
  and until the firmware enables it. ENN and STEP have no internal pull
  resistor, so the external pull-up is needed.
- DIAG → PB0 (EXTI), INDEX → PA5 (TIM2_ETR: hardware step counter).
- Exposed pad and GND pins: via array into the inner GND planes. The exposed
  pad is 3.7 × 3.7 mm nominal (3.6–3.8, section 22.1), which matches the KiCad
  footprint `VQFN-28-1EP_5x5mm_P0.5mm_EP3.7x3.7mm_ThermalVias`.
- **NTC** 10 k B3380 (Murata NCP18XH103F03RB, B25/50 = 3380 K; the firmware uses the same B) next to the exposed pad, 10 k pull-up → PA1.
- Motor connector JST-XH SMD, same pinout as rev A (1 A1, 2 A2, 3 B1, 4 B2).
- **24 V note**: the TMC2209 runs up to 29 V, with an absolute maximum of
  32 V (33 V peak, ringing included). With a 24 V supply, only an
  SMBJ26A-class TVS keeps its stand-off clear of 24 V, and it clamps around
  40 V. That is no protection for the driver. Use 12 V, or plan a better
  clamp.

## Encoder (AS5600, motor side)

- Verified against the AS5600 datasheet (ams v1-00: pin table, Figure 13,
  I²C electrical and timing tables).
- Same circuit as rev A: VDD5V and VDD3V3 tied to +3V3 ("In 3.3V operation,
  the VDD5V and VDD3V3 pins must be tied together") with 100 nF + 1 µF. The
  datasheet asks for 10 µF on VDD3V3 only while burning OTP. This board never
  burns OTP: the firmware writes the configuration to RAM registers at boot.
- **I2C pull-ups 2.2 k** (rev A: 4.7 k), because the bus now runs at 1 MHz
  Fast-mode Plus ("supports the 2-wire Fast-mode Plus I²C-slave", fSCLK max
  1.0 MHz). Rise time ≈ 0.85 · 2.2 k · 20 pF ≈ 37 ns, well inside the 120 ns
  limit. Sink current 1.5 mA, well inside VOL 0.4 V at 3 mA (IOL 20 mA). Bus
  capacitance limit 550 pF. SCL is input only (no clock stretching).
- DIR → PB5 with a 10 k pull-down (defined level while the MCU is in reset).
  It replaces rev A's JP1.
- OUT → PA3 (ADC or TIM15_CH2 for PWM output mode). PGO left open (internal
  pull-up; GND would select programming option B).

## Aux (Qwiic pinout)

- JST-SH 4-pin SMD: 1 GND, 2 +3V3, 3 SDA (PB14), 4 SCL (PB13). These are I2C2 pins.
- 4.7 k pull-ups, 100 Ω series resistors, a dual ESD diode at the connector,
  and unfitted 1 nF footprints for RC filtering when the pins are used as
  switch inputs.
- 3V3 out: keep the load ≤ 100 mA (LDO budget).

## Test pads

VM, +5V, +3V3, GND, DBG_TX, DBG_RX.
