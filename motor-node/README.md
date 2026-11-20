# Motor node

A closed-loop stepper node on CAN bus. The board mounts on the back of a
NEMA 17 (42.3 × 42.3 mm). It carries:

- an STM32G0B1 microcontroller
- a bare TMC2209 driver
- an AS5600 magnetic encoder
- a CAN transceiver
- USB-C for flashing and a console

One locking 4-pin connector pair carries the supply and CAN (VM, GND, CANH,
CANL), with IN and OUT for daisy-chaining. A host commands moves in encoder
ticks. The node runs the motor, checks the encoder, and reports back.

It was built for the automated curtains project, but nothing
in it is specific to curtains. It's meant to be reused as a generic motor
node.

## Layout

| Path | Contents | Status |
|---|---|---|
| [`doc/PLAN.md`](doc/PLAN.md) | Design decisions, hardware plan, phases | Agreed |
| [`protocol/`](protocol/) | CAN protocol: [`PROTOCOL.md`](protocol/PROTOCOL.md) spec + header-only C++ library (`motor_can_protocol.h`), host test | v0 draft |
| `firmware/` | Node firmware (PlatformIO, STM32duino), bootloader | Phase 2 (in progress) |
| [`hardware/`](hardware/) | KiCad project (4 layers): generated schematic, [pin map](hardware/doc/pinmap.md), [design notes](hardware/doc/design-notes.md), [BOM](hardware/doc/bom.md), [PDF](hardware/doc/schematic.pdf) | Schematic done; layout is phase 6 |

## Using the protocol from a host

The protocol is a PlatformIO library with no dependencies. In the host's
`platformio.ini`:

```ini
lib_deps =
    symlink://../../motor-node/protocol      ; inside this repo
    ; later: https://github.com/<user>/motor-node.git#vX.Y (subdirectory protocol)
```

Then:

```cpp
#include <motor_can_protocol.h>
mcan::MoveArgs mv; mv.ticks = 12000;
mcan::Frame f = mcan::encodeMove(mcan::Cmd::MoveAbs, 1, mv);   // send f.id, f.len, f.data
```

## Self-contained rule

This folder will move to its own repository (`git subtree split
--prefix=motor-node`). Until then:

- Nothing under `motor-node/` references paths outside it. Copy helper
  scripts here instead of importing them from elsewhere in the repo.
- Nothing curtain-specific goes into the node firmware or the protocol. Units
  are encoder ticks, and the host does the mapping.
- Other parts of the repo may depend on `motor-node/`, never the other way
  round.

## Status

Phases 0 and 1 are done: protocol v0 is drafted and the node schematic is
generated and checked (netlist, ERC, MCU pin functions). Phase 2, the node
firmware, is in progress. The Nucleo-G0B1RE hardware spike (phase 5) gates the
PCB order. See
[`doc/PLAN.md`](doc/PLAN.md#phases).
