#!/usr/bin/env python3
"""Builds motor-node.kicad_pcb from the schematic: 4-layer stack, outline,
motor holes, footprints with their nets, placement, net classes, and the
inner planes (GND on In1.Cu, +3.3V on In2.Cu).

Run with KiCad's Python (system python3 with pcbnew), KiCad closed:

    python3 tools/gen_schematic.py     # only if the schematic changed
    python3 tools/build_pcb.py --place # first time only: placement

WARNING: --place rebuilds the board from scratch and overwrites every hand
edit, routing included. Once routing has started, never run it again: add new
parts with KiCad's "Update PCB from Schematic" instead.

Sides: F (front) = outer face, away from the motor. B (back) = motor side,
facing the magnet. U7 (AS5600) sits exactly on the shaft axis on B. Other B
parts are passives and small packages; the tallest is L1 (2.0 mm, U7 is
1.75 mm), off the axis.
Coordinates: KiCad board mm, seen from the outer face, Y down. The shaft axis
is at (CX, CY).
"""
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from sch import parse, child, children  # noqa: E402

SCH = ROOT / "motor-node.kicad_sch"
BOARD = ROOT / "motor-node.kicad_pcb"
PRO = ROOT / "motor-node.kicad_pro"
KLIB = "/usr/share/kicad/footprints"

CX, CY = 150.0, 100.0
SIZE = 42.3                    # NEMA 17 body
X0, Y0, X1, Y1 = CX - SIZE / 2, CY - SIZE / 2, CX + SIZE / 2, CY + SIZE / 2
R_CORNER = 3.0
HOLE_D = 15.5                  # half of the 31 mm motor hole pattern
HOLES = {"H1": (CX - HOLE_D, CY - HOLE_D), "H2": (CX + HOLE_D, CY - HOLE_D),
         "H3": (CX + HOLE_D, CY + HOLE_D), "H4": (CX - HOLE_D, CY + HOLE_D)}
SCREW_KEEP = 3.6               # radius kept free of copper and parts (washer, spacer)

# ref: (x, y, rotation, side). Position = footprint origin, rotation as the
# board editor shows it.
PLACE = {}  # filled in below, block by block


def mm(v):
    return pcbnew.FromMM(v)


def pt(x, y):
    return pcbnew.VECTOR2I(mm(x), mm(y))


def netlist():
    out = Path(tempfile.mkdtemp()) / "node.net"
    subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadsexpr",
                    "-o", str(out), str(SCH)], check=True, capture_output=True)
    tree = parse(out.read_text())
    comps = {}
    for c in children(child(tree, "components"), "comp"):
        ref = str(child(c, "ref")[1])
        fields = {}
        fl = child(c, "fields")
        for f in children(fl, "field") if fl else []:
            vals = [v for v in f[2:] if not isinstance(v, list)]
            fields[str(child(f, "name")[1])] = str(vals[0]) if vals else ""
        sp = child(c, "sheetpath")
        props = {str(child(p, "name")[1]): str(child(p, "value")[1]) if child(p, "value") else ""
                 for p in children(c, "property")}
        comps[ref] = {
            "value": str(child(c, "value")[1]),
            "footprint": str(child(c, "footprint")[1]),
            "path": str(child(sp, "tstamps")[1]) + str(child(c, "tstamps")[1]),
            "sheetname": str(child(sp, "names")[1]),
            "fields": fields,
            "dnp": "dnp" in props,
            "nobom": "exclude_from_bom" in props,
            "noboard": "exclude_from_board" in props,
        }
    pins = {}
    for n in children(child(tree, "nets"), "net"):
        name = str(child(n, "name")[1])
        for node in children(n, "node"):
            pins[(str(child(node, "ref")[1]), str(child(node, "pin")[1]))] = name
    return comps, pins


def add_footprints(board, comps, pins):
    nets = {}
    for name in sorted(set(pins.values())):
        ni = pcbnew.NETINFO_ITEM(board, name)
        board.Add(ni)
        nets[name] = ni
    for ref, c in sorted(comps.items()):
        lib, name = c["footprint"].split(":")
        fp = pcbnew.FootprintLoad(f"{KLIB}/{lib}.pretty", name)
        assert fp, c["footprint"]
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        fp.SetReference(ref)
        fp.SetValue(c["value"])
        fp.SetPath(pcbnew.KIID_PATH(c["path"]))
        fp.SetSheetname(c["sheetname"].strip("/"))
        for k, v in c["fields"].items():
            if k in ("Reference", "Value", "Footprint"):
                continue
            fp.SetField(k, v)
            fp.GetField(k).SetVisible(False)
        fp.SetDNP(c["dnp"])
        fp.SetExcludedFromBOM(c["nobom"])
        for pad in fp.Pads():
            n = pins.get((ref, pad.GetNumber()))
            if n:
                pad.SetNet(nets[n])
        board.Add(fp)
    return nets


def find(board, ref):
    for fp in board.GetFootprints():
        if fp.GetReference() == ref:
            return fp
    raise KeyError(ref)


def place(board):
    missing = sorted(set(fp.GetReference() for fp in board.GetFootprints()) - set(PLACE))
    assert not missing, f"no position for {missing}"
    for ref, (x, y, rot, side) in PLACE.items():
        fp = find(board, ref)
        if side == "B" and not fp.IsFlipped():
            fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        fp.SetOrientationDegrees(rot)
        fp.SetPosition(pt(x, y))
    for ref, (x, y) in HOLES.items():
        fp = pcbnew.FootprintLoad(KLIB + "/MountingHole.pretty", "MountingHole_3.2mm_M3")
        fp.SetFPID(pcbnew.LIB_ID("MountingHole", "MountingHole_3.2mm_M3"))
        fp.SetReference(ref)
        fp.SetValue("M3")
        fp.SetAttributes(pcbnew.FP_BOARD_ONLY | pcbnew.FP_EXCLUDE_FROM_BOM
                         | pcbnew.FP_EXCLUDE_FROM_POS_FILES)
        fp.Reference().SetVisible(False)
        fp.SetPosition(pt(x, y))
        fp.SetLocked(True)
        board.Add(fp)
    find(board, "U7").SetLocked(True)  # on the shaft axis: do not move


def draw_outline(board):
    r = R_CORNER

    def add(s):
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetWidth(mm(0.1))
        board.Add(s)

    for a, b in (((X0 + r, Y0), (X1 - r, Y0)), ((X1, Y0 + r), (X1, Y1 - r)),
                 ((X1 - r, Y1), (X0 + r, Y1)), ((X0, Y1 - r), (X0, Y0 + r))):
        s = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_SEGMENT)
        s.SetStart(pt(*a)); s.SetEnd(pt(*b)); add(s)
    for cx, cy, a0 in ((X1 - r, Y0 + r, 270), (X1 - r, Y1 - r, 0),
                       (X0 + r, Y1 - r, 90), (X0 + r, Y0 + r, 180)):
        p = [(cx + r * math.cos(math.radians(a0 + t)), cy + r * math.sin(math.radians(a0 + t)))
             for t in (0, 45, 90)]
        s = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_ARC)
        s.SetArcGeometry(pt(*p[0]), pt(*p[1]), pt(*p[2])); add(s)


def circle(o, x, y, r, n=32):
    o.NewOutline()
    for i in range(n):
        a = 2 * math.pi * i / n
        o.Append(mm(x + r * math.cos(a)), mm(y + r * math.sin(a)))


def keepouts(board):
    """No copper and no parts round the screws (washers, spacers)."""
    for ref, (x, y) in HOLES.items():
        z = pcbnew.ZONE(board)
        z.SetZoneName("screw keep-out " + ref)
        z.SetIsRuleArea(True)
        z.SetLayerSet(pcbnew.LSET.AllCuMask())
        z.SetDoNotAllowTracks(True); z.SetDoNotAllowVias(True)
        z.SetDoNotAllowZoneFills(True); z.SetDoNotAllowPads(False)
        z.SetDoNotAllowFootprints(False)  # the hole courtyards keep parts away
        circle(z.Outline(), x, y, SCREW_KEEP)
        board.Add(z)


def gnd_plane(board, nets):
    """Solid GND on In1.Cu, the reference plane under everything, and +3.3V
    on In2.Cu (the router treats both inner layers as planes)."""
    plane(board, nets["GND"], pcbnew.In1_Cu, "GND plane")
    plane(board, nets["+3.3V"], pcbnew.In2_Cu, "+3.3V plane")


def plane(board, net, layer, name):
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(net)
    z.SetZoneName(name)
    z.SetLocalClearance(mm(0.25))
    z.SetMinThickness(mm(0.2))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
    z.SetAssignedPriority(0)
    o = z.Outline(); o.NewOutline()
    for x, y in ((X0, Y0), (X1, Y0), (X1, Y1), (X0, Y1)):
        o.Append(mm(x), mm(y))
    board.Add(z)


def stackup(board):
    board.SetCopperLayerCount(4)
    ds = board.GetDesignSettings()
    ds.SetBoardThickness(mm(1.6))
    ls = board.GetEnabledLayers()
    for layer in (pcbnew.In1_Cu, pcbnew.In2_Cu):
        ls.AddLayer(layer)
    board.SetEnabledLayers(ls)
    board.SetLayerName(pcbnew.In1_Cu, "In1.Cu")
    board.SetLayerName(pcbnew.In2_Cu, "In2.Cu")


NETCLASSES = [
    # name, track, clearance, via pad, via drill, nets / patterns
    ("Default", 0.15, 0.15, 0.6, 0.3, []),
    ("Bus", 1.5, 0.3, 0.8, 0.4, ["/power/VM_BUS", "/power/VM_FUSED"]),
    ("VM", 0.8, 0.2, 0.8, 0.4, ["VM"]),
    ("Motor", 0.6, 0.2, 0.8, 0.4, ["/driver/MOT_*", "/driver/TMC_BR*"]),
    ("Power", 0.4, 0.15, 0.6, 0.3, ["+5V", "+3.3V", "/power/+5V_SYS", "VBUS",
                                    "/power/BUCK_SW", "/driver/TMC_5V"]),
    ("GND", 0.4, 0.15, 0.6, 0.3, ["GND"]),
    ("CAN", 0.25, 0.2, 0.6, 0.3, ["CANH", "CANL", "/can/TERM_*"]),
    ("USB", 0.25, 0.15, 0.6, 0.3, ["USB_DP", "USB_DM"]),
]


def write_project():
    """Net classes and design rules (JLC 4-layer capabilities, with margin)."""
    pro = json.loads(PRO.read_text())
    tmpl = pro["net_settings"]["classes"][0]
    classes, patterns = [], []
    for i, (name, tw, cl, vd, vdr, pats) in enumerate(NETCLASSES):
        c = dict(tmpl)
        c.update(name=name, track_width=tw, clearance=cl, via_diameter=vd, via_drill=vdr,
                 diff_pair_width=0.25, diff_pair_gap=0.2,
                 priority=2147483647 if name == "Default" else i)
        classes.append(c)
        patterns += [{"netclass": name, "pattern": p} for p in pats]
    pro["net_settings"]["classes"] = classes
    pro["net_settings"]["netclass_patterns"] = patterns
    pro["net_settings"]["netclass_assignments"] = None
    rules = pro["board"]["design_settings"]["rules"]
    rules.update(min_clearance=0.15, min_track_width=0.15, min_via_diameter=0.5,
                 min_via_annular_width=0.13, min_through_hole_diameter=0.2,
                 min_hole_clearance=0.25, min_hole_to_hole=0.5,
                 min_copper_edge_clearance=0.3, min_silk_clearance=0.0)
    ds = pro["board"]["design_settings"]
    ds["track_widths"] = [0.0, 0.15, 0.2, 0.25, 0.3, 0.4, 0.6, 0.8, 1.0, 1.5]
    ds["via_dimensions"] = [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.6, "drill": 0.3},
                            {"diameter": 0.8, "drill": 0.4}]
    PRO.write_text(json.dumps(pro, indent=2) + "\n")


# ---------------------------------------------------------------- placement
# Floorplan (outer face): bus connectors J1/J2 on the top edge, motor
# connector J3 on the bottom edge with the TMC2209 next to it, USB-C and AUX
# on the right edge, power path down the left side, MCU in the middle (its
# CAN/encoder pins face up, TMC pins down, USB/aux right, supply and crystal
# left). The motor side carries U7 on the axis and flat passives.

PLACE.update({
    # bus connectors, mating face flush with the top edge
    "J1": (142.5, 87.92, 0, "F"),
    "J2": (154.5, 87.92, 0, "F"),
    # MCU next to the axis (U7 is under its left half)
    "U1": (153.0, 99.6, 0, "F"),
    # motor connector, mating face on the bottom edge; driver beside it
    "J3": (150.0, 115.35, 0, "F"),
    "U6": (141.6, 106.2, 180, "F"),
    # USB-C and AUX on the right edge
    "J4": (167.6, 95.6, 90, "F"),
    "J5": (168.0, 107.0, 90, "F"),
})

# outer face, power input (top left): PTC, reverse FET, TVS, bulk
PLACE.update({
    "F1": (134.0, 90.4, 0, "F"),
    "TP1": (130.4, 93.6, 0, "F"),
    "R1": (137.0, 93.9, 0, "F"),
    "Q1": (141.0, 94.3, 0, "F"),
    "D4": (141.6, 98.6, 90, "F"),
    "C1": (134.0, 99.0, 0, "F"),
    "D1": (131.4, 106.6, 90, "F"),
    "C4": (135.2, 105.4, 90, "F"),
    "TP4": (130.4, 111.6, 0, "F"),
})

# outer face, driver support next to U6
PLACE.update({
    "C29": (137.6, 104.6, 90, "F"),
    "C30": (137.6, 107.9, 90, "F"),
    "R13": (139.2, 110.6, 180, "F"),   # BRA pad straight under U6.23
    "C26": (145.7, 104.6, 90, "F"),
    "C25": (145.7, 107.75, 90, "F"),
    "C27": (143.7, 99.7, 90, "F"),
})

# outer face, MCU decoupling column, SWD pads, status LEDs, ID jumpers
PLACE.update({
    "C11": (146.2, 95.2, 0, "F"),
    "C12": (146.2, 96.8, 0, "F"),
    "C13": (146.2, 98.4, 0, "F"),
    "C14": (146.2, 100.0, 0, "F"),
    "C18": (146.2, 101.6, 0, "F"),
    "J6": (150.6, 107.0, 0, "F"),
    "JP2": (155.6, 107.0, 90, "F"),
    "JP3": (158.3, 107.0, 90, "F"),
    "D7": (149.0, 93.3, 0, "F"),
    "R5": (152.2, 93.3, 0, "F"),
    "D8": (155.4, 93.3, 0, "F"),
    "R6": (158.6, 93.3, 0, "F"),
})

# outer face, USB next to J4, AUX series resistors and ESD next to J5
PLACE.update({
    "U4": (160.25, 96.5, 90, "F"),
    "C19": (160.3, 100.2, 0, "F"),
    "D3": (161.0, 102.6, 0, "F"),
    "D6": (162.6, 106.4, 90, "F"),
    "R24": (161.2, 109.4, 0, "F"),
    "R25": (161.2, 111.05, 0, "F"),
})

# motor side (B). Everything here is flat (<= 2.5 mm) and stays clear of
# the axis except U7 and its parts.
PLACE.update({
    # encoder on the axis
    "U7": (CX, CY, 0, "B"),
    "C33": (155.6, 99.0, 0, "B"),
    "C34": (155.6, 100.7, 0, "B"),
    "R21": (158.8, 99.0, 0, "B"),
    "R22": (158.8, 100.7, 0, "B"),
    "R23": (157.2, 102.4, 0, "B"),
    # CAN transceiver under the bus connectors
    "U5": (150.0, 94.4, 0, "B"),
    "R10": (155.6, 92.5, 0, "B"),
    "R11": (155.0, 95.8, 90, "B"),
    "R12": (157.4, 95.8, 90, "B"),
    "JP1": (161.0, 93.0, 0, "B"),
    "C24": (160.0, 96.4, 90, "B"),
    "C23": (162.0, 96.4, 90, "B"),
    "D5": (143.4, 94.0, 0, "B"),
    "C21": (140.4, 94.4, 90, "B"),
    "C22": (138.6, 94.4, 90, "B"),
    # crystal under U1's left pins
    "Y1": (144.3, 100.0, 90, "B"),
    "C16": (140.9, 99.2, 0, "B"),
    "C17": (140.9, 101.0, 0, "B"),
    "C15": (144.3, 96.8, 0, "B"),
    # buck and LDO under the power input
    "U2": (134.2, 99.0, 0, "B"),
    "C6": (134.2, 96.4, 0, "B"),
    "C3": (137.9, 98.2, 0, "B"),
    "C5": (130.4, 99.6, 90, "B"),
    "L1": (133.5, 104.2, 0, "B"),
    "C7": (137.4, 102.0, 90, "B"),
    "C8": (137.4, 105.8, 90, "B"),
    "U3": (133.5, 109.0, 0, "B"),
    "C9": (130.2, 108.5, 90, "B"),
    "D2": (138.1, 110.6, 0, "B"),
    "C10": (141.0, 112.85, 0, "B"),
    # driver parts under and below U6
    "TH1": (141.6, 102.95, 0, "B"),
    "C28": (144.6, 104.6, 90, "B"),
    "C31": (145.0, 107.6, 0, "B"),
    "R14": (145.6, 110.6, 0, "B"),
    "R15": (150.6, 104.0, 0, "B"),
    "R16": (150.6, 105.7, 0, "B"),
    "R17": (150.6, 107.4, 0, "B"),
    "R18": (150.6, 109.1, 0, "B"),
    "R19": (155.3, 104.0, 0, "B"),
    "R20": (155.3, 105.7, 0, "B"),
    "C32": (155.3, 107.4, 0, "B"),
    # VM sense
    "R2": (155.3, 109.1, 0, "B"),
    "R3": (158.4, 104.0, 0, "B"),
    "C2": (158.4, 105.7, 0, "B"),
    # USB passives
    "R7": (161.6, 100.0, 90, "B"),
    "R8": (162.0, 102.6, 0, "B"),
    "C20": (160.5, 90.6, 0, "B"),
    "R9": (163.8, 95.9, 90, "B"),
    # buttons and AUX passives under J4/J5
    "SW1": (167.5, 103.5, 0, "B"),
    "SW2": (167.5, 107.6, 0, "B"),
    "R4": (163.0, 106.0, 90, "B"),
    "R26": (159.6, 109.0, 0, "B"),
    "R27": (159.6, 110.7, 0, "B"),
    "C35": (162.9, 109.0, 0, "B"),
    "C36": (162.9, 110.7, 0, "B"),
    # test points
    "TP2": (149.0, 112.0, 0, "B"),
    "TP3": (151.6, 112.0, 0, "B"),
    "TP5": (154.2, 112.0, 0, "B"),
    "TP6": (156.8, 112.0, 0, "B"),
})


def main():
    if "--place" not in sys.argv:
        sys.exit(__doc__)
    comps, pins = netlist()
    board = pcbnew.NewBoard(str(BOARD)) if not BOARD.exists() else pcbnew.LoadBoard(str(BOARD))
    for item in list(board.GetFootprints()) + list(board.GetTracks()) + list(board.Zones()) \
            + list(board.GetDrawings()):
        board.Delete(item)
    stackup(board)
    nets = add_footprints(board, comps, pins)
    place(board)
    draw_outline(board)
    keepouts(board)
    gnd_plane(board, nets)
    board.Save(str(BOARD))
    write_project()
    print(f"wrote {BOARD.name}: {len(board.GetFootprints())} footprints")


if __name__ == "__main__":
    main()
