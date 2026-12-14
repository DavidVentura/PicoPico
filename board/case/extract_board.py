"""Dump the board features the case is built around to board.json.

Runs under KiCad's own python (pcbnew is not pip-installable), so it is kept separate from case.py:
    python3 extract_board.py ../picopico/picopico.kicad_pcb board.json
"""
import json
import sys

import pcbnew


def bbox_mm(box):
    return {
        "x0": pcbnew.ToMM(box.GetLeft()),
        "y0": pcbnew.ToMM(box.GetTop()),
        "x1": pcbnew.ToMM(box.GetRight()),
        "y1": pcbnew.ToMM(box.GetBottom()),
    }


# pcbnew's layer names are user-facing ("F.Silkscreen"), so match on layer ids
LAYERS = {
    "SilkS": (pcbnew.F_SilkS, pcbnew.B_SilkS),
    "Fab": (pcbnew.F_Fab, pcbnew.B_Fab),
    "CrtYd": (pcbnew.F_CrtYd, pcbnew.B_CrtYd),
}


def side_layer(footprint, layer_kind):
    front, back = LAYERS[layer_kind]
    return back if footprint.IsFlipped() else front


def shapes_on(footprint, layer_kind):
    layer = side_layer(footprint, layer_kind)
    return [g for g in footprint.GraphicalItems() if g.GetLayer() == layer and g.GetClass() not in ("PCB_TEXT", "FP_TEXT")]


def layer_bbox(footprint, layer_kind):
    """Union bbox of a footprint's graphics on its side's layer, in board coordinates."""
    items = shapes_on(footprint, layer_kind)
    if not items:
        raise SystemExit(f"{footprint.GetReference()}: no graphics on {layer_kind}")
    box = items[0].GetBoundingBox()
    for item in items[1:]:
        box.Merge(item.GetBoundingBox())
    return bbox_mm(box)


# courtyard corners come back from KiCad's polygon builder a few nm off; snap before deciding what's axis-aligned
SNAP_MM = 0.005


def rectilinear_boxes(points):
    """Split an outline made only of horizontal and vertical edges into boxes: cut it into horizontal slabs at every
    vertex y, take the inside x intervals of each slab, and stack slabs with the same interval back together."""
    edges = list(zip(points, points[1:] + points[:1]))
    verticals = [(a[0], min(a[1], b[1]), max(a[1], b[1])) for a, b in edges if a[0] == b[0] and a[1] != b[1]]
    ys = sorted({p[1] for p in points})
    boxes = []
    open_boxes = {}
    for y0, y1 in zip(ys, ys[1:]):
        mid = (y0 + y1) / 2
        xs = sorted(x for x, lo, hi in verticals if lo < mid < hi)
        intervals = set(zip(xs[0::2], xs[1::2]))
        for interval in set(open_boxes) - intervals:
            start = open_boxes.pop(interval)
            boxes.append({"x0": interval[0], "y0": start, "x1": interval[1], "y1": y0})
        for interval in intervals - set(open_boxes):
            open_boxes[interval] = y0
    for interval, start in open_boxes.items():
        boxes.append({"x0": interval[0], "y0": start, "x1": interval[1], "y1": ys[-1]})
    return boxes


def courtyard_boxes(footprint, layer):
    """The footprint's courtyard on one layer as boxes, in board coordinates. Each closed outline made of horizontal and
    vertical edges is split into the boxes that tile it, so an L or T shaped part doesn't claim the empty corner beside
    it; anything curved (a round body) becomes its bounding box."""
    drawn = [g for g in footprint.GraphicalItems() if g.GetLayer() == layer and g.GetClass() not in ("PCB_TEXT", "FP_TEXT")]
    footprint.BuildCourtyardCaches()
    poly = footprint.GetCourtyard(layer)
    if drawn and poly.OutlineCount() == 0:
        raise SystemExit(f"{footprint.GetReference()}: courtyard on {pcbnew.LayerName(layer)} isn't a closed outline")
    boxes = []
    for i in range(poly.OutlineCount()):
        chain = poly.Outline(i)
        snapped = [(round(pcbnew.ToMM(p.x) / SNAP_MM) * SNAP_MM, round(pcbnew.ToMM(p.y) / SNAP_MM) * SNAP_MM)
                   for p in (chain.CPoint(j) for j in range(chain.PointCount()))]
        points = [p for k, p in enumerate(snapped) if p != snapped[k - 1]]
        rectilinear = all(a[0] == b[0] or a[1] == b[1] for a, b in zip(points, points[1:] + points[:1]))
        if rectilinear:
            boxes += rectilinear_boxes(points)
        else:
            xs, ys = [p[0] for p in points], [p[1] for p in points]
            boxes.append({"x0": min(xs), "y0": min(ys), "x1": max(xs), "y1": max(ys)})
    return boxes


def circle_on(footprint, layer_kind):
    circles = [g for g in shapes_on(footprint, layer_kind) if g.GetShapeStr() == "Circle"]
    if len(circles) != 1:
        raise SystemExit(f"{footprint.GetReference()}: expected one circle on {layer_kind}, found {len(circles)}")
    center = circles[0].GetCenter()
    return {"x": pcbnew.ToMM(center.x), "y": pcbnew.ToMM(center.y), "r": pcbnew.ToMM(circles[0].GetRadius())}


def main(pcb_path, out_path):
    board = pcbnew.LoadBoard(pcb_path)
    footprints = {f.GetReference(): f for f in board.GetFootprints()}

    edge_arcs = [d for d in board.GetDrawings() if d.GetLayerName() == "Edge.Cuts" and d.GetShapeStr() == "Arc"]
    outline = bbox_mm(board.GetBoardEdgesBoundingBox())
    outline["corner_radius"] = min(pcbnew.ToMM(a.GetRadius()) for a in edge_arcs)

    holes = [
        {"ref": ref, "x": pcbnew.ToMM(f.GetPosition().x), "y": pcbnew.ToMM(f.GetPosition().y)}
        for ref, f in sorted(footprints.items())
        if f.GetFPIDAsString().startswith("MountingHole:")
    ]

    switch_refs = [ref for ref, f in footprints.items() if "evqq2" in f.GetFPIDAsString() or "B3U" in f.GetFPIDAsString()]
    switches = []
    for ref in sorted(switch_refs):
        body = layer_bbox(footprints[ref], "Fab")
        switches.append({
            "ref": ref,
            "kind": "evqq2" if "evqq2" in footprints[ref].GetFPIDAsString() else "b3u",
            "x": (body["x0"] + body["x1"]) / 2,
            "y": (body["y0"] + body["y1"]) / 2,
        })

    # the RF module's courtyard includes the antenna clearance; the case only cares about the module body
    body_only = {"U1"}
    # a footprint can reach both sides (the display: glass on the front, ZIF and tail path on the back)
    keepouts = [
        {"ref": ref, "footprint": f.GetFPIDAsString(), "side": side, **box}
        for ref, f in sorted(footprints.items())
        for side, box in (
            [("back" if f.IsFlipped() else "front", layer_bbox(f, "Fab"))] if ref in body_only
            else [("front", b) for b in courtyard_boxes(f, pcbnew.F_CrtYd)] + [("back", b) for b in courtyard_boxes(f, pcbnew.B_CrtYd)]
        )
    ]
    battery_zones = [z for z in board.Zones() if z.GetIsRuleArea() and z.GetZoneName() == "battery"]
    if len(battery_zones) != 1:
        raise SystemExit(f"expected one rule area named 'battery', found {len(battery_zones)}")
    battery_connector = footprints["BT1"].GetPosition()
    # the touch footprint's Fab carries the glass outline and, much narrower, the tail's folded end
    touch_fab = shapes_on(footprints["J5"], "Fab")
    touch_glass = [g for g in touch_fab if pcbnew.ToMM(g.GetBoundingBox().GetWidth()) > 20]
    touch_tail = [g for g in touch_fab if pcbnew.ToMM(g.GetBoundingBox().GetWidth()) < 10]
    if len(touch_glass) != 1 or len(touch_tail) != 1:
        raise SystemExit(f"J5: expected one glass and one tail outline on Fab, found {len(touch_glass)} and {len(touch_tail)}")

    sweep, = [g for g in footprints["SW1"].GraphicalItems() if g.GetLayer() == pcbnew.Dwgs_User]
    features = {
        "outline": outline,
        "holes": holes,
        "switches": switches,
        "display_silk": layer_bbox(footprints["J2"], "SilkS"),
        "display_rotation": footprints["J2"].GetOrientationDegrees(),
        "touch": bbox_mm(touch_glass[0].GetBoundingBox()),
        "touch_tail": bbox_mm(touch_tail[0].GetBoundingBox()),
        "speaker": circle_on(footprints["SPK1"], "Fab"),
        "usb": layer_bbox(footprints["J3"], "CrtYd"),
        "power_knob": bbox_mm(sweep.GetBoundingBox()),
        "battery": bbox_mm(battery_zones[0].GetBoundingBox()),
        "battery_connector": {"x": pcbnew.ToMM(battery_connector.x), "y": pcbnew.ToMM(battery_connector.y)},
        "keepouts": keepouts,
    }
    with open(out_path, "w") as f:
        json.dump(features, f, indent=1)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
