#!/usr/bin/env python3
"""Tidies the silkscreen of motor-node.kicad_pcb.

Run with KiCad's Python, KiCad closed, from motor-node/hardware:

    python3 tools/silk_pcb.py

- Footprint silk lines that run off the board or closer than EDGE to the
  outline are deleted (the bus, USB and AUX connectors hang over the edge
  by design).
- Each reference is set to a small font and moved to the first spot around
  its part where it overlaps no pad, no other silk and stays on the board.
  References that fit nowhere are hidden; they remain on the Fab layer and
  in the assembly drawing.
Values are kept on the Fab layers only. Safe to re-run: it only touches
silkscreen items.
"""
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "motor-node.kicad_pcb"

TEXT = 0.8            # mm, reference height (board minimum)
STROKE = 0.12
EDGE = 0.3            # mm kept between silk and the board edge
PAD_GAP = 0.15        # mm kept between silk and pads
SILK_GAP = 0.1        # mm kept between two silk items


def mm(v):
    return pcbnew.FromMM(v)


def grow(box, d):
    b = pcbnew.BOX2I(box.GetPosition(), box.GetSize())
    b.Inflate(mm(d))
    return b


def main():
    board = pcbnew.LoadBoard(str(BOARD))
    edge = board.GetBoardEdgesBoundingBox()
    inner = grow(edge, -EDGE)
    r_corner = mm(3.0)

    def on_board(box):
        if not (inner.Contains(box.GetOrigin()) and inner.Contains(box.GetEnd())):
            return False
        # rounded corners: keep out of the corner squares' outer part
        for cx in (edge.GetLeft() + r_corner, edge.GetRight() - r_corner):
            for cy in (edge.GetTop() + r_corner, edge.GetBottom() - r_corner):
                for px in (box.GetLeft(), box.GetRight()):
                    for py in (box.GetTop(), box.GetBottom()):
                        outside_x = (px < cx) == (cx < edge.GetCenter().x)
                        outside_y = (py < cy) == (cy < edge.GetCenter().y)
                        if outside_x and outside_y and \
                                ((px - cx) ** 2 + (py - cy) ** 2) ** 0.5 > r_corner - mm(EDGE):
                            return False
        return True

    silk = {pcbnew.F_SilkS: [], pcbnew.B_SilkS: []}
    pads = {pcbnew.F_SilkS: [], pcbnew.B_SilkS: []}
    removed = 0
    for fp in board.GetFootprints():
        for g in list(fp.GraphicalItems()):
            if g.GetLayer() in silk and g.GetClass() != "PCB_TEXT":
                if not on_board(g.GetBoundingBox()):
                    fp.Remove(g)
                    removed += 1
                else:
                    silk[g.GetLayer()].append((fp.GetReference(), g.GetBoundingBox()))
        for p in fp.Pads():
            for layer, cu in ((pcbnew.F_SilkS, pcbnew.F_Cu), (pcbnew.B_SilkS, pcbnew.B_Cu)):
                if p.IsOnLayer(cu) or p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH):
                    pads[layer].append(grow(p.GetBoundingBox(), PAD_GAP))
        fp.Value().SetVisible(False)

    placed, hidden = 0, []
    # big parts first: they have the fewest options
    fps = sorted(board.GetFootprints(),
                 key=lambda f: -f.GetCourtyard(pcbnew.F_CrtYd if not f.IsFlipped()
                                               else pcbnew.B_CrtYd).BBox().GetArea())
    for fp in fps:
        ref = fp.Reference()
        layer = pcbnew.B_SilkS if fp.IsFlipped() else pcbnew.F_SilkS
        ref.SetLayer(layer)
        ref.SetTextSize(pcbnew.VECTOR2I(mm(TEXT), mm(TEXT)))
        ref.SetTextThickness(mm(STROKE))
        ref.SetKeepUpright(True)
        cy = fp.GetCourtyard(pcbnew.B_CrtYd if fp.IsFlipped() else pcbnew.F_CrtYd).BBox()
        if cy.GetWidth() == 0:
            cy = fp.GetBoundingBox(False)
        c = cy.GetCenter()
        hw, hh = cy.GetWidth() // 2, cy.GetHeight() // 2
        off = mm(TEXT / 2 + 0.15)
        candidates = []
        for ang in (0, 90):
            candidates += [
                (pcbnew.VECTOR2I(c.x, c.y - hh - off), ang),
                (pcbnew.VECTOR2I(c.x, c.y + hh + off), ang),
                (pcbnew.VECTOR2I(c.x - hw - off, c.y), ang),
                (pcbnew.VECTOR2I(c.x + hw + off, c.y), ang),
                (pcbnew.VECTOR2I(c.x, c.y), ang),
            ]
        ok = False
        for pos, ang in candidates:
            ref.SetVisible(True)
            ref.SetTextAngleDegrees(ang)
            ref.SetPosition(pos)
            box = ref.GetBoundingBox()
            if not on_board(box):
                continue
            g = grow(box, SILK_GAP)
            if any(g.Intersects(b) for b in pads[layer]):
                continue
            if any(g.Intersects(b) for r, b in silk[layer]):
                continue
            ok = True
            break
        if ok:
            silk[layer].append((fp.GetReference(), ref.GetBoundingBox()))
            placed += 1
        else:
            ref.SetVisible(False)
            hidden.append(fp.GetReference())
    board.Save(str(BOARD))
    print(f"silk: {removed} off-board lines removed, {placed} references placed, "
          f"{len(hidden)} hidden: {' '.join(sorted(hidden))}")


if __name__ == "__main__":
    main()
