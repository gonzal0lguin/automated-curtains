#!/usr/bin/env python3
"""Rev B edit of the panel PCB: TMC2209 module and RJ45 out, CAN bus in.

Run once with KiCad's Python (system python3 with pcbnew), KiCad closed,
from hardware/blinds-pcb:

    python3 tools/pcb_revb/revb.py [--board other.kicad_pcb]

It edits the routed rev A board in place. Outside the top-left corner it
only removes dangling copper, adds the SDA/SCL link and GND vias. place.py and route.py are not run again (they would
undo the hand edits recorded in doc/pcb-layout.md).

 1. Remove A1, C11, C12, C13, R5, R6 and the RJ45 J2, and every track and
    via of the nets that no longer exist (STEP, DIR, EN, UART, motor phases).
 2. Add the rev B parts from the schematic netlist (kicad-cli export), with
    the symbol links KiCad's parity check needs, and place them in the freed
    corner (PLACE). J2 is now a Micro-Fit 3.0 2 x 2 on the top edge.
 3. Give every pad its schematic net (five NodeMCU pins change net).
 4. Remove the track ends left dangling by step 1, and the GND vias and
    tracks that the new parts sit on.
 5. Route the new connections with the grid router of tools/pcb_routing
    (existing copper is an obstacle; it is only extended, never moved),
    give the new GND pads vias to both zones, and fill the zones. Where a
    new track cuts a piece off a GND zone, a via joins it to the other side.

Not idempotent: it refuses to run on a board that has no A1.
"""
import math
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "pcb_routing"))
import route as R  # noqa: E402  (grid router; its main() is not run)

BOARD = ROOT / "blinds-pcb.kicad_pcb"
SCH = ROOT / "blinds-pcb.kicad_sch"
KLIB = "/usr/share/kicad/footprints"

REMOVE = ["A1", "C11", "C12", "C13", "R5", "R6", "J2"]

# ref: (courtyard centre x, y, rotation as in the footprint editor), back side.
# Front view, board mm. The corner is free between H1, J3 and the NodeMCU.
PLACE = {
    "J2": (108.0, 46.58, 0),       # Micro-Fit: mating face on the top edge
    "D16": (106.0, 57.5, 0),
    "TP6": (113.5, 56.0, 0),
    "TP7": (113.5, 59.0, 0),
    "R17": (100.5, 57.0, 0),
    "R18": (100.5, 60.5, 0),
    "C32": (100.5, 64.0, 0),
    "U4": (107.0, 66.5, 90),
    "C33": (113.0, 63.5, 0),
    "C34": (113.0, 66.7, 0),
    "C35": (113.0, 70.0, 0),
    "R19": (102.0, 71.0, 90),
    "F2": (96.0, 80.0, 90),
    "Q2": (96.0, 71.0, 0),
    "R20": (100.0, 76.0, 90),
    "R21": (103.0, 80.0, 0),
    "C36": (100.0, 81.0, 90),
    "Q3": (106.0, 84.0, 0),
    "R22": (107.5, 80.0, 0),
}


def mm(v):
    return pcbnew.FromMM(v)


def netlist():
    """{ref: (value, lib:footprint, path, sheet, fields, property names)},
    {(ref, pin): net}."""
    with tempfile.TemporaryDirectory() as t:
        out = Path(t) / "net.xml"
        subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml",
                        "-o", str(out), str(SCH)], check=True, capture_output=True)
        root = ET.parse(out).getroot()
    comps = {}
    for c in root.iter("comp"):
        sp = c.find("sheetpath")
        fields = {f.get("name"): f.text or "" for f in c.iter("field")}
        comps[c.get("ref")] = (c.findtext("value"), c.findtext("footprint"),
                               sp.get("tstamps") + c.findtext("tstamps"),
                               sp.get("names"), fields,
                               {p.get("name") for p in c.iter("property")})
    pins = {}
    for n in root.iter("net"):
        for nd in n.iter("node"):
            pins[(nd.get("ref"), nd.get("pin"))] = n.get("name")
    return comps, pins


def put(fp, cx, cy, rot):
    """Back side; courtyard centre on (cx, cy) (same rule as place.py)."""
    if not fp.IsFlipped():
        fp.SetLayerAndFlip(pcbnew.B_Cu)
    fp.SetOrientationDegrees(rot + 180)
    c = fp.GetCourtyard(pcbnew.B_CrtYd).BBox().GetCenter()
    fp.Move(pcbnew.VECTOR2I(mm(cx) - c.x, mm(cy) - c.y))


def add_parts(board, comps):
    f1 = board.FindFootprintByReference("F1")
    added = []
    for ref in sorted(comps):
        if board.FindFootprintByReference(ref):
            continue
        value, fpid, path, sheet, fields, props = comps[ref]
        lib, name = fpid.split(":")
        fp = pcbnew.FootprintLoad("%s/%s.pretty" % (KLIB, lib), name)
        if fp is None:
            sys.exit("footprint not found: " + fpid)
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        fp.SetReference(ref)
        fp.SetValue(value)
        fp.SetPath(pcbnew.KIID_PATH(path))
        fp.SetSheetname(sheet)
        fp.SetSheetfile(SCH.name)
        for k, v in fields.items():
            if k in ("Reference", "Value", "Footprint"):
                continue
            fp.SetField(k, v)
            fp.GetField(k).SetVisible(False)
        fp.SetExcludedFromBOM("exclude_from_bom" in props)   # as the symbol
        if ref == "F2":                      # same 1812 block model as F1
            fp.Models().clear()
            for m in f1.Models():
                fp.Models().append(m)
        board.Add(fp)
        if ref not in PLACE:
            sys.exit("no place for " + ref)
        put(fp, *PLACE[ref])
        added.append(ref)
    return added


def set_nets(board, pins):
    changed = []
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            key = (fp.GetReference(), pad.GetNumber())
            if key not in pins:
                continue
            name = pins[key]
            if pad.GetNetname() == name:
                continue
            net = board.FindNet(name)
            if net is None:
                net = pcbnew.NETINFO_ITEM(board, name)
                board.Add(net)
            if pad.GetNetname():
                changed.append("%s.%s %s -> %s" % (key + (pad.GetNetname(), name)))
            pad.SetNet(net)
    return changed


def seg_dist(t, x, y):
    a, b = t.GetStart(), t.GetEnd()
    dx, dy = b.x - a.x, b.y - a.y
    L = dx * dx + dy * dy
    u = 0 if L == 0 else max(0.0, min(1.0, ((x - a.x) * dx + (y - a.y) * dy) / L))
    return math.hypot(a.x + u * dx - x, a.y + u * dy - y)


def touches(board, item, x, y, layer):
    """Is (x, y) on `layer` connected to some other copper of the item's net?"""
    net = item.GetNetCode()
    uid = item.m_Uuid.AsString()
    p = pcbnew.VECTOR2I(x, y)
    for t in board.GetTracks():
        if t.GetNetCode() != net or t.m_Uuid.AsString() == uid:
            continue
        if t.GetClass() == "PCB_VIA":
            if t.HitTest(p, 0):
                return True
        elif t.GetLayer() == layer and seg_dist(t, x, y) < mm(0.001):
            return True      # on the other track's centre line, not just its copper
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            if pad.GetNetCode() == net and pad.IsOnLayer(layer) and pad.HitTest(p, 0, layer):
                return True
    return False


def prune(board):
    """Delete dangling track ends (or shorten them to the last T-junction) and
    non-GND vias that no longer join tracks on both layers."""
    removed = trimmed = last = 0
    while True:
        dead = []
        for t in board.GetTracks():
            if t.GetClass() == "PCB_VIA":
                if t.GetNetname() == "GND":
                    continue
                layers = {o.GetLayer() for o in board.GetTracks()
                          if o.GetClass() == "PCB_TRACK" and o.GetNetCode() == t.GetNetCode()
                          and (t.HitTest(o.GetStart(), 0) or t.HitTest(o.GetEnd(), 0))}
                if len(layers) < 2:          # joins nothing to the other layer
                    dead.append(t)
                continue
            for end, e in enumerate((t.GetStart(), t.GetEnd())):
                if touches(board, t, e.x, e.y, t.GetLayer()):
                    continue
                cut = branch_point(board, t, e)
                if cut is None:
                    dead.append(t)
                elif end == 0:
                    t.SetStart(cut)
                    trimmed += 1
                else:
                    t.SetEnd(cut)
                    trimmed += 1
                break
        if not dead and trimmed == last:
            return removed, trimmed
        last = trimmed
        for t in dead:
            board.Delete(t)
        removed += len(dead)


def branch_point(board, t, e):
    """Nearest point to the dangling end e where other copper of the net
    joins t partway along (a T-junction), or None."""
    net, uid = t.GetNetCode(), t.m_Uuid.AsString()
    o_end = t.GetEnd() if t.GetStart() == e else t.GetStart()
    best = None
    for o in board.GetTracks():
        if o.GetNetCode() != net or o.m_Uuid.AsString() == uid:
            continue
        if o.GetClass() == "PCB_VIA":
            pts = [o.GetPosition()]
        elif o.GetLayer() == t.GetLayer():
            pts = [o.GetStart(), o.GetEnd()]
        else:
            continue
        for p in pts:
            d = math.hypot(p.x - e.x, p.y - e.y)
            far = math.hypot(p.x - o_end.x, p.y - o_end.y)
            if d > mm(0.005) and far > mm(0.005) and seg_dist(t, p.x, p.y) < mm(0.001) \
                    and (best is None or d < best[0]):
                best = (d, pcbnew.VECTOR2I(p.x, p.y))
    return best and best[1]


# router class per net (tools/pcb_routing/route.py RC), narrow fallback second
CLASS = {"+12V": ("p12", "p12n"), "Net-(Q2-S)": ("p12", "p12n"), "/BUS_VM": ("p12", "p12n"),
         "+5V": ("p5", "p3", "sig"), "+3.3V": ("p3", "sig")}
FIRST = ["+12V", "Net-(Q2-S)", "/BUS_VM"]
LOST = ["/SDA", "/SCL"]      # ran through the RJ45 corner: may need a new link
# the 12 V bus nets are in net class Power12 (blinds-pcb.kicad_pro): their
# neighbours keep 0.3 mm from them, like from +12V
R.NET_CLR.update({"Net-(Q2-S)": 0.3, "/BUS_VM": 0.3})


def clear_under(board, added):
    """GND vias and tracks under the new parts go (the zones replace them)."""
    boxes = []
    for ref in added:
        bb = board.FindFootprintByReference(ref).GetCourtyard(pcbnew.B_CrtYd).BBox()
        bb.Inflate(mm(0.4))
        boxes.append(bb)
    n = 0
    for t in list(board.GetTracks()):
        if t.GetNetname() != "GND":
            continue
        if any(bb.Intersects(t.GetBoundingBox()) for bb in boxes):
            board.Delete(t)
            n += 1
    return n


def hits_new(board, added):
    """Existing non-GND copper that touches a new part's courtyard."""
    out = []
    for ref in added:
        fp = board.FindFootprintByReference(ref)
        bb = fp.GetCourtyard(pcbnew.B_CrtYd).BBox()
        for t in board.GetTracks():
            if t.GetNetname() == "GND" or t.GetLayer() == pcbnew.F_Cu and t.GetClass() != "PCB_VIA":
                continue
            if bb.Intersects(t.GetBoundingBox()):
                out.append("%s under %s" % (t.GetNetname(), ref))
    return sorted(set(out))


def seed(r, board):
    """Existing tracks and vias become obstacles. Returns {uuid: grid nodes on
    the item's centre line}: where new routes may join it."""
    cells = {}
    layer_ix = {pcbnew.F_Cu: R.FRONT, pcbnew.B_Cu: R.BACK}
    for t in board.GetTracks():
        net = t.GetNetname()
        if t.GetClass() == "PCB_VIA":
            x, y = pcbnew.ToMM(t.GetPosition().x), pcbnew.ToMM(t.GetPosition().y)
            d = pcbnew.ToMM(t.GetWidth(pcbnew.F_Cu))
            r.add_prim(R.capsule_prim(x, y, x, y, d / 2, 3, net))
            ix, iy = R.cell(x, y)
            g = R.cxy(ix, iy)
            if math.hypot(g[0] - x, g[1] - y) < 0.01:
                c = iy * R.W + ix
                cells[t.m_Uuid.AsString()] = {c, c + R.NC}
                r.thru.setdefault(net, set()).add(c)
            continue
        a, b = t.GetStart(), t.GetEnd()
        x1, y1, x2, y2 = (pcbnew.ToMM(v) for v in (a.x, a.y, b.x, b.y))
        layer = layer_ix[t.GetLayer()]
        prim = R.capsule_prim(x1, y1, x2, y2, pcbnew.ToMM(t.GetWidth()) / 2, 1 << layer, net)
        r.add_prim(prim)
        on = cells.setdefault(t.m_Uuid.AsString(), set())
        i0, j0 = R.cell(min(x1, x2), min(y1, y2))
        i1, j1 = R.cell(max(x1, x2), max(y1, y2))
        for iy in range(j0, j1 + 1):
            for ix in range(i0, i1 + 1):
                g = R.cxy(ix, iy)
                if R.capsule_prim(x1, y1, x2, y2, 0, 1, None).dist(*g) < 0.01:
                    on.add(layer * R.NC + iy * R.W + ix)
    return cells


def islands(board, net):
    """The net's old copper in connected groups: [(pad names, item uuids)],
    the group with most pads first."""
    board.BuildConnectivity()
    conn = board.GetConnectivity()
    seen, out = set(), []
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            name = "%s.%s" % (fp.GetReference(), pad.GetNumber())
            if pad.GetNetname() != net or name in seen:
                continue
            pads, uids = {name}, set()
            for it in conn.GetConnectedItems(pad):
                if it.GetClass() == "PAD":
                    pads.add("%s.%s" % (it.GetParentFootprint().GetReference(), it.GetNumber()))
                else:
                    uids.add(it.m_Uuid.AsString())
            seen |= pads
            out.append((pads, uids))
    return sorted(out, key=lambda g: -len(g[0]))


def route_new(board, added):
    zc = {(fp.GetReference(), p.GetNumber()): p.GetLocalZoneConnection()
          for fp in board.GetFootprints() for p in fp.Pads()}
    r = R.Router(board)
    cells = seed(r, board)
    new = set(added)
    def span(net):
        xs = [r.pads[n][1] for n in r.netpads[net]]
        ys = [r.pads[n][2] for n in r.netpads[net]]
        return max(xs) - min(xs) + max(ys) - min(ys)
    nets = {r.pads[n][0] for n in r.pads if n.split(".")[0] in new}
    # the 12 V chain first, then the other nets, shortest first
    nets = FIRST + sorted(nets - set(FIRST), key=span) + LOST
    for net in nets:
        if net == "GND":
            continue
        groups = [g for g in islands(board, net)
                  if g[1] or not any(n.split(".")[0] in new for n in g[0])]
        for i, (pads, uids) in enumerate(groups):
            # the biggest group of old copper is the tree; every other one is
            # reached once (at its nearest pad) and then joins the tree whole
            if i:
                name = min(pads, key=lambda n: min(
                    abs(R.cell(*r.pads[n][1:3])[0] - c % R.NC % R.W)
                    + abs(R.cell(*r.pads[n][1:3])[1] - c % R.NC // R.W)
                    for c in r.tree[net]))
                if not any(r._route(net, k, r._target(net, name), "back", True, name)
                           for k in CLASS.get(net, ("sig",))):
                    continue
            for n in pads:
                r._join(net, n)
            for u in uids:
                r.tree.setdefault(net, set()).update(cells.get(u, ()))
        for k in CLASS.get(net, ("sig",)):
            r.failed = [f for f in r.failed if not f.startswith(net + " ")]
            r.auto(net, k)
            if not any(f.startswith(net + " ") for f in r.failed):
                break
    for n in sorted(r.netpads["GND"]):
        if n.split(".")[0] in new:
            r.gnd_via(n)
    r.write()
    for fp in board.GetFootprints():
        for p in fp.Pads():
            p.SetLocalZoneConnection(zc[(fp.GetReference(), p.GetNumber())])
    R.fill(board)
    # new tracks can cut a piece off a GND zone: give each cut-off group of
    # GND pads a via to the other layer, then fill again
    for _ in range(4):
        cut = islands(board, "GND")[1:]
        if not cut:
            break
        for pads, _ in cut:
            name = sorted(pads)[0]
            print("  GND via for cut-off group", " ".join(sorted(pads)))
            if not any(r.gnd_via(n) for n in sorted(pads)):
                r.failed.append("GND " + name)
        r.write()
        R.fill(board)
    else:
        r.failed.append("GND groups still cut off")
    return r.failed


def main():
    path = Path(sys.argv[sys.argv.index("--board") + 1]) if "--board" in sys.argv else BOARD
    board = pcbnew.LoadBoard(str(path))
    if board.FindFootprintByReference("A1") is None:
        sys.exit("no A1 on the board: already rev B")
    comps, pins = netlist()
    gone_nets = set()
    for ref in REMOVE:
        fp = board.FindFootprintByReference(ref)
        for pad in fp.Pads():
            n = pad.GetNetname()
            if n and not any(v == n for v in pins.values()):
                gone_nets.add(n)
        board.Delete(fp)
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            if pad.GetNetname() and pad.GetNetname() not in pins.values():
                gone_nets.add(pad.GetNetname())
    n = 0
    for t in list(board.GetTracks()):
        if t.GetNetname() in gone_nets:
            board.Delete(t)
            n += 1
    print("removed %s; %d tracks/vias of %s" % (" ".join(REMOVE), n, " ".join(sorted(gone_nets))))
    print("added", " ".join(add_parts(board, comps)))
    for c in set_nets(board, pins):
        print("  net", c)
    print("dangling copper: %d tracks/vias removed, %d tracks shortened" % prune(board))
    added = [ref for ref in comps if ref in PLACE]
    print("GND copper under the new parts: %d removed" % clear_under(board, added))
    prune(board)
    bad = hits_new(board, added)
    if bad:
        board.Save(str(path))
        sys.exit("existing copper under new parts (move them): " + "; ".join(bad))
    failed = route_new(board, added)
    board.Save(str(path))
    if failed:
        sys.exit("NOT ROUTED: " + "; ".join(failed))


if __name__ == "__main__":
    main()
