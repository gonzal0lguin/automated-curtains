# Smart Blinds — control panel PCB

KiCad 10 project for the wall control panel of the motorized blind: a round
board that carries the ESP32, the ring knob, the LED ring, the connector for
the round display and, from rev B, the CAN bus to the motor node
([`../../motor-node/`](../../motor-node/README.md)), which drives the motor.

**Status: rev B schematic and PCB done** (2026-11-27). The schematic is ERC
clean ([`doc/schematic.pdf`](doc/schematic.pdf)): the TMC2209 module and the
RJ45 motor link are replaced by a CAN transceiver and a Micro-Fit bus
connector to the motor node. The PCB is updated to match (DRC clean, see
[`doc/pcb-layout.md`](doc/pcb-layout.md), "Rev B edit"). **The files in
[`fab/`](fab/README.md) are still rev A** (stepper driver on board, RJ45);
do not order from them for a CAN build. Rev B is ordered together with the
motor node, after its hardware test.

## What is on the board

| Block | Part |
|---|---|
| Controller | ESP32 NodeMCU 38-pin, in sockets |
| Knob | ALPS EC35A1520402 ring encoder + centre tact switch |
| Lights | 10 × WS2812B with a 5 V level shifter |
| Power | 12 V barrel jack, fuse, reverse-polarity and surge protection, 5 V 2 A buck (AP63205) |
| Display | Connector for a GC9A01 1.28" round LCD module |
| Motor link | CAN bus (TJA1051T/3, split termination, ESD clamp) and switched 12 V on a Micro-Fit 2×2 to the motor node |
| Extras | Ambient light sensor, 12 V sense, RESET/BOOT buttons, spare I2C header |

## Documents

| File | Contents |
|---|---|
| [`doc/hardware-design.md`](doc/hardware-design.md) | Every circuit block explained: what it does, why each value, what to check |
| [`doc/pinmap.md`](doc/pinmap.md) | ESP32 pin map, connector pinouts, firmware edits for the PCB |
| [`doc/bom.md`](doc/bom.md) | Parts list with packages and LCSC numbers |
| [`doc/schematic.pdf`](doc/schematic.pdf) | Printable schematic |
| [`doc/pcb-layout.md`](doc/pcb-layout.md) | Placement, routing, keep-outs, silkscreen, DRC state |
| [`fab/README.md`](fab/README.md) | Gerbers, LCSC order list, how to order, checks before paying |
| [`doc/PLAN.md`](doc/PLAN.md) | Working plan, decisions and log |
| [`tools/gen_schematic/`](tools/gen_schematic/) | Script that generated the schematic and checks its netlist. **Re-running it overwrites edits made in KiCad** |
| `tools/pcb_placement/`, `tools/pcb_routing/`, `tools/pcb_silk/` | Placement, routing and silkscreen scripts. The board now has hand edits and review fixes: **do not re-run `place.py` or `route.py`** (see `doc/pcb-layout.md`) |
| [`doc/Curtain control panel hardware design.pdf`](doc/Curtain%20control%20panel%20hardware%20design.pdf) | Earlier design study, including the press-the-screen mechanism |
| [`../../motor-node/README.md`](../../motor-node/README.md) | Motor node (rev B): STM32 + TMC2209 + encoder on the back of the NEMA 17, on the CAN bus |
| [`../motor-pcb/README.md`](../motor-pcb/README.md) | Rev A motor encoder board (AS5600 + RJ45 on the back of the NEMA 17) |
| [`../../firmware/panel/README.md`](../../firmware/panel/README.md) | Firmware: build, flash, test firmwares, API |

## Opening the project

Open `blinds-pcb.kicad_pro` with KiCad 10 or newer. Project-specific symbols,
footprints and 3D models are in `lib/` (`blinds.kicad_sym`, `blinds.pretty/`,
`3d/`) and are found through `${KIPRJMOD}`, so no global library setup is needed.

## Things to know before powering it

- **Supply:** 12 V DC, 2 A, centre-positive, 5.5 mm barrel plug.
- **The bus connector J2 carries 12 V for the motor node**, through a 1.5 A
  resettable fuse and a switch the firmware controls (GPIO26, on by default).
  Turn the node off (or unplug the 12 V) before plugging or unplugging the
  bus cable.
- **Motor current** is set on the motor node; see its documentation.
- **USB and 12 V together are fine:** a diode stops USB from powering the
  LED ring or back-feeding the regulator. The NodeMCU itself has no diode on
  its USB 5 V, so do not leave it plugged into a computer that is switched
  off while the 12 V adapter is on.
- **Flashing:** plug USB into the NodeMCU while it sits in the board. If
  automatic download mode fails, hold BOOT, tap RESET, release BOOT.
- **Firmware pins differ from the breadboard prototype.** Apply the edits
  listed in [`doc/pinmap.md`](doc/pinmap.md) before flashing a PCB build.

Assembly order and the bring-up checklist are at the end of
[`doc/hardware-design.md`](doc/hardware-design.md).
