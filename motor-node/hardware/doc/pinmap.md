# Motor node — pin map

MCU: **STM32G0B1CBT6** (LQFP48, 128 KB flash, 144 KB RAM). Every function
below was checked against ST's open pin data for `STM32G0B1C(B-C-E)Tx`
(`STM32_open_pin_data/mcu/STM32G0B1C(B-C-E)Tx.xml`, DB V3.0). KiCad's
`MCU_ST_STM32G0:STM32G0B1CBTx` symbol has the same alternate functions.
`tools/check_pins.py` repeats the check against the installed KiCad symbol
whenever the schematic is generated.

## MCU pins

| Pin | Port | Net | Function | Why this pin |
|---|---|---|---|---|
| 1 | PC13 | `ID0` | GPIO in, pull-up, solder jumper JP2 to GND | Low-drive pin, input only |
| 2 | PC14 | `ID1` | GPIO in, pull-up, solder jumper JP3 to GND | Low-drive pin, input only |
| 3 | PC15 | — | unused | |
| 4 | VBAT | `+3V3` | no battery, tied to VDD (datasheet) | |
| 5 | VREF+ | `+3V3` | ADC reference = VDDA (VREFBUF off) | |
| 6 | VDD | `+3V3` | VDD/VDDA (bonded together in LQFP48) | |
| 7 | VSS | `GND` | VSS/VSSA | |
| 8 | PF0 | `HSE_IN` | RCC_OSC_IN, 8 MHz crystal | Only HSE pins |
| 9 | PF1 | `HSE_OUT` | RCC_OSC_OUT | |
| 10 | PF2-NRST | `NRST` | reset (option NRST_MODE = reset input, default) | |
| 11 | PA0 | `VM_SENSE` | ADC1_IN0, VM / 11 | ADC; analog watchdog for brown-out |
| 12 | PA1 | `NTC` | ADC1_IN1, driver temperature | ADC |
| 13 | PA2 | `TMC_UART` | **USART2_TX, single-wire half-duplex** (HDSEL) | |
| 14 | PA3 | `ENC_OUT` | ADC1_IN3 (analog angle) or TIM15_CH2 (PWM mode) | Both options on one pin |
| 15 | PA4 | — | unused | |
| 16 | PA5 | `TMC_INDEX` | **TIM2_ETR** (counts INDEX pulses in hardware) or TIM2_CH1 | 32-bit timer |
| 17 | PA6 | `TMC_STEP` | **TIM3_CH1** (step pulse generator) | |
| 18 | PA7 | `TMC_DIR` | GPIO out | |
| 19 | PB0 | `TMC_DIAG` | GPIO in, EXTI0 (stall / driver error) | Own EXTI line |
| 20 | PB1 | `TMC_EN_N` | GPIO out, 10 k pull-up on board (driver off in reset) | |
| 21 | PB2 | — | unused | |
| 22 | PB10 | — | unused | |
| 23 | PB11 | — | unused | |
| 24 | PB12 | — | unused | |
| 25 | PB13 | `AUX_SCL` | I2C2_SCL or GPIO (aux connector pin 4) | I2C2 = separate bus from the encoder |
| 26 | PB14 | `AUX_SDA` | I2C2_SDA or GPIO (aux connector pin 3) | |
| 27 | PB15 | — | unused (UCPD1_CC2: dead-battery pull-down, avoided) | |
| 28 | PA8 | — | unused (UCPD1_CC1: dead-battery pull-down, avoided) | |
| 29 | PA9 | `DBG_TX` | USART1_TX, test pad (bring-up console) | |
| 30 | PC6 | `LED_STATUS` | GPIO out, green LED, active high | |
| 31 | PC7 | `LED_FAULT` | GPIO out, red LED, active high | |
| 32 | PA10 | `DBG_RX` | USART1_RX, test pad | |
| 33 | PA11 | `USB_DM` | USB_DM (PA11, not remapped to PA9) | Fixed |
| 34 | PA12 | `USB_DP` | USB_DP | Fixed |
| 35 | PA13 | `SWDIO` | SYS_SWDIO | Fixed |
| 36 | PA14-BOOT0 | `SWCLK` | SYS_SWCLK + BOOT0 button | Fixed |
| 37 | PA15 | — | unused | |
| 38 | PD0 | — | unused (UCPD2_CC1) | |
| 39 | PD1 | — | unused | |
| 40 | PD2 | — | unused (UCPD2_CC2) | |
| 41 | PD3 | — | unused | |
| 42 | PB3 | `CAN_S` | GPIO out to transceiver pin 8 (S/STB), 10 k pull-up: transceiver passive until firmware enables it | |
| 43 | PB4 | — | unused | |
| 44 | PB5 | `ENC_DIR` | GPIO out to AS5600 DIR, 10 k pull-down | |
| 45 | PB6 | `ENC_SCL` | **I2C1_SCL**, Fast-mode Plus capable (1 MHz) | |
| 46 | PB7 | `ENC_SDA` | **I2C1_SDA** | |
| 47 | PB8 | `CAN_RX` | **FDCAN1_RX** | Katapult/Klipper option `CAN bus (on PB8/PB9)` → FDCAN1 |
| 48 | PB9 | `CAN_TX` | **FDCAN1_TX** | |

Unused pins are left unconnected; firmware sets them to analog mode (lowest
power, no floating inputs).

### Pins deliberately avoided

- **PA8, PB15, PD0, PD2** are UCPD CC pins. Their dead-battery pull-downs
  are active after reset until firmware sets `UCPDx_STROBE` in
  `SYSCFG_CFGR1`. Nothing that depends on a defined level during reset sits on them.
- **PB0/PB1** (FDCAN2 on the BTT EBB boards) stay free for ADC/GPIO use. FDCAN1
  on PB8/PB9 is the other pair Katapult supports, and it does not share an
  interrupt line with FDCAN2.
- **PA9/PA10 on pins 33/34** (the PA11/PA12 remap): not used. USB stays on
  PA11/PA12, and the debug UART uses the real PA9/PA10 on pins 29/32.

### Boot and debug

- **SWD**: Tag-Connect TC2030 pads (1 3V3, 2 SWDIO, 3 NRST, 4 SWCLK, 5 GND,
  6 SWO unconnected: Cortex-M0+ has no SWO).
- **BOOT0 = PA14.** The BOOT button pulls PA14 high through 1 k while
  NRST is released. The G0 datasheet (DS12232 section 3.5) says the boot pin
  "is shared with a standard GPIO and can be enabled through the boot selector
  option bit". *To verify on the Nucleo (phase 5), RM0444 not in hand:* ST
  forum reports say the factory option `nBOOT_SEL` is 1, so the PA14 pin is **ignored** and
  BOOT0 comes from the `nBOOT0` option bit. An empty chip still starts the
  ROM bootloader (empty-flash check), so the first USB DFU flash works. Then
  the firmware clears `nBOOT_SEL` once at first boot, so the button works
  afterwards. The application can also jump to ROM DFU on a console command.
  SWD always works as the fallback. Keep the SWD probe disconnected while
  using the button, because PA14 is also SWCLK.
- *To verify on the Nucleo:* the ROM bootloader offers USB DFU on the G0B1
  (ST AN2606, not in hand). The G071 datasheet lists only USART, I2C and SPI,
  but the G071 has no USB. If DFU is missing, flash Katapult over SWD once.

## Connectors

| Ref | Connector | Pin 1 | Pin 2 | Pin 3 | Pin 4 |
|---|---|---|---|---|---|
| J1, J2 | BUS IN / BUS OUT, Molex Micro-Fit 3.0 2 × 2 right-angle THT (43045-0421 footprint, 43045-0400 also fits) | VM | GND | CANH | CANL |
| J3 | Motor, JST-XH 4-pin SMD side entry (S4B-XH-SM4-TB) | A1 (OA1) | A2 (OA2) | B1 (OB1) | B2 (OB2) |
| J4 | USB-C 2.0 receptacle (HRO TYPE-C-31-M-12) | — | — | — | — |
| J5 | AUX, JST-SH 4-pin SMD (Qwiic / STEMMA QT pinout) | GND | +3V3 | AUX_SDA (PB14) | AUX_SCL (PB13) |
| J6 | SWD, Tag-Connect TC2030 (pads only) | +3V3 | SWDIO | NRST | SWCLK |

Micro-Fit pin numbering: pins 1–2 are one row and 3–4 the other, so the power
pair and the CAN pair each sit on adjacent contacts in a row. J1 and J2 are
wired pin for pin in parallel. Bus VM passes straight through to the next node,
and only this node's own load goes through its fuse.

The BTT/Klipper toolhead cable pinout is **not verified** (no BTT documentation
or cable to hand). The pinout above is ours. Before relying on an
off-the-shelf toolhead cable, check its pinout with a meter.

The AUX pinout follows Qwiic (1 GND, 2 3V3, 3 SDA, 4 SCL), so Qwiic/STEMMA QT
sensors plug straight in on I2C2. Used as plain GPIO (end stop to GND), the
on-board pull-ups do the job.

## Other buses

| Bus | Pins | Settings |
|---|---|---|
| CAN | FDCAN1 PB8/PB9 → TJA1051T/3 | Classic CAN 500 kbit/s, 8 MHz HSE → PLL 64 MHz, FDCAN kernel clock from PLLQ or PCLK |
| TMC2209 UART | USART2 PA2 half-duplex, 1 k series + 10 k pull-up to 3V3 | 115200 baud, address 0 (MS1 = MS2 = GND) |
| AS5600 | I2C1 PB6/PB7, 2.2 k pull-ups | 1 MHz Fast-mode Plus (set `I2C_PB6_FMP`/`I2C_PB7_FMP` in SYSCFG) |
| AUX | I2C2 PB13/PB14, 4.7 k pull-ups | 100–400 kHz |
| USB | PA11/PA12 | Full speed device, HSI48 + CRS (sync from USB SOF), no crystal needed |
