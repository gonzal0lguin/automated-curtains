# Motor node firmware

Firmware for the motor node (STM32G0B1CBT6 + TMC2209 + AS5600, classic CAN at
500 kbit/s). The bus protocol is in `../protocol/PROTOCOL.md`; positions are in
encoder ticks (4096 per turn).

## Layout

| Path | Contents |
|---|---|
| `lib/node_core/` | Hardware-independent node: state machine, ramp generator, encoder tracker, servo corrections, parameters, wear-levelled flash log, TMC2209 driver, text console. Talks to the hardware only through the interfaces in `hal.h` |
| `src/` | STM32 side: `stm32_hal.*` implements `hal.h` (FDCAN, TIM3 step pulses, USART2 single-wire to the TMC2209, AS5600 on I2C1, flash, ADC, IWDG, ROM bootloader entry); `board_pins.h` is the pin map; `main.cpp` wires it together |
| `test/sim/` | Simulated clock, bus, stepper + motor, encoder, TMC2209, flash and board |
| `test/test_core/` | Unit tests (ramp, params, flash log, encoder tracker, TMC2209 frames) |
| `test/test_node/` | The whole node in the simulated world, driven over the simulated bus |
| `boards/` | PlatformIO board file for the bare STM32G0B1CBT6 |

## Build and test

```sh
pio test -e native          # host tests, no hardware needed
pio run -e node             # firmware for the node board
pio run -e node -t upload   # flash over USB DFU
pio run -e nucleo           # same firmware on a NUCLEO-G0B1RE (ST-LINK upload)
```

To get into USB DFU: hold BOOT0 (the button on the board) during reset, or
type `dfu` on the console. `dfu` stores a flag in the TAMP backup register
and resets; the early boot code sees it and jumps to the ROM bootloader before
anything else is initialised.

## Console

On USB CDC and on USART1 (PA9 TX / PA10 RX, 115200 8N1, test pads). Type
`help`.

| Command | Does |
|---|---|
| `status` | State, error, position, target, step count |
| `params`, `get <name>`, `set <name> <value>` | Parameters (names as in `PROTOCOL.md`) |
| `save`, `defaults` | Save the parameters to flash, load the defaults |
| `arm`, `disarm`, `stop`, `estop`, `clear` | Same as the bus commands |
| `move <ticks> [vmax] [accel]`, `rel …`, `jog …`, `vel <ticks/s> [accel]` | Motion |
| `zero [ticks]` | SetPosition |
| `ratio` | Measure steps per tick and the encoder direction |
| `node_id <1..62>` | Set and save the base address (applies after reboot) |
| `driver` | TMC2209 registers and flags |
| `reboot`, `dfu` | Reset, reset into the ROM bootloader |

Console commands go through the same command handler as bus frames, so they
get the same checks and results.

## Flash layout

| Address | Size | Use |
|---|---|---|
| `0x08000000` | 112 KB | Firmware (`board_upload.maximum_size` = 114688) |
| `0x0801C000` | 2 pages | Parameters (wear-levelled log) |
| `0x0801D000` | 6 pages | Position log (wear levelled) |

Pages are 2 KB. Records are written payload first and header last, so a power
cut leaves at most one unreadable record, which is skipped.

## Clock

HSE 8 MHz → PLL → 64 MHz SYSCLK, PCLK 64 MHz, FDCAN from PCLK (500 kbit/s =
64 MHz / 8 / 16 tq). USB runs from HSI48 trimmed by CRS against USB SOF. If
the HSE doesn't start, the firmware runs from HSI16 and prints a warning; CAN
then works but only within about 1 % of the nominal bit rate.

## Nucleo bring-up (NUCLEO-G0B1RE)

The `nucleo` env builds the same firmware with `BOARD_NUCLEO`: the HSE runs in
bypass mode from the ST-LINK's 8 MHz MCO. Wire the modules to the same pins
as the node board (`src/board_pins.h`):

| Function | Pin |
|---|---|
| TMC2209 PDN_UART (1 kΩ to the UART pin, 10 kΩ pull-up) | PA2 |
| STEP / DIR / EN_N / DIAG | PA6 / PA7 / PB1 / PB0 |
| AS5600 SCL / SDA (pull-ups to 3.3 V) | PB6 / PB7 |
| AS5600 OUT / DIR (OUT unused, DIR driven low) | PA3 / PB5 |
| TMC2209 INDEX (unused, may stay open) | PA5 |
| CAN transceiver RX / TX / S (standby, low = on) | PB8 / PB9 / PB3 |
| VM divider (100 k / 10 k) / NTC divider | PA0 / PA1 |
| ID0 / ID1 jumpers (to GND) | PC13 / PC14 |
| Status / fault LEDs (active high) | PC6 / PC7 |
| Console (USB-serial adapter) | PA9 TX / PA10 RX |

Notes:

- The Nucleo has no USB device connector for the G0B1, so the console is only
  on PA9/PA10.
- The ST-LINK virtual COM port uses PA2/PA3. Disconnect it from PA2/PA3 (the
  solder bridges listed in the Nucleo user manual, UM2324) before wiring the
  TMC2209 there.
- PC13 is the Nucleo's user button: pressing it reads as ID0 closed, so the
  address is only read at boot.
- PA5 drives the Nucleo's green LED; with INDEX unused this doesn't matter.
