# Pin map — control panel board

ESP32 NodeMCU 38-pin (ESP32-WROOM-32). This is the map the rev B schematic is
drawn to. Rev B replaces the stepper driver with a CAN bus to the motor node;
the rev A motor pins are listed at the bottom.

> **The firmware still uses the breadboard pins.** `firmware/panel/include/config.h`
> has not been changed, so the current prototype keeps working. Apply the
> edits at the bottom when the PCB is assembled.

## Signals

| Signal | GPIO | Breadboard pin | Direction | External parts |
|---|---|---|---|---|
| I2C SDA | 21 | 21 | bidir | 10k pull-up to 3V3; spare I2C header |
| I2C SCL | 22 | 22 | out | 10k pull-up to 3V3; spare I2C header |
| Knob A | 32 | 32 | in | 10k pull-up, 10k series, 10 nF to GND |
| Knob B | 33 | 33 | in | 10k pull-up, 10k series, 10 nF to GND |
| Knob switch (centre press) | **34** | 13 | in | 10k pull-up, 100 nF to GND |
| CAN TX | 17 | 17 | out | TJA1051T/3 TXD |
| CAN RX | 35 | 35 | in | TJA1051T/3 RXD (3.3 V logic from VIO) |
| CAN S (silent) | 14 | — | out | 10k pull-up to 3V3: transceiver silent until the firmware drives it low |
| Node power | 26 | — | out | 10k pull-up to 3V3: bus VM on by default, low = node off |
| Spare | 27 | — | — | not connected |
| TFT SCLK | 18 | 18 | out | — |
| TFT MOSI | 23 | 23 | out | — |
| TFT CS | **13** | 5 | out | — |
| TFT DC | 19 | 19 | out | — |
| TFT RST | 4 | 4 | out | — |
| TFT backlight (PWM) | 25 | 25 | out | — |
| WS2812 data | **16** | — | out | 10k pull-down, 74AHCT1G125, 100 Ω |
| 12 V sense | **36** (VP) | — | analog in | 100k / 22k divider, 100 nF |
| Ambient light | **39** (VN) | — | analog in | TEPT4400 phototransistor, 4.7k to GND |

## Pins deliberately left unconnected

| GPIO | Why |
|---|---|
| 0 | Strapping: selects flash-download mode. Only the BOOT button touches it. |
| 2 | Strapping: must be low/floating to enter download mode. Also the on-board LED. |
| 5 | Strapping: SDIO timing; has PWM activity at boot. |
| 12 | Strapping: selects flash voltage. Pulled high = ESP32 does not boot. |
| 15 | Strapping: boot-log enable; has PWM activity at boot. |
| 1, 3 | USB serial (flashing and console). |
| 6–11 | Connected to the module's internal flash. |

With these free, the NodeMCU can be flashed over USB while plugged into the
board. The RESET (EN) and BOOT (GPIO0) buttons are a fallback if automatic
download mode fails.

## Why some signals moved

- **CAN on 17 / 35:** the same pins as the rev A TMC2209 UART, so the
  breadboard CAN wiring and the PCB agree. 35 is input-only, which suits RX.
- **S on 14, node power on 26:** both have external pull-ups, so at reset
  the transceiver stays silent and the node stays powered. Neither is a
  strapping pin (rev A used 26 for EN because GPIO12 high at reset makes
  the ESP32 select 1.8 V flash and fail to boot).
- **TFT CS 5 → 13:** GPIO5 is a strapping pin. It worked, but moving it keeps
  every strapping pin unloaded.
- **Knob switch 13 → 34:** inputs can live on the
  input-only pins (34–39), which frees output-capable pins for CS and the LEDs.
- **36 / 39 for analog only:** these two can show short glitches when WiFi
  and the ADC are active, so nothing interrupt-driven uses them.

## Connector pinouts

**LCD (J4, JST-PH 8-pin SMD), same order as the module's silkscreen:**

| Pin | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| Signal | BLK | CS | DC | RES | SDA (MOSI) | SCL (SCLK) | VIN | GND |
| GPIO | 25 | 13 | 19 | 4 | 23 | 18 | 3V3 | — |

**Motor node bus (J2, Molex Micro-Fit 3.0 2×2 right-angle, 43045-0421):**
same pinout as the motor node's connectors, cable wired straight through.

| Pin | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| Signal | VM (switched 12 V) | GND | CANH | CANL |

Use a twisted pair for CANH/CANL. The panel end is always terminated
(2 × 62 Ω + 4.7 nF); terminate only the last node at the far end.

**Spare I2C (JST-XH 4-pin):** 3V3, GND, SDA, SCL.

## Firmware edits for the PCB

In `firmware/panel/include/config.h` (the CAN pins `PIN_CAN_TX` 17,
`PIN_CAN_RX` 35, `PIN_CAN_S` 14 and `PIN_NODE_PWR` 26 are already set):

```c
#define PIN_KNOB_SW    34       // was 13 (input-only pin, external pull-up)
#define PIN_TFT_CS     13       // was 5
#define PIN_LED_DATA   16       // new: WS2812 ring
#define PIN_VIN_SENSE  36       // new: 12 V sense (ADC1_CH0)
#define PIN_AMBIENT    39       // new: ambient light (ADC1_CH3)
```

Also check that the knob code does not depend on `INPUT_PULLUP` for the
switch: GPIO34 has no internal pull-up (the board provides one).

## Rev A motor pins (stepper driver on the panel)

The rev A board (still the current PCB layout) has the TMC2209 module and the
RJ45 motor link instead of CAN: STEP 27, DIR 14, EN 26 (10k pull-up, driver
off at reset), TMC2209 UART TX 17 (1k series) and RX 35, both to PDN_UART.
With a rev A board, keep `I2C_FREQ_HZ` at 100000 (the encoder sits on a 1 m
cable next to the motor phases) and set `PIN_MOTOR_EN 26`, `PIN_TMC_RX 35`.
RJ45 pinout (T568B, straight through): 1 coil A1, 2 coil A2, 3 coil B1,
4 SDA, 5 GND, 6 coil B2, 7 SCL, 8 3V3. It is not Ethernet.
