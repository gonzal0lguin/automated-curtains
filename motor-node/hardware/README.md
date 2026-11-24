# Motor node hardware

KiCad 10 project, 4 layers, 42.3 × 42.3 mm (NEMA 17 back). Schematic done;
PCB placed, **not routed yet** (phase 6, see [PCB](#pcb)).

| File | Contents |
|---|---|
| `motor-node.kicad_sch` + 7 sub-sheets | **Generated.** Do not edit in KiCad: change `tools/gen_schematic.py` and rerun it |
| [`doc/pinmap.md`](doc/pinmap.md) | MCU pins, connectors, buses: the source of truth for nets |
| [`doc/design-notes.md`](doc/design-notes.md) | Every block, its values, and the datasheet checks behind them |
| [`doc/bom.md`](doc/bom.md) | Generated BOM (LCSC numbers later) |
| [`doc/schematic.pdf`](doc/schematic.pdf) | PDF export |
| `lib/motor-node.kicad_sym` | AS5600 symbol |
| `motor-node.kicad_pcb` | **Generated placement.** 4 layers: F signal, In1 GND plane, In2 +3.3V plane, B signal |

## Regenerate and check

```sh
python3 tools/gen_schematic.py     # writes the sheets, exports the netlist, checks every pin's net
python3 tools/check_pins.py        # MCU nets vs. pin alternate functions in the KiCad symbol
kicad-cli sch erc --severity-all motor-node.kicad_sch
kicad-cli sch export pdf -o doc/schematic.pdf motor-node.kicad_sch
python3 tools/gen_bom.py           # writes doc/bom.md
```

All five must pass (0 problems / 0 violations) before a commit. `tools/sch.py` is
the generator library, copied from the panel board so this folder stays
self-contained.

## PCB

```sh
python3 tools/build_pcb.py --place    # outline, holes, footprints, placement, net classes, planes
python3 tools/silk_pcb.py             # trims overhanging silk, places the references
python3 tools/route_pcb.py --freerouting freerouting-2.1.0.jar   # fanout + autoroute + widen
kicad-cli pcb drc --schematic-parity --severity-all motor-node.kicad_pcb
```

**Warnings:**
- `build_pcb.py --place` rebuilds the board from scratch, routing included.
- `route_pcb.py` deletes every track and via first.

After hand edits in KiCad, run neither again. Add parts with "Update PCB from Schematic" instead.

- **Sides:**
  - F (outer face) carries the MCU, driver, buck, USB-C and the connectors.
  - B (motor side) carries U7 (AS5600) on the shaft axis, plus passives and
    small packages. The tallest is L1 at 2.0 mm, 0.25 mm taller than U7.
  - Nothing near the screws: copper and parts keep 3.6 mm clear of each
    motor screw.
- **Net classes:**

  | Class | Track width (mm) |
  |---|---|
  | Bus | 1.5 |
  | VM | 0.8 |
  | Motor | 0.6 |
  | Power, GND | 0.4 |
  | CAN, USB | 0.25 |
  | Default | 0.15 |

  `route_pcb.py` routes VM, Motor and Power narrower so the tracks fit out of
  the TMC2209's 0.5 mm-pitch QFN. Afterwards it widens each segment as far as
  DRC allows.
- **Silkscreen:** 27 references fit on silk. The small passives' references
  are hidden there but remain on the Fab layers and in the assembly drawing.
  Footprints J1, J2 and J4 lost the silk that hung over the board edge. DRC
  reports this as 3 "footprint differs from library" warnings, which is
  expected.
- **State (2026-11-24):**
  - Placement: DRC 0 errors, schematic parity 0.
  - Routing:
    - `route_pcb.py`'s own fanout gives 79 GND/+3.3V pads a via to their plane.
    - Freerouting 2.1.0 still leaves about 60 connections unrouted, whatever
      the settings (fanout, neckdown, class widths, In2 as a signal layer).
    - Still to try: Freerouting 1.9.0 (needs a display), or routing by hand
      in KiCad.
- **Heights, for the motor mount** (which will be redesigned):
  - B side: at most 2.0 mm (L1 FNR4020S). U7 SOIC-8 is 1.75 mm; the magnet
    gap is measured from U7. L1 sits off the axis.
  - F side tallest parts:
    - Micro-Fit bus connectors J1/J2: 9.9 mm
    - bulk capacitor C1: 7.7 mm
    - USB-C J4: about 3.2 mm
