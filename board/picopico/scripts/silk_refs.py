"""Move reference labels that sit on pads, on other silkscreen or too near the board edge to the nearest free spot
beside their part. Labels that are already clear stay where they are.

    python3 scripts/silk_refs.py picopico.kicad_pcb [--save]
"""
import math
import sys
from itertools import product
from typing import NamedTuple

import pcbnew

# keep labels this far from the board edge, pads and other silkscreen
EDGE_CLEARANCE = 0.3
PAD_CLEARANCE = 0.15
SILK_CLEARANCE = 0.1
# how far from the part's courtyard to look, and in what steps
SLIDE = [0.0, -0.5, 0.5, -1.0, 1.0, -1.5, 1.5, -2.0, 2.0, -2.5, 2.5, -3.0, 3.0, -4.0, 4.0]
GAPS = [0.1, 0.4, 0.8, 1.5]
# the usual label height first, then the board setup's minimum where it doesn't fit
TEXT_SIZES = [(1.0, 0.15), (0.8, 0.12)]


class Box(NamedTuple):
    x0: float
    y0: float
    x1: float
    y1: float

    def grow(self, d: float) -> "Box":
        return Box(self.x0 - d, self.y0 - d, self.x1 + d, self.y1 + d)

    def overlaps(self, o: "Box") -> bool:
        return self.x0 < o.x1 and o.x0 < self.x1 and self.y0 < o.y1 and o.y0 < self.y1


def box_of(bb: pcbnew.BOX2I) -> Box:
    return Box(*(pcbnew.ToMM(v) for v in (bb.GetLeft(), bb.GetTop(), bb.GetRight(), bb.GetBottom())))


def ink(text) -> Box:
    """The label's strokes; its bounding box adds line spacing around them."""
    return box_of(text.GetEffectiveTextShape().BBox())


def segment_boxes(a, b, width):
    return [Box(min(a[0], b[0]), min(a[1], b[1]), max(a[0], b[0]), max(a[1], b[1])).grow(width / 2)]


class Ring(NamedTuple):
    cx: float
    cy: float
    r: float
    w: float

    def overlaps(self, o: Box) -> bool:
        near = math.hypot(max(o.x0 - self.cx, 0, self.cx - o.x1), max(o.y0 - self.cy, 0, self.cy - o.y1))
        far = max(math.hypot(x - self.cx, y - self.cy) for x, y in product((o.x0, o.x1), (o.y0, o.y1)))
        return near <= self.r + self.w / 2 and far >= self.r - self.w / 2


def silk_obstacles(g):
    """The inked parts of a silkscreen shape: an outline's interior is free for a label, only its strokes are not."""
    mm = lambda v: (pcbnew.ToMM(v.x), pcbnew.ToMM(v.y))
    w = pcbnew.ToMM(g.GetWidth())
    shape = g.GetShapeStr()
    if shape == "Line":
        return segment_boxes(mm(g.GetStart()), mm(g.GetEnd()), w)
    if shape == "Rect" and not g.IsFilled():
        corners = [mm(c) for c in g.GetRectCorners()]
        return [b for a, c in zip(corners, corners[1:] + corners[:1]) for b in segment_boxes(a, c, w)]
    if shape == "Circle" and not g.IsFilled():
        c = mm(g.GetCenter())
        return [Ring(c[0], c[1], pcbnew.ToMM(g.GetRadius()), w)]
    return [box_of(g.GetBoundingBox())]


def hits(box: Box, obstacles) -> bool:
    return any(o.overlaps(box) if isinstance(o, Ring) else o.overlaps(box) for o in obstacles)


class Side(NamedTuple):
    silk: int
    mask: int
    courtyard: int


FRONT = Side(pcbnew.F_SilkS, pcbnew.F_Mask, pcbnew.F_CrtYd)
BACK = Side(pcbnew.B_SilkS, pcbnew.B_Mask, pcbnew.B_CrtYd)


def main(path: str, save: bool):
    board = pcbnew.LoadBoard(path)
    edge = box_of(board.GetBoardEdgesBoundingBox()).grow(-EDGE_CLEARANCE)
    footprints = sorted(board.GetFootprints(), key=lambda f: f.GetReference())
    # mounting holes don't need a label, and theirs sit on the board's corner radius
    for f in footprints:
        if f.GetFPIDAsString().startswith("MountingHole:"):
            f.Reference().SetVisible(False)
    labelled = [f for f in footprints if f.Reference().IsVisible() and f.Reference().GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS)]

    def side_of(f):
        return BACK if f.IsFlipped() else FRONT

    def fixed_obstacles(side):
        pads = [box_of(p.GetBoundingBox()).grow(PAD_CLEARANCE) for f in footprints for p in f.Pads() if p.IsOnLayer(side.mask)]
        silk = [o for f in footprints for g in f.GraphicalItems()
                if g.GetLayer() == side.silk and g.GetClass() not in ("FP_TEXT", "PCB_TEXT") for o in silk_obstacles(g)]
        silk += [o for d in board.GetDrawings() if d.GetLayer() == side.silk and d.GetClass() != "PCB_TEXT" for o in silk_obstacles(d)]
        return pads + [o.grow(SILK_CLEARANCE) if isinstance(o, Box) else o._replace(w=o.w + 2 * SILK_CLEARANCE) for o in silk]

    fixed = {FRONT: fixed_obstacles(FRONT), BACK: fixed_obstacles(BACK)}
    texts = {f.GetReference(): ink(f.Reference()) for f in labelled}

    def clear(ref, side, box):
        others = [b.grow(SILK_CLEARANCE) for r, b in texts.items() if r != ref and side_of(by_ref[r]) == side]
        inside = edge.x0 <= box.x0 and box.x1 <= edge.x1 and edge.y0 <= box.y0 and box.y1 <= edge.y1
        return inside and not hits(box, fixed[side]) and not hits(box, others)

    by_ref = {f.GetReference(): f for f in labelled}
    moved, stuck = [], []
    for f in labelled:
        ref, side, text = f.GetReference(), side_of(f), f.Reference()
        if clear(ref, side, texts[ref]):
            continue
        crt = f.GetCourtyard(side.courtyard)
        around = box_of(crt.BBox()) if crt.OutlineCount() else box_of(f.GetBoundingBox(False, False))
        cx, cy = (around.x0 + around.x1) / 2, (around.y0 + around.y1) / 2
        best = None
        for (size, thickness), gap, slide, absolute in product(TEXT_SIZES, GAPS, SLIDE, (0, 90)):
            text.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(size), pcbnew.FromMM(size)))
            text.SetTextThickness(pcbnew.FromMM(thickness))
            text.SetTextAngle(pcbnew.EDA_ANGLE(absolute - f.GetOrientationDegrees(), pcbnew.DEGREES_T))
            stroke = ink(text)
            w, h = stroke.x1 - stroke.x0, stroke.y1 - stroke.y0
            spots = [(cx + slide, around.y0 - gap - h / 2), (cx + slide, around.y1 + gap + h / 2),
                     (around.x0 - gap - w / 2, cy + slide), (around.x1 + gap + w / 2, cy + slide)]
            for x, y in spots:
                text.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y)))
                if clear(ref, side, ink(text)):
                    best = (size, thickness, absolute, x, y)
                    break
            if best:
                break
        if best is None:
            stuck.append(ref)
            continue
        size, thickness, absolute, x, y = best
        text.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(size), pcbnew.FromMM(size)))
        text.SetTextThickness(pcbnew.FromMM(thickness))
        text.SetTextAngle(pcbnew.EDA_ANGLE(absolute - f.GetOrientationDegrees(), pcbnew.DEGREES_T))
        text.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y)))
        text.SetLocalCoord()
        texts[ref] = ink(text)
        moved.append(ref)
    print("moved:", " ".join(moved) or "none")
    if stuck:
        print("no free spot:", " ".join(stuck))
    if save:
        board.Save(path)
        print("saved")


if __name__ == "__main__":
    main(sys.argv[1], "--save" in sys.argv[2:])
