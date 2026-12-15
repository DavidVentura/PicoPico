#!/usr/bin/python3
import argparse
import heapq
import math
import re
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

import pcbnew as pcb
from PIL import Image, ImageDraw

LAYERS = (pcb.F_Cu, pcb.B_Cu)
TARGETS = {
    "Buck VIN.4": "U3.4", "Buck L out": "L1.2", "ESP.2 3V3": "U1.2",
    "ESP bulk": "U1.2", "Chg VCC.4": "U5.4", "Chg BAT.5": "U5.5",
    "Amp bulk": "U4.6", "Amp VDD.6": "U4.6", "RTC VDD.8": "U6.8",
    "RP bulk": "U101.44", "Flash.8": "U102.8", "LCD.5 bulk": "J101.5",
    "LCD.5": "J101.5", "Touch.39": "J101.39", "BL VIN.1": "U103.1",
    "BL diode K": "D101.1",
}
RETURNS = {"L1": "U3", "D101": "U103"}


def pad_gaps(board, limit, chips):
    pads = defaultdict(list)
    for pad in board.GetPads():
        if pad.GetAttribute() == pcb.PAD_ATTRIB_NPTH:
            continue
        for layer in LAYERS:
            if pad.IsOnLayer(layer):
                pads[layer].append((pad.GetParentFootprint().GetReference(), pad.GetNumber(),
                                    pad.GetEffectiveShape(layer), pad.GetBoundingBox()))
    gaps = {}
    for layer, items in pads.items():
        for ref, pin, shape, box in items:
            if ref not in chips:
                continue
            box.Inflate(pcb.FromMM(limit))
            for other, number, neighbor, bounds in items:
                if ref == other or not box.Intersects(bounds):
                    continue
                gap = pcb.ToMM(shape.GetClearance(neighbor))
                key = (ref, other)
                if gap < limit and (key not in gaps or gap < gaps[key][0]):
                    gaps[key] = gap, pin, number, board.GetLayerName(layer)
    return gaps


@dataclass(frozen=True)
class Grid:
    width: int
    height: int
    scale: int
    left: int
    top: int

    def xy(self, point):
        return (round(pcb.ToMM(point.x) * self.scale) - self.left,
                round(pcb.ToMM(point.y) * self.scale) - self.top)

    def index(self, point, layer):
        x, y = self.xy(point)
        if not (0 <= x < self.width and 0 <= y < self.height):
            raise ValueError(f"Off-board copper at {pcb.ToMM(point)}")
        return (LAYERS.index(layer) * self.height + y) * self.width + x


def polygon(draw, shapes, grid):
    def points(chain):
        return [grid.xy(chain.CPoint(i)) for i in range(chain.PointCount())]

    for i in range(shapes.OutlineCount()):
        draw.polygon(points(shapes.Outline(i)), fill=1)
        for j in range(shapes.HoleCount(i)):
            draw.polygon(points(shapes.Hole(i, j)), fill=0)


def copper(board, grid, net):
    layers = []
    items = [t for t in (*board.GetTracks(), *board.GetPads()) if t.GetNetname() == net]
    barrels = {}
    for layer in LAYERS:
        image = Image.new("L", (grid.width, grid.height))
        draw = ImageDraw.Draw(image)
        for zone in board.Zones():
            if zone.GetNetname() == net and zone.IsOnLayer(layer):
                # Fracture seams in KiCad's stored fill must not become copper shortcuts.
                fill = pcb.SHAPE_POLY_SET(zone.GetFilledPolysList(layer))
                fill.Unfracture()
                polygon(draw, fill, grid)
        holes = []
        for item in items:
            if not item.IsOnLayer(layer):
                continue
            shapes = pcb.SHAPE_POLY_SET()
            item.TransformShapeToPolygon(shapes, layer, 0, 2000, pcb.ERROR_INSIDE)
            polygon(draw, shapes, grid)
            if isinstance(item, pcb.PCB_VIA) or (
                    isinstance(item, pcb.PAD) and item.GetAttribute() == pcb.PAD_ATTRIB_PTH):
                pos = item.GetPosition()
                barrels[grid.index(pos, layer)] = pcb.ToMM(pos)
                holes.append(grid.xy(pos))
        draw.point(holes, fill=2)
        layers.append(image.tobytes())
    return b"".join(layers), barrels


def shortest_path(mask, width, start, ends, vertical):
    size = len(mask) // 2
    if not mask[start] or not ends or not all(mask[i] for i in ends):
        raise ValueError("Path endpoint outside copper")
    target = [(i % width, i % size // width, i // size) for i in ends]
    queue = [(0, 0, start)]
    best = {start: 0}
    previous = {}
    steps = [(dx + dy * width, 1414 if dx and dy else 1000)
             for dx in (-1, 0, 1) for dy in (-1, 0, 1) if dx or dy]
    while queue:
        _, cost, i = heapq.heappop(queue)
        if cost != best[i]:
            continue
        if i in ends:
            path = [i]
            while i != start:
                i = previous[i]
                path.append(i)
            return path[::-1]
        moves = steps
        if mask[i] == 2:
            moves = steps + [(size if i < size else -size, vertical)]
        for offset, weight in moves:
            j = i + offset
            new = cost + weight
            if not 0 <= j < len(mask) or not mask[j] or new >= best.get(j, math.inf):
                continue
            if i // size != j // size and (abs(offset) != size or mask[i] != 2 or mask[j] != 2):
                continue
            if abs(i % width - j % width) > 1:
                continue
            if weight == 1414 and not (mask[i + j % width - i % width] or mask[j + i % width - j % width]):
                continue
            x, y, side = j % width, j % size // width, j // size
            estimate = min(1000 * max(abs(x-u), abs(y-v)) + 414 * min(abs(x-u), abs(y-v))
                           + (side != z) * vertical for u, v, z in target)
            best[j] = new
            previous[j] = i
            heapq.heappush(queue, (new + estimate, new, j))
    raise ValueError("No raster path; check connectivity or increase --scale")


@dataclass(frozen=True)
class Route:
    ref: str
    target: str
    net: str
    start: int
    ends: frozenset[int]


def routes(board, grid, selected):
    for cap in board.GetFootprints():
        ref = cap.GetReference()
        if not re.fullmatch(r"C\d+", ref) or (selected and ref not in selected):
            continue
        placement = cap.GetFieldText("Placement")
        pin = re.match(r"RP\.(\d+) ", placement)
        dest = f"U101.{pin[1]}" if pin else TARGETS.get(placement)
        if not dest:
            if cap.FindPadByNumber("1").GetNetname() in {"+3.3V", "+1V1", "VBUS", "/VIN", "+BATT"}:
                raise ValueError(f"No target for {ref} on a power rail: {placement}")
            continue
        chip, number = dest.split(".")
        for padnum in ("1", "2"):
            pad = cap.FindPadByNumber(padnum)
            net = pad.GetNetname()
            ground = padnum == "2"
            target = RETURNS.get(chip, chip) if ground else chip
            part = board.FindFootprintByReference(target)
            if ground and net != "GND":
                raise ValueError(f"Expected GND on {ref}.2")
            # RP2040 pin 19 is a grounded GPIO, not a power return.
            required = ("57" if target == "U101" else None) if ground else number
            ends = frozenset(grid.index(a.GetPosition(), part.GetLayer()) for a in part.Pads()
                             if a.GetNetname() == net and (required is None or a.GetNumber() == required))
            if not ends:
                raise ValueError(f"Check {ref} placement field, no {net} destination for {target}")
            yield Route(ref, dest, net, grid.index(pad.GetPosition(), cap.GetLayer()), ends)


def analyze(board, scale, selected):
    bounds = board.GetBoardEdgesBoundingBox()
    x, y = pcb.ToMM(bounds.GetOrigin())
    w, h = pcb.ToMM(bounds.GetSize())
    grid = Grid(math.ceil((w+4)*scale), math.ceil((h+4)*scale), scale,
                round((x-2)*scale), round((y-2)*scale))
    thickness = pcb.ToMM(board.GetDesignSettings().GetBoardThickness())
    jobs = defaultdict(list)
    for job in routes(board, grid, selected):
        jobs[job.net].append(job)
    missing = selected - {job.ref for group in jobs.values() for job in group}
    if missing:
        raise ValueError(f"No power target for {sorted(missing)}")
    results = {}
    for net, group in jobs.items():
        mask, barrels = copper(board, grid, net)
        for job in group:
            try:
                path = shortest_path(mask, grid.width, job.start, job.ends, round(1000*scale*thickness))
            except ValueError as error:
                raise ValueError(f"{job.ref} {net}: {error}") from error
            hops = []
            length = 0
            for a, b in zip(path, path[1:]):
                if abs(a-b) == grid.width * grid.height:
                    hops.append(barrels[a])
                else:
                    length += 1 if abs(a-b) in (1, grid.width) else math.sqrt(2)
            results[job.ref, net == "GND"] = (job, length/scale, hops)
    return results


def envelope_report(board, ref, drawing_layer):
    part = board.FindFootprintByReference(ref)
    rectangles = [item for item in part.GraphicalItems()
                  if isinstance(item, pcb.PCB_SHAPE) and item.GetLayer() == drawing_layer
                  and item.GetShape() == pcb.SHAPE_T_RECT]
    outline = max(rectangles, key=lambda item: item.GetBoundingBox().GetArea())
    a, b = outline.GetStart(), outline.GetEnd()
    x1, x2 = sorted([a.x, b.x])
    y1, y2 = sorted([a.y, b.y])
    # The KiCad bounding box includes the Edge.Cuts stroke width.
    points = [point for edge in board.GetDrawings() if edge.GetLayer() == pcb.Edge_Cuts
              for point in (edge.GetStart(), edge.GetEnd())]
    margins = (x1 - min(q.x for q in points), max(q.x for q in points) - x2,
               y1 - min(q.y for q in points), max(q.y for q in points) - y2)
    print(f"{ref} nominal {pcb.ToMM(x2-x1):g} x {pcb.ToMM(y2-y1):g} mm, "
          f"board bounding box L/R/T/B: {' / '.join(f'{pcb.ToMM(m):.2f}' for m in margins)}")
    if ref == "BAT1":
        zone = next(z for z in part.Zones() if z.GetZoneName() == "Rear battery")
        bounds = zone.GetBoundingBox()
        lo, hi = bounds.GetOrigin(), bounds.GetEnd()
        padding = (x1-lo.x, hi.x-x2, y1-lo.y, hi.y-y2)
        print("Battery to keepout L/R/T/B: " + " / ".join(f"{pcb.ToMM(m):.2f}" for m in padding))


def keepout_report(board):
    print("\nFootprint keepout to same-side courtyard, mm (nearest four)")
    envelope_report(board, "BAT1", pcb.User_2)
    envelope_report(board, "J101", pcb.User_1)
    parts = list(board.GetFootprints())
    for part in parts:
        part.BuildCourtyardCaches()
    for owner in parts:
        for zone in owner.Zones():
            if not zone.GetDoNotAllowFootprints():
                continue
            for layer in LAYERS:
                if not zone.IsOnLayer(layer):
                    continue
                gaps = []
                for part in parts:
                    if part.GetReference() == owner.GetReference():
                        continue
                    courtyard = part.GetCourtyard(pcb.F_CrtYd if layer == pcb.F_Cu else pcb.B_CrtYd)
                    if courtyard.OutlineCount():
                        gap = pcb.ToMM(zone.Outline().GetClearance(courtyard))
                        gaps.append((gap, part.GetReference()))
                name = zone.GetZoneName() or owner.GetReference()
                closest = ", ".join(f"{ref} {mm:.3f}" for mm, ref in sorted(gaps)[:4])
                print(f"{name} ({board.GetLayerName(layer)})  {closest}")


def main():
    parser = argparse.ArgumentParser(description="Classic two-layer solder access and decoupling audit")
    parser.add_argument("board", nargs="?", type=Path, default=Path(__file__).with_name("classic.kicad_pcb"))
    parser.add_argument("--only", choices=["pads", "power", "keepouts"])
    parser.add_argument("--gap", type=float, default=3, help="report pad edges closer than this many mm")
    parser.add_argument("--scale", type=int, default=25, help="copper samples per mm")
    parser.add_argument("--caps", nargs="+", default=[], help="limit to named power capacitors")
    parser.add_argument("--chips", nargs="+", help="limit gap report to listed references")
    args = parser.parse_args()
    if not args.board.is_file() or args.scale < 10 or not 0 < args.gap < 100:
        parser.error("Check board path, scale (>=10) and gap (0–100 mm)")
    board = pcb.LoadBoard(str(args.board.resolve()))
    if board.GetCopperLayerCount() != 2:
        parser.error("Only two-layer boards are supported")
    if args.only in (None, "keepouts"):
        keepout_report(board)
    if args.only in (None, "pads"):
        refs = {f.GetReference() for f in board.GetFootprints()}
        chips = set(args.chips) if args.chips else {r for r in refs if re.fullmatch(r"[UJ]\d+", r)}
        if chips - refs:
            parser.error(f"Unknown references: {chips - refs}")
        gaps = pad_gaps(board, args.gap, chips)
        print(f"Pad edge gaps below {args.gap:g} mm (closest pair per footprint)")
        for (ref, other), (gap, pin, number, layer) in sorted(gaps.items(), key=lambda x: x[1][0]):
            print(f"{gap:6.3f}  {layer}  {ref}.{pin}  {other}.{number}")
    if args.only in ("pads", "keepouts"):
        return
    board.BuildConnectivity()
    if not pcb.ZONE_FILLER(board).Fill(board.Zones()):
        raise RuntimeError("In-memory zone refill failed")
    rows = analyze(board, args.scale, set(args.caps))
    print("\nApproximate planar mm, pad centres, vertical length excluded. Via/PTH XY in mm.")
    print("Cap    Target    Net      Supply     GND   Supply crossings | GND crossings")
    shared = defaultdict(list)
    for ref in sorted({key[0] for key in rows}, key=lambda r: int(r[1:])):
        job, supply, plus = rows[ref, False]
        _, ground, minus = rows[ref, True]
        for net, crossings in ((job.net, plus), ("GND", minus)):
            for crossing in crossings:
                shared[net, crossing].append(ref)
        print(f"{ref:6} {job.target:9} {job.net:8} {supply:6.2f}  {ground:6.2f}   {plus} | {minus}")

    print("\nCrossings shared by selected shortest paths (not necessarily the only route)")
    for (net, coordinates), refs in sorted(shared.items()):
        if len(refs) > 1:
            print(f"{net:8} {coordinates}  {', '.join(refs)}")


if __name__ == "__main__":
    main()
