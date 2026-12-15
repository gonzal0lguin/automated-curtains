#!/usr/bin/env python3
"""Grid router for motor-node.kicad_pcb (replaces the Freerouting step of
route_pcb.py, which left ~40-60 connections of this placement unrouted).

Run with KiCad's Python (system python3 with pcbnew), KiCad closed, from
motor-node/hardware:

    python3 tools/grid_route.py [--board other.kicad_pcb]

Steps:
 1. delete all tracks and vias.
 2. route every net on a 0.1 mm grid with A* on three signal layers:
    F.Cu, In2.Cu, B.Cu. Each GND SMD pad is its own job: a short stub that
    ends in a new via to the In1.Cu plane, or at a GND through-hole pad;
    these jobs treat all GND copper as their own. Other nets are routed
    as trees from pad to pad. In1.Cu stays a solid GND plane. In2.Cu
    keeps its +3.3V zone, which fills around the In2 tracks; +3.3V itself
    is routed as tracks, so it does not depend on that pour.
    Copper is rasterised per router class (track width + clearance), so a
    cell is free when a track centred on it keeps every rule. Pads are
    reached at any grid cell inside their copper, so off-grid pads need no
    stubs.
    When a connection finds no free path, it is routed again with the
    other nets' tracks as a cost instead of a wall; the nets it crosses
    are ripped up and queued again (rip-up and reroute, with a history
    cost on contested cells, which every later route pays, so the nets do
    not swap places forever).
 3. write the tracks; Bus, VM, Motor and Power tracks are cut into pieces
    of at most 1 mm and widened with route_pcb.widen() (DRC driven), so
    they stay narrow only where they leave a fine-pitch pad.
 4. fill the zones, save, print the DRC summary.

WARNING: this deletes all existing tracks and vias first. Once the routing
has been reviewed or edited by hand in KiCad, do not run it again.
"""
import heapq
import math
import sys
import time
from collections import deque
from pathlib import Path

import numpy as np
import pcbnew

sys.path.insert(0, str(Path(__file__).resolve().parent))
import route_pcb  # noqa: E402  (same tools directory)

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "motor-node.kicad_pcb"

G = 0.1                        # grid pitch, mm
MARGIN = 0.025                 # added to every clearance (grid effects, polygon error)
EDGE_CLR = 0.3                 # copper to board edge and to NPTH holes
HOLE_GAP = 0.5                 # hole to hole
LAYERS = (pcbnew.F_Cu, pcbnew.In2_Cu, pcbnew.B_Cu)
NL = len(LAYERS)
STEP = (10, 12, 10)            # straight step cost per layer: In2 a little dearer (+3.3V pour)
VIA_COST = 120
PEN = 400                      # soft mode: cost of a cell another net's track uses
HIST = 60                      # added to a cell's history each time it is fought over
MAX_POPS = 800_000
MAX_ROUNDS = 3000              # route_net calls in total
SPLIT = 1.0                    # mm: wide-class tracks are cut into pieces this long
INF = 1 << 60

# Router classes (net class name): route width, clearance, via pad, via drill.
# VM, Motor, Power and Bus are routed narrow and widened afterwards (step 3).
RC = {
    "Default": (0.15, 0.15, 0.5, 0.2),
    "CAN":     (0.25, 0.20, 0.6, 0.3),
    "USB":     (0.25, 0.15, 0.6, 0.3),
    "GND":     (0.30, 0.15, 0.6, 0.3),
    "Power":   (0.25, 0.15, 0.6, 0.3),
    "VM":      (0.25, 0.20, 0.8, 0.4),
    "Motor":   (0.25, 0.20, 0.8, 0.4),
    "Bus":     (0.60, 0.30, 0.8, 0.4),
}
PLANE_NETS = ("GND",)         # In1.Cu plane: SMD pads get a stub and a via
ORDER = ["GND", "Bus", "VM", "Motor", "Power", "CAN", "USB", "Default"]
WIDE = ("Bus", "VM", "Motor", "Power")
# plane pads with no room for a via of their own: routed to the named pad's
# stub instead (same job, that pad goes first and takes the via)
JOIN = {"U1.7": "C14.2"}       # LQFP pin between +3.3V and HSE_IN; U7 below on B
# plane jobs routed with another class's rules: U1.7 is off the grid between
# two 0.5 mm-pitch pins, so a 0.3 mm GND track finds no start cell on it
JOB_CLASS = {"GND#C14.2": "Default"}

X0 = Y0 = 0.0
W = H = NC = 0


def setup_grid(board):
    global X0, Y0, W, H, NC
    bb = board.GetBoardEdgesBoundingBox()
    X0, Y0 = pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop())
    W = int(math.ceil(pcbnew.ToMM(bb.GetWidth()) / G)) + 1
    H = int(math.ceil(pcbnew.ToMM(bb.GetHeight()) / G)) + 1
    NC = W * H


def cxy(ix, iy):
    return X0 + ix * G, Y0 + iy * G


def mm(v):
    return pcbnew.FromMM(v)


# --------------------------------------------------------------- geometry

def seg_dist(x1, y1, x2, y2, X, Y):
    vx, vy = x2 - x1, y2 - y1
    l2 = vx * vx + vy * vy
    if l2 == 0:
        return np.hypot(X - x1, Y - y1)
    t = np.clip(((X - x1) * vx + (Y - y1) * vy) / l2, 0.0, 1.0)
    return np.hypot(X - x1 - t * vx, Y - y1 - t * vy)


class Prim:
    """A piece of copper, a hole or a keep-out. layers: bit i = LAYERS[i].
    clr: clearance its net asks of others; absclr overrides the pair rule."""
    __slots__ = ("seg", "r", "poly", "bbox", "layers", "net", "clr", "absclr")

    def __init__(self, layers, net, clr, absclr=None, seg=None, r=0.0, poly=None):
        self.layers, self.net, self.clr, self.absclr = layers, net, clr, absclr
        self.seg, self.r, self.poly = seg, r, poly
        if poly is not None:
            self.bbox = (poly[:, 0].min(), poly[:, 1].min(), poly[:, 0].max(), poly[:, 1].max())
        else:
            x1, y1, x2, y2 = seg
            self.bbox = (min(x1, x2) - r, min(y1, y2) - r, max(x1, x2) + r, max(y1, y2) + r)

    def dist(self, X, Y):
        if self.poly is None:
            return np.maximum(seg_dist(*self.seg, X, Y) - self.r, 0.0)
        P = self.poly
        d = np.full(np.shape(X), np.inf)
        inside = np.zeros(np.shape(X), bool)
        n = len(P)
        for i in range(n):
            x1, y1 = P[i]
            x2, y2 = P[(i + 1) % n]
            d = np.minimum(d, seg_dist(x1, y1, x2, y2, X, Y))
            if y1 != y2:
                inside ^= ((y1 > Y) != (y2 > Y)) & (X < (x2 - x1) * (Y - y1) / (y2 - y1) + x1)
        return np.where(inside, 0.0, d)


def window(prim, r):
    bx0, by0, bx1, by1 = prim.bbox
    ix0 = max(0, int(math.ceil((bx0 - r - X0) / G)))
    ix1 = min(W - 1, int(math.floor((bx1 + r - X0) / G)))
    iy0 = max(0, int(math.ceil((by0 - r - Y0) / G)))
    iy1 = min(H - 1, int(math.floor((by1 + r - Y0) / G)))
    if ix0 > ix1 or iy0 > iy1:
        return None
    X, Y = np.meshgrid(X0 + np.arange(ix0, ix1 + 1) * G, Y0 + np.arange(iy0, iy1 + 1) * G)
    return ix0, ix1, iy0, iy1, prim.dist(X, Y)


def raster(prim, r, arr, sign):
    w = window(prim, r)
    if w is None:
        return
    ix0, ix1, iy0, iy1, d = w
    arr[iy0:iy1 + 1, ix0:ix1 + 1] += sign * (d < r)


def inside_cells(prim):
    """Grid cells (iy*W+ix) whose centre lies in the copper."""
    w = window(prim, 0.0)
    if w is None:
        return []
    ix0, ix1, iy0, iy1, d = w
    iy, ix = np.nonzero(d <= 1e-9)
    return list(((iy + iy0) * W + ix + ix0).tolist())


def poly_points(ps):
    out = []
    for i in range(ps.OutlineCount()):
        line = ps.Outline(i)
        out.append(np.array([(pcbnew.ToMM(line.CPoint(j).x), pcbnew.ToMM(line.CPoint(j).y))
                             for j in range(line.PointCount())]))
    return out


def layer_mask(item):
    return sum(1 << i for i, L in enumerate(LAYERS) if item.IsOnLayer(L))


# ----------------------------------------------------------------- router

class Router:
    def __init__(self, board):
        self.board = board
        ns = board.GetDesignSettings().m_NetSettings
        self.cls = {}
        for name in board.GetNetsByName().keys():
            name = str(name)
            if name:
                c = ns.GetEffectiveNetClass(name).GetName()
                self.cls[name] = c if c in RC else "Default"
        shape = (NL, H, W)
        self.F = {k: np.zeros(shape, np.int16) for k in RC}     # fixed copper
        self.R = {k: np.zeros(shape, np.int16) for k in RC}     # routed copper
        self.FV = {k: np.zeros((H, W), np.int16) for k in RC}   # via clearance, fixed
        self.RV = {k: np.zeros((H, W), np.int16) for k in RC}   # via clearance, routed
        self.NV = {k: np.zeros((H, W), np.int16) for k in RC}   # no via, any net
        self.hist = np.zeros(NL * NC, np.int32)
        self.fixed = {}          # net -> [Prim]
        self.routed = {}         # net -> [(record, Prim)]
        self.pads = {}           # pad name -> (net, x, y, nodes, thru cells)
        self.netpads = {}        # net -> [pad names]
        self.base_tree = {}      # net -> (nodes, thru) present before routing
        self.tree = {}
        self.thru = {}
        self.todo = {}           # net -> pad names still to connect
        self.drop = set()        # nets that may end a connection in a via (planes)
        self.failed = []
        self._collect()

    # ------------------------------------------------------------ stamping

    def stamp(self, prim, sign, routed, only=None):
        T = self.R if routed else self.F
        V = self.RV if routed else self.FV
        for k in only or RC:
            w, c, vd, _ = RC[k]
            base = prim.absclr if prim.absclr is not None else max(c, prim.clr)
            for li in range(NL):
                if prim.layers >> li & 1:
                    raster(prim, w / 2 + base + MARGIN, T[k][li], sign)
            if prim.layers:
                raster(prim, vd / 2 + base + MARGIN, V[k], sign)

    def stamp_hole(self, prim, sign):
        """prim: the hole. No new via closer than the hole-to-hole rule."""
        for k, (_, _, _, dr) in RC.items():
            raster(prim, dr / 2 + HOLE_GAP + MARGIN, self.NV[k], sign)

    def add_fixed(self, prim):
        if prim.net:
            self.fixed.setdefault(prim.net, []).append(prim)
        self.stamp(prim, 1, False)

    def _collect(self):
        board = self.board
        allm = (1 << NL) - 1
        # board outline: band along the edge, everything outside blocked
        ps = pcbnew.SHAPE_POLY_SET()
        board.GetBoardPolygonOutlines(ps, False)
        outline = poly_points(ps)[0]
        n = len(outline)
        for i in range(n):
            a, b = outline[i], outline[(i + 1) % n]
            self.add_fixed(Prim(allm, None, 0, EDGE_CLR, seg=(a[0], a[1], b[0], b[1])))
        X, Y = np.meshgrid(X0 + np.arange(W) * G, Y0 + np.arange(H) * G)
        out = Prim(allm, None, 0, poly=outline).dist(X, Y) > 0
        for k, (w, c, vd, _) in RC.items():
            self.F[k][:, out] += 1
            self.NV[k][out] += 1
        # rule areas
        zones = list(board.Zones()) + [z for fp in board.GetFootprints() for z in fp.Zones()]
        for z in zones:
            if not z.GetIsRuleArea():
                continue
            m = layer_mask(z)
            for pts in poly_points(z.Outline()):
                prim = Prim(m, None, 0, 0.0, poly=pts)
                if z.GetDoNotAllowTracks():
                    self.stamp(prim, 1, False)
                if z.GetDoNotAllowVias():
                    for k, (_, _, vd, _) in RC.items():
                        raster(prim, vd / 2 + MARGIN, self.NV[k], 1)
        # pads
        for fp in board.GetFootprints():
            ref = fp.GetReference()
            for pad in fp.Pads():
                net = pad.GetNetname()
                if pad.HasHole():
                    hs = pad.GetEffectiveHoleShape()
                    s = hs.GetSeg()
                    hole = Prim(allm, None, 0, EDGE_CLR if pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH else None,
                                seg=(pcbnew.ToMM(s.A.x), pcbnew.ToMM(s.A.y), pcbnew.ToMM(s.B.x), pcbnew.ToMM(s.B.y)),
                                r=pcbnew.ToMM(hs.GetWidth()) / 2)
                    self.stamp_hole(hole, 1)
                    if pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                        self.add_fixed(hole)
                        continue
                m = layer_mask(pad)
                if not m:
                    continue
                L = pcbnew.F_Cu if pad.IsOnLayer(pcbnew.F_Cu) else pcbnew.B_Cu
                clr = RC[self.cls.get(net, "Default")][1]
                name, key = None, net or None
                if net and not net.startswith("unconnected-"):
                    name = f"{ref}.{pad.GetNumber()}"
                    while name in self.pads:
                        name += "'"
                    if net in PLANE_NETS and not pad.HasHole() and not any(
                            q.GetNetname() == net and q.GetAttribute() == pcbnew.PAD_ATTRIB_PTH
                            and q.GetEffectiveShape(L).Collide(pad.GetEffectiveShape(L), 0)
                            for q in fp.Pads()):
                        # an SMD pad of a plane net: its own job, a stub and a via
                        key = f"{net}#{JOIN.get(name, name)}"
                        self.cls[key] = JOB_CLASS.get(key, self.cls[net])
                prims = [Prim(m, key, clr, poly=pts)
                         for pts in poly_points(pad.GetEffectivePolygon(L, pcbnew.ERROR_OUTSIDE))]
                cells = []
                for prim in prims:
                    self.add_fixed(prim)
                    cells += inside_cells(prim)
                    if not pad.HasHole():          # no via in or touching an SMD pad
                        for k, (_, _, vd, _) in RC.items():
                            raster(prim, vd / 2 + 0.05, self.NV[k], 1)
                if name is None:
                    continue
                nodes = [li * NC + c for li in range(NL) if m >> li & 1 for c in cells]
                thru = set(cells) if pad.HasHole() else set()
                if not nodes:
                    sys.exit(f"pad {name} has no grid cell inside")
                p = pad.GetPosition()
                self.pads[name] = (key, pcbnew.ToMM(p.x), pcbnew.ToMM(p.y), nodes, thru)
                self.netpads.setdefault(key, []).append(name)
        # existing (fanout) tracks and vias: fixed copper, part of their net's tree
        for t in board.GetTracks():
            net = t.GetNetname()
            clr = RC[self.cls.get(net, "Default")][1]
            if t.GetClass() == "PCB_VIA":
                p = t.GetPosition()
                x, y = pcbnew.ToMM(p.x), pcbnew.ToMM(p.y)
                prim = Prim(allm, net, clr, seg=(x, y, x, y), r=pcbnew.ToMM(t.GetWidth(pcbnew.F_Cu)) / 2)
                self.stamp_hole(Prim(allm, None, 0, seg=(x, y, x, y), r=pcbnew.ToMM(t.GetDrillValue()) / 2), 1)
                cells = inside_cells(prim)
                nb, th = self.base_tree.setdefault(net, (set(), set()))
                nb.update(li * NC + c for li in range(NL) for c in cells)
                th.update(cells)
            else:
                li = LAYERS.index(t.GetLayer())
                a, b = t.GetStart(), t.GetEnd()
                prim = Prim(1 << li, net, clr, seg=(pcbnew.ToMM(a.x), pcbnew.ToMM(a.y),
                                                     pcbnew.ToMM(b.x), pcbnew.ToMM(b.y)),
                            r=pcbnew.ToMM(t.GetWidth()) / 2)
                nb, th = self.base_tree.setdefault(net, (set(), set()))
                nb.update(li * NC + c for c in inside_cells(prim))
            self.add_fixed(prim)

    # ---------------------------------------------------------------- nets

    def plan_nets(self):
        """Every net with two or more pads, plus one job per SMD pad of a
        plane net (that pad to a new via). The plane nets' through-hole
        pads and exposed pads with thermal vias reach the plane already."""
        nets = []
        for net, names in self.netpads.items():
            if "#" in net:
                self.drop.add(net)
                nets.append(net)
            elif net not in PLANE_NETS and len(names) > 1:
                nets.append(net)
        for net in nets:
            self.reset(net)

        def length(net):
            pts = [self.pads[n][1:3] for n in self.netpads[net]]
            xs, ys = [p[0] for p in pts], [p[1] for p in pts]
            return max(xs) - min(xs) + max(ys) - min(ys)
        nets.sort(key=lambda n: (ORDER.index(self.cls[n.split("#")[0]]), length(n)))
        return nets

    def reset(self, net):
        nb, th = self.base_tree.get(net, (set(), set()))
        self.tree[net], self.thru[net] = set(nb), set(th)
        if net in self.drop:
            first = net.split("#", 1)[1]    # the job's own pad, then the pads JOINed to it
            self.todo[net] = sorted(self.netpads[net], key=lambda n: n != first)
        else:
            names = self.netpads[net]
            self.tree[net].update(self.pads[names[0]][3])
            self.thru[net].update(self.pads[names[0]][4])
            self.todo[net] = list(names[1:])
        self.routed[net] = []

    def rip(self, net):
        for rec, prim in self.routed.get(net, []):
            self.stamp(prim, -1, True)
            if rec[0] == "v":
                self.stamp_hole(Prim(prim.layers, None, 0, seg=prim.seg, r=rec[4] / 2), -1)
        self.reset(net)

    # ------------------------------------------------------------------ A*

    def _own(self, net):
        """Copper the net may touch: its own; for a plane job, all copper of
        that plane net."""
        if "#" not in net:
            return self.fixed.get(net, []), [p for _, p in self.routed.get(net, [])]
        base = net.split("#")[0]
        keys = [n for n in self.fixed if n == base or n.startswith(base + "#")]
        keys += [n for n in self.routed if n.startswith(base + "#") and n not in keys]
        return ([p for n in keys for p in self.fixed.get(n, [])],
                [p for n in keys for _, p in self.routed.get(n, [])])

    def _masks(self, net, k, soft):
        own_f, own_r = self._own(net)
        for p in own_f:
            self.stamp(p, -1, False, only=(k,))
        for p in own_r:
            self.stamp(p, -1, True, only=(k,))
        F, R, FV, RV, NV = self.F[k], self.R[k], self.FV[k], self.RV[k], self.NV[k]
        fb = F > 0
        rb = R > 0
        vb = (FV > 0) | (NV > 0)
        rvb = RV > 0
        if soft:
            blk, sft, vblk, vsft = fb, rb, vb, rvb
        else:
            blk, sft, vblk, vsft = fb | rb, None, vb | rvb, None
        for p in own_f:
            self.stamp(p, 1, False, only=(k,))
        for p in own_r:
            self.stamp(p, 1, True, only=(k,))
        tob = lambda a: None if a is None else np.ascontiguousarray(a, np.uint8).tobytes()
        return tob(blk), tob(sft), tob(vblk), tob(vsft)

    def _astar(self, sources, targets, tx, ty, blk, vblk, thru, sft, vsft, drop):
        hist = self.hist.tolist()         # both modes: hard routes keep off fought-over cells too
        diag = [int(round(s * 1.4142)) for s in STEP]
        gs, prev, heap = {}, {}, []
        for s in sources:
            if blk[s]:
                continue
            iy, ix = divmod(s % NC, W)
            dx, dy = abs(ix - tx), abs(iy - ty)
            h = 0 if drop else 10 * max(dx, dy) + 4 * min(dx, dy)
            gs[s] = 0
            heap.append((h, 0, s))
        heapq.heapify(heap)
        pop, push = heapq.heappop, heapq.heappush
        pops = 0
        while heap:
            f, g, n = pop(heap)
            if g > gs[n]:
                continue
            if n == -1:
                path = [prev[-1]]
            elif n in targets:
                path = [n]
            else:
                path = None
            if path is not None:
                while path[-1] in prev:
                    path.append(prev[path[-1]])
                return path[::-1], n == -1
            pops += 1
            if pops > MAX_POPS:
                return None, False
            li, c = divmod(n, NC)
            iy, ix = divmod(c, W)
            base = li * NC
            cs, cd = STEP[li], diag[li]
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (-1, 1), (1, -1), (-1, -1)):
                nx, ny = ix + dx, iy + dy
                if nx < 0 or ny < 0 or nx >= W or ny >= H:
                    continue
                nn = base + ny * W + nx
                if blk[nn]:
                    continue
                ng = g + (cd if dx and dy else cs)
                ng += hist[nn]
                if sft is not None and sft[nn]:
                    ng += PEN
                if ng < gs.get(nn, INF):
                    gs[nn] = ng
                    prev[nn] = n
                    if drop:
                        h = 0
                    else:
                        ax, ay = abs(nx - tx), abs(ny - ty)
                        h = 10 * max(ax, ay) + 4 * min(ax, ay)
                    push(heap, (ng + h, ng, nn))
            via_ok = not vblk[c]
            vcost = VIA_COST + (PEN if (vsft is not None and vsft[c]) else 0)
            if drop and via_ok:
                ng = g + vcost
                if ng < gs.get(-1, INF):
                    gs[-1] = ng
                    prev[-1] = n
                    push(heap, (ng, ng, -1))
            for l2 in range(NL):
                if l2 == li:
                    continue
                nn = l2 * NC + c
                if blk[nn]:
                    continue
                if c in thru:
                    ng = g + 1
                elif via_ok:
                    ng = g + vcost
                else:
                    continue
                ng += hist[nn]
                if sft is not None and sft[nn]:
                    ng += PEN
                if ng < gs.get(nn, INF):
                    gs[nn] = ng
                    prev[nn] = n
                    if drop:
                        h = 0
                    else:
                        ax, ay = abs(ix - tx), abs(iy - ty)
                        h = 10 * max(ax, ay) + 4 * min(ax, ay)
                    push(heap, (ng + h, ng, nn))
        return None, False

    # ----------------------------------------------------------- smoothing

    @staticmethod
    def _line(a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        n = max(abs(dx), abs(dy))
        if n == 0:
            return [a]
        if dx and dy and abs(dx) != abs(dy):
            return None
        sx, sy = (dx > 0) - (dx < 0), (dy > 0) - (dy < 0)
        return [(a[0] + sx * i, a[1] + sy * i) for i in range(n + 1)]

    def _free(self, blk, base, a, b):
        return all(not blk[base + iy * W + ix] for ix, iy in self._line(a, b))

    def _shortcut(self, blk, base, a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        if dx == 0 or dy == 0 or abs(dx) == abs(dy):
            return [] if self._free(blk, base, a, b) else None
        d = min(abs(dx), abs(dy))
        sx, sy = (dx > 0) - (dx < 0), (dy > 0) - (dy < 0)
        for corner in ((b[0] - sx * d, b[1] - sy * d), (a[0] + sx * d, a[1] + sy * d)):
            if self._free(blk, base, a, corner) and self._free(blk, base, corner, b):
                return [corner]
        return None

    def _smooth(self, blk, base, pts, look=200):
        out = [pts[0]]
        i, n = 0, len(pts)
        while i < n - 1:
            j = min(n - 1, i + look)
            corner = []
            while j > i + 1:
                corner = self._shortcut(blk, base, pts[i], pts[j])
                if corner is not None:
                    break
                j -= 1
            else:
                corner = []
            out.extend(corner)
            out.append(pts[j])
            i = j
        res = [out[0]]
        for p in out[1:]:
            if len(res) >= 2:
                a, b = res[-2], res[-1]
                if (b[0] - a[0]) * (p[1] - b[1]) == (b[1] - a[1]) * (p[0] - b[0]) \
                        and (b[0] - a[0]) * (p[0] - b[0]) >= 0 and (b[1] - a[1]) * (p[1] - b[1]) >= 0:
                    res[-1] = p
                    continue
            if p != res[-1]:
                res.append(p)
        return res

    # ------------------------------------------------------------- routing

    def _victims(self, net, k, path, vias):
        w, c, vd, _ = RC[k]
        out = set()
        checks = [(n // NC, n % NC, w / 2) for n in path] + [(None, cc, vd / 2) for cc in vias]
        base = net.split("#")[0]
        for other, recs in self.routed.items():
            if other == net or not recs or ("#" in net and other.startswith(base + "#")):
                continue
            for li, cc, half in checks:
                iy, ix = divmod(cc, W)
                x, y = cxy(ix, iy)
                hit = False
                for _, p in recs:
                    if li is not None and not p.layers >> li & 1:
                        continue
                    r = half + max(c, p.clr) + MARGIN
                    bx0, by0, bx1, by1 = p.bbox
                    if x < bx0 - r or x > bx1 + r or y < by0 - r or y > by1 + r:
                        continue
                    if float(p.dist(np.array(x), np.array(y))) < r:
                        hit = True
                        break
                if hit:
                    out.add(other)
                    break
        return out

    def _commit(self, net, k, path, end_via, blk):
        w, c, vd, dr = RC[k]
        tree, thru = self.tree[net], self.thru[net]
        runs, cur = [], [path[0]]
        for n in path[1:]:
            if n // NC != cur[-1] // NC:
                runs.append(cur)
                cur = [n]
            else:
                cur.append(n)
        runs.append(cur)
        vias = []
        for i, run in enumerate(runs):
            li = run[0] // NC
            base = li * NC
            pts = [((n % NC) % W, (n % NC) // W) for n in run]
            pts = self._smooth(blk, base, pts) if len(pts) > 1 else pts
            for a, b in zip(pts, pts[1:]):
                xa, ya = cxy(*a)
                xb, yb = cxy(*b)
                rec = ("t", xa, ya, xb, yb, li, w)
                prim = Prim(1 << li, net, c, seg=(xa, ya, xb, yb), r=w / 2)
                self.routed[net].append((rec, prim))
                self.stamp(prim, 1, True)
                tree.update(base + cc for cc in inside_cells(prim))
            tree.add(base + pts[0][1] * W + pts[0][0])
            if i:
                vias.append(pts[0][1] * W + pts[0][0])
        if end_via:
            vias.append(path[-1] % NC)
        for cc in vias:
            if cc in thru:
                continue
            x, y = cxy(cc % W, cc // W)
            rec = ("v", x, y, vd, dr)
            prim = Prim((1 << NL) - 1, net, c, seg=(x, y, x, y), r=vd / 2)
            self.routed[net].append((rec, prim))
            self.stamp(prim, 1, True)
            self.stamp_hole(Prim(prim.layers, None, 0, seg=(x, y, x, y), r=dr / 2), 1)
            cells = inside_cells(prim)
            thru.update(cells)
            tree.update(li * NC + q for li in range(NL) for q in cells)

    def route_net(self, net, soft):
        """Connects the net's open pads. Returns (ok, ripped nets)."""
        k = self.cls[net]
        ripped = set()
        while self.todo[net]:
            todo = self.todo[net]
            tree = self.tree[net]
            if net in self.drop:
                name = todo[0]
                plane = set()
                for n in self.netpads.get(net.split("#")[0], []):
                    plane.update(self.pads[n][3])   # through-hole / thermal-via pads of the plane net
                sources, targets = self.pads[name][3], set(tree) | plane
                tx, ty = 0, 0
            else:
                tp = [self.pads[n][1:3] for n in self.netpads[net] if n not in todo]
                name = min(todo, key=lambda n: min(math.dist(self.pads[n][1:3], q) for q in tp))
                sources, targets = list(tree), set(self.pads[name][3])
                x, y = self.pads[name][1:3]
                tx, ty = int(round((x - X0) / G)), int(round((y - Y0) / G))
            thru = self.thru[net] | self.pads[name][4]
            blk, sft, vblk, vsft = self._masks(net, k, soft)
            path, end_via = self._astar(sources, targets, tx, ty, blk, vblk, thru, sft, vsft,
                                        net in self.drop)
            if path is None:
                return False, ripped
            if soft:
                layer_change = [path[i] % NC for i in range(1, len(path))
                                if path[i] // NC != path[i - 1] // NC and path[i] % NC not in thru]
                if end_via:
                    layer_change.append(path[-1] % NC)
                contested = [n for n in path if sft[n]]
                vias = [cc for cc in layer_change if vsft[cc]]
                victims = self._victims(net, k, contested, vias)
                for n in contested:
                    self.hist[n] += HIST
                for v in victims:
                    self.rip(v)
                ripped |= victims
                blk, _, _, _ = self._masks(net, k, False)
            self.thru[net] |= self.pads[name][4]
            self._commit(net, k, path, end_via, blk)
            tree.update(self.pads[name][3])
            todo.remove(name)
        return True, ripped

    def run(self, nets):
        t0 = time.time()
        queue = deque(nets)
        rounds = 0
        while queue and rounds < MAX_ROUNDS:
            net = queue.popleft()
            if not self.todo[net]:
                continue
            rounds += 1
            if rounds % 100 == 0:
                print(f"router: round {rounds}, {time.time() - t0:.0f} s, queue {len(queue) + 1}")
            ok, _ = self.route_net(net, False)
            if ok:
                continue
            ok, ripped = self.route_net(net, True)
            if not ok:
                self.failed.append(net)
                print(f"  FAILED {net} (no path even through other nets)")
                continue
            print(f"  {net}: ripped {' '.join(sorted(ripped))}")
            for v in ripped:
                if v not in queue:
                    queue.append(v)
        left = [n for n in nets if self.todo[n]]
        print(f"router: {rounds} net routes, {time.time() - t0:.0f} s, open nets: {left}")
        return left

    # --------------------------------------------------------------- write

    def write(self, board):
        n_t = n_v = 0
        for net, recs in self.routed.items():
            ni = board.FindNet(net.split("#")[0])
            k = self.cls[net]
            for rec, _ in recs:
                if rec[0] == "v":
                    _, x, y, vd, dr = rec
                    v = pcbnew.PCB_VIA(board)
                    v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                    v.SetWidth(mm(vd))
                    v.SetDrill(mm(dr))
                    v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
                    v.SetNet(ni)
                    board.Add(v)
                    n_v += 1
                    continue
                _, xa, ya, xb, yb, li, w = rec
                pieces = 1
                if k in WIDE:
                    pieces = max(1, int(math.ceil(math.hypot(xb - xa, yb - ya) / SPLIT)))
                for i in range(pieces):
                    t = pcbnew.PCB_TRACK(board)
                    t.SetStart(pcbnew.VECTOR2I(mm(xa + (xb - xa) * i / pieces), mm(ya + (yb - ya) * i / pieces)))
                    t.SetEnd(pcbnew.VECTOR2I(mm(xa + (xb - xa) * (i + 1) / pieces),
                                             mm(ya + (yb - ya) * (i + 1) / pieces)))
                    t.SetWidth(mm(w))
                    t.SetLayer(LAYERS[li])
                    t.SetNet(ni)
                    board.Add(t)
                    n_t += 1
        return n_t, n_v


def summary(path):
    rep = route_pcb.drc(path)
    errs = {}
    for v in rep["violations"]:
        if v["severity"] == "error":
            errs[v["type"]] = errs.get(v["type"], 0) + 1
    return errs, len(rep["unconnected_items"])


def main():
    path = Path(sys.argv[sys.argv.index("--board") + 1]) if "--board" in sys.argv else BOARD
    board = pcbnew.LoadBoard(str(path))
    for t in list(board.GetTracks()):
        board.Delete(t)
    setup_grid(board)
    r = Router(board)
    nets = r.plan_nets()
    print(f"routing {len(nets)} nets on a {W}x{H}x{NL} grid")
    left = r.run(nets)
    n_t, n_v = r.write(board)
    print(f"wrote {n_t} track pieces, {n_v} vias")
    board.Save(str(path))
    board = pcbnew.LoadBoard(str(path))
    segs = route_pcb.widen(board, path)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(str(path))
    hist = {}
    for t, ws, i in segs.values():
        hist[ws[i[0]]] = hist.get(ws[i[0]], 0) + 1
    print("widened pieces by width:", dict(sorted(hist.items())))
    errs, unc = summary(path)
    print(f"DRC: errors {errs or 0}, unconnected {unc}")
    if left:
        sys.exit("open nets: " + " ".join(left))


if __name__ == "__main__":
    main()
