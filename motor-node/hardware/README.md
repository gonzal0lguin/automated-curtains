# Motor node hardware

KiCad 10 project, 4 layers, 42.3 × 42.3 mm (NEMA 17 back). Schematic only so
far: placement and routing are phase 6.

| File | Contents |
|---|---|
| `motor-node.kicad_sch` + 7 sub-sheets | **Generated.** Do not edit in KiCad: change `tools/gen_schematic.py` and rerun it |
| [`doc/pinmap.md`](doc/pinmap.md) | MCU pins, connectors, buses: the source of truth for nets |
| [`doc/design-notes.md`](doc/design-notes.md) | Every block, its values, and the datasheet checks behind them |
| [`doc/bom.md`](doc/bom.md) | Generated BOM (LCSC numbers later) |
| [`doc/schematic.pdf`](doc/schematic.pdf) | PDF export |
| `lib/motor-node.kicad_sym` | AS5600 symbol |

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
