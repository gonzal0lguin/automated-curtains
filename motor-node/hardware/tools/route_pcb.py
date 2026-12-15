#!/usr/bin/env python3
"""Autoroutes motor-node.kicad_pcb with Freerouting, then widens the power
and motor tracks as far as the design rules allow.

Run with KiCad's Python (system python3 with pcbnew), KiCad closed, from
motor-node/hardware:

    python3 tools/route_pcb.py --freerouting /path/to/freerouting-2.1.0.jar
        [--board other.kicad_pcb]   # work on a copy
        [--fanout-only]             # stop after step 1

Status (2026-11-24): Freerouting 2.1.0 leaves about 60 connections of this
placement unrouted, whatever the settings, so the board is not routed yet.

Steps:
 1. fan out GND and +3.3V: every SMD pad of these nets gets a short stub
    and a via to its inner plane, placed by this script (Freerouting is poor
    at this). Fanout tracks and vias are locked.
 2. export the board to Specctra DSN. In1.Cu (GND) and In2.Cu (+3.3V) are
    declared power layers, so the router keeps them as solid planes and
    reaches them through vias; it routes signals on F.Cu and B.Cu only.
    The Motor, VM and Power classes are routed narrow (ROUTE_WIDTH): the
    TMC2209 QFN has a 0.5 mm pitch and a wider track cannot leave its pads.
 3. run Freerouting headless (JOB_TIME at most) and import its session (.ses) file.
 4. widen: every Motor, VM, Power and Bus segment is set to its class width; the
    segments that then break a DRC rule step down through WIDTHS until the
    board is clean again. Near the QFN they stay narrow, elsewhere they get
    the full width.
 5. fill the zones and save.

WARNING: this deletes all existing tracks and vias first. Once the routing
has been reviewed or edited by hand in KiCad, do not run it again.
"""
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "motor-node.kicad_pcb"

ROUTE_WIDTH = {"VM": 0.3, "Motor": 0.3, "Power": 0.25}  # class widths given to the router
# class: widths to try after routing, widest first
WIDTHS = {
    "Bus": [1.5, 1.2, 1.0, 0.8, 0.6],
    "VM": [0.8, 0.6, 0.5, 0.4, 0.3],
    "Motor": [0.6, 0.5, 0.4, 0.3],
    "Power": [0.4, 0.3, 0.25],
}
JOB_TIME = "00:10:00"         # Freerouting stops and writes its result after this
PLANES = {"GND": pcbnew.In1_Cu, "+3.3V": pcbnew.In2_Cu}   # fanout nets
POWER_LAYERS = ("In1.Cu", "In2.Cu")   # solid planes: the router does not route on them
VIA = (0.6, 0.3)              # fanout via pad, drill
STUB = (0.3, 0.2)             # fanout stub widths to try
CLR = 0.2                     # fanout clearance to other nets (rule 0.15)
HOLE_GAP = 0.55               # fanout hole to hole (rule 0.5)
SHARE = 1.5                   # mm: a pad reuses a same-net fanout via this close


def mm(v):
    return pcbnew.FromMM(v)


def export_dsn(board, path):
    if not pcbnew.ExportSpecctraDSN(board, str(path)):
        sys.exit("DSN export failed")
    s = path.read_text()
    for layer in POWER_LAYERS:
        old = f"    (layer {layer}\n      (type signal)"
        if old not in s:
            sys.exit(f"{layer} not found in the DSN")
        s = s.replace(old, f"    (layer {layer}\n      (type power)", 1)
    for cls, w in ROUTE_WIDTH.items():
        i = s.index(f"(class {cls} ")
        j = s.index("(width", i)
        k = s.index(")", j)
        s = s[:j] + f"(width {round(w * 1000)}" + s[k:]
    path.write_text(s)


def run_freerouting(jar, dsn, ses):
    cmd = ["java", "-jar", str(jar), "-de", str(dsn), "-do", str(ses),
           f"--router.job_timeout={JOB_TIME}", "-mt", "1",  # -mt >1 throws in 2.1
           "--gui.enabled=false"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode or not ses.exists():
        sys.exit("freerouting failed:\n" + r.stdout[-2000:] + r.stderr[-2000:])


def drc(path):
    with tempfile.TemporaryDirectory() as t:
        out = Path(t) / "drc.json"
        subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "-o", str(out),
                        str(path)], capture_output=True, check=True)
        return json.loads(out.read_text())


def bad_uuids(report):
    bad = set()
    for v in report["violations"]:
        if v["severity"] != "error" or v["type"].startswith("silk") \
                or v["type"] == "unconnected_items":
            continue
        for item in v["items"]:
            bad.add(item["uuid"])
    return bad


def fanout(board, planes=None):
    """Gives every SMD pad of a plane net (planes: net -> layer, default
    PLANES) a stub and a via. Returns the pads that found no room."""
    planes = planes or PLANES
    cu = (pcbnew.F_Cu, pcbnew.B_Cu)
    pads = [p for fp in board.GetFootprints() for p in fp.Pads()]
    items = []          # (net code, {layer: shape}) of every obstacle
    for p in pads:
        items.append((p.GetNetCode(), {l: p.GetEffectiveShape(l) for l in cu if p.IsOnLayer(l)}, p))
    holes = [(p.GetPosition(), max(p.GetDrillSize().x, p.GetDrillSize().y) / 2)
             for p in pads if p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH)]
    vias = []           # (net code, position) of the fanout vias
    keep = [z for z in board.Zones() if z.GetIsRuleArea()]
    box = board.GetBoardEdgesBoundingBox()
    box.Inflate(-mm(0.75))      # via edge 0.45 from the outline (rule 0.3)

    def free(net, shapes, own):
        for n, other, p in items:
            if p is own:
                continue
            gap = 0 if n == net and p is None else mm(CLR) + 1000  # +1 um: rounding
            for l, s in shapes.items():
                if l in other and other[l].Collide(s, gap):
                    return False
        return True

    failed = []
    for p in pads:
        net = p.GetNetname()
        if net not in planes or p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
            continue
        layer = pcbnew.F_Cu if p.IsOnLayer(pcbnew.F_Cu) else pcbnew.B_Cu
        fp = p.GetParentFootprint()
        # pads already tied to the plane by a through-hole pad (QFN thermal vias)
        if any(q.GetNetname() == net and q.GetAttribute() == pcbnew.PAD_ATTRIB_PTH
               and q.GetEffectiveShape(layer).Collide(p.GetEffectiveShape(layer), 0)
               for q in fp.Pads()):
            continue
        c = p.GetPosition()
        bb = p.GetBoundingBox()
        cands = []
        for k in range(16):
            a = k * math.pi / 8
            dx, dy = math.cos(a), math.sin(a)
            # distance from the centre to the pad's box edge along (dx, dy)
            ex = abs(bb.GetWidth() / 2 / dx) if abs(dx) > 1e-6 else 1e12
            ey = abs(bb.GetHeight() / 2 / dy) if abs(dy) > 1e-6 else 1e12
            edge = min(ex, ey)
            for extra in (0.0, 0.2, 0.4, 0.7, 1.0, 1.4, 1.9):
                d = edge + mm(VIA[0] / 2 + CLR + extra)
                cands.append((d, pcbnew.VECTOR2I(int(c.x + dx * d), int(c.y + dy * d))))
        cands.sort(key=lambda t: t[0])
        near = sorted((math.dist((c.x, c.y), (v.x, v.y)), v) for n, v in vias
                      if n == p.GetNetCode() and math.dist((c.x, c.y), (v.x, v.y)) < mm(SHARE))
        done = False
        for w in STUB:
            for _, v in near:       # an existing via of the same net
                t = pcbnew.PCB_TRACK(board)
                t.SetStart(c); t.SetEnd(v); t.SetWidth(mm(w)); t.SetLayer(layer)
                t.SetNet(p.GetNet())
                if free(p.GetNetCode(), {layer: t.GetEffectiveShape(layer)}, p):
                    t.SetLocked(True)
                    board.Add(t)
                    items.append((p.GetNetCode(), {layer: t.GetEffectiveShape(layer)}, None))
                    done = True
                    break
            if done:
                break
            for _, v in cands:
                if not box.Contains(v) or any(z.Outline().Collide(v, mm(VIA[0] / 2 + 0.1)) for z in keep):
                    continue
                if any(math.dist((v.x, v.y), (h.x, h.y)) < r + mm(VIA[1] / 2 + HOLE_GAP)
                       for h, r in holes):
                    continue
                via = pcbnew.PCB_VIA(board)
                via.SetPosition(v); via.SetWidth(mm(VIA[0])); via.SetDrill(mm(VIA[1]))
                via.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); via.SetNet(p.GetNet())
                vs = {l: via.GetEffectiveShape(l) for l in cu}
                if not free(p.GetNetCode(), vs, None):
                    continue
                t = pcbnew.PCB_TRACK(board)
                t.SetStart(c); t.SetEnd(v); t.SetWidth(mm(w)); t.SetLayer(layer)
                t.SetNet(p.GetNet())
                if not free(p.GetNetCode(), {layer: t.GetEffectiveShape(layer)}, p):
                    continue
                for it in (via, t):
                    it.SetLocked(True)
                    board.Add(it)
                items.append((p.GetNetCode(), vs, None))
                holes.append((v, mm(VIA[1] / 2)))
                vias.append((p.GetNetCode(), v))
                items.append((p.GetNetCode(), {layer: t.GetEffectiveShape(layer)}, None))
                done = True
                break
            if done:
                break
        if not done:
            failed.append(f"{fp.GetReference()}.{p.GetNumber()}")
    return failed


def widen(board, path):
    nc = board.GetDesignSettings().m_NetSettings
    segs = {}
    for t in board.GetTracks():
        if t.GetClass() != "PCB_TRACK":
            continue
        cls = nc.GetEffectiveNetClass(t.GetNetname()).GetName()
        if cls in WIDTHS:
            segs[t.m_Uuid.AsString()] = (t, WIDTHS[cls], [0])
    for _, (t, ws, i) in segs.items():
        t.SetWidth(mm(ws[0]))
    baseline = None
    for _ in range(12):
        board.Save(str(path))
        bad = bad_uuids(drc(path))
        if baseline is None:
            # violations that do not involve a widened segment are not ours
            baseline = {u for u in bad if u not in segs}
        stepped = 0
        for u in bad:
            if u in segs:
                t, ws, i = segs[u]
                if i[0] + 1 < len(ws):
                    i[0] += 1
                    t.SetWidth(mm(ws[i[0]]))
                    stepped += 1
        if not stepped:
            break
    return segs


def main():
    if "--freerouting" not in sys.argv:
        sys.exit(__doc__)
    jar = Path(sys.argv[sys.argv.index("--freerouting") + 1])
    path = Path(sys.argv[sys.argv.index("--board") + 1]) if "--board" in sys.argv else BOARD
    board = pcbnew.LoadBoard(str(path))
    for t in list(board.GetTracks()):
        board.Delete(t)
    failed = fanout(board)
    print(f"fanout: {sum(1 for t in board.GetTracks() if t.GetClass() == 'PCB_VIA')} vias, "
          f"no room for {len(failed)} pads: {' '.join(failed)}")
    if "--fanout-only" in sys.argv:
        board.Save(str(path))
        return
    with tempfile.TemporaryDirectory() as t:
        dsn, ses = Path(t) / "board.dsn", Path(t) / "board.ses"
        export_dsn(board, dsn)
        run_freerouting(jar, dsn, ses)
        if not pcbnew.ImportSpecctraSES(board, str(ses)):
            sys.exit("SES import failed")
    board.Save(str(path))
    board = pcbnew.LoadBoard(str(path))
    segs = widen(board, path)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(str(path))
    hist = {}
    for t, ws, i in segs.values():
        hist[ws[i[0]]] = hist.get(ws[i[0]], 0) + 1
    print(f"wrote {path.name}: {len(list(board.GetTracks()))} tracks/vias; "
          f"widened segments by width: {dict(sorted(hist.items()))}")


if __name__ == "__main__":
    main()
