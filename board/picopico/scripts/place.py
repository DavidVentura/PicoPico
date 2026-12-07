"""Place footprints from a layout and check the board: courtyard overlaps per side, parts off the board, back parts
in the battery's rule area, anything in the module's antenna keepout. Standoffs and case fit are case.py's checks.

    python3 scripts/place.py picopico.kicad_pcb [LAYOUT.py] [--save]
    python3 scripts/place.py picopico.kicad_pcb --swap REF NAME

A layout is a module with LAYOUT = {ref: Placement}. --swap switches REF to picopico:NAME (or reloads it from the
library when NAME is unchanged), keeping its place, side and nets.
"""
import runpy
import sys
from enum import Enum
from itertools import combinations
from pathlib import Path
from typing import NamedTuple

import pcbnew

HERE = Path(__file__).resolve().parent
LIB = HERE.parent / "picopico.pretty"
sys.path.insert(0, str(HERE.parents[1] / "case"))
from extract_board import courtyard_boxes  # noqa: E402

# parts that hang past the board edge on purpose: the slide switch's knob, the USB receptacle, the module's antenna
OVERHANG = {"SW1", "J3", "U1"}
# the d-pad's switches sit under one rocking cap, so their courtyards overlap by design
DPAD = {"SW3", "SW_B1", "SW_L1", "SW_T1"}


class Side(Enum):
    FRONT = "front"
    BACK = "back"


class Placement(NamedTuple):
    x: float
    y: float
    rot: float
    side: Side


class Box(NamedTuple):
    x0: float
    y0: float
    x1: float
    y1: float

    def overlaps(self, other: "Box") -> bool:
        return self.x0 < other.x1 and other.x0 < self.x1 and self.y0 < other.y1 and other.y0 < self.y1


class Board:
    """The PCB in case coordinates: origin at the board outline's centre, y up."""

    def __init__(self, path: str):
        self.path = path
        self.pcb = pcbnew.LoadBoard(path)
        self.footprints = {f.GetReference(): f for f in self.pcb.GetFootprints()}
        centre = self.pcb.GetBoardEdgesBoundingBox().GetCenter()
        self.cx, self.cy = pcbnew.ToMM(centre.x), pcbnew.ToMM(centre.y)

    def to_board(self, x: float, y: float) -> pcbnew.VECTOR2I:
        return pcbnew.VECTOR2I(pcbnew.FromMM(self.cx + x), pcbnew.FromMM(self.cy - y))

    def kicad_box(self, x0: float, y0: float, x1: float, y1: float) -> Box:
        """A box in KiCad mm (y down) in case coordinates."""
        return Box(x0 - self.cx, self.cy - y1, x1 - self.cx, self.cy - y0)

    def bbox(self, box: pcbnew.BOX2I) -> Box:
        return self.kicad_box(*(pcbnew.ToMM(v) for v in (box.GetLeft(), box.GetTop(), box.GetRight(), box.GetBottom())))

    def place(self, ref: str, p: Placement):
        f = self.footprints[ref]
        if f.IsFlipped() != (p.side == Side.BACK):
            f.Flip(f.GetPosition(), False)
        f.SetOrientationDegrees(p.rot)
        f.SetPosition(self.to_board(p.x, p.y))

    def swap(self, ref: str, name: str):
        old = self.footprints[ref]
        new = pcbnew.FootprintLoad(str(LIB), name)
        new.SetParent(self.pcb)
        new.SetFPID(pcbnew.LIB_ID("picopico", name))
        new.SetReference(ref)
        new.SetValue(old.GetValue())
        new.SetPath(old.GetPath())
        nets = {p.GetNumber(): p.GetNet() for p in old.Pads() if p.GetNumber()}
        self.pcb.Add(new)
        if old.IsFlipped():
            new.Flip(new.GetPosition(), False)
        new.SetOrientation(old.GetOrientation())
        new.SetPosition(old.GetPosition())
        for p in new.Pads():
            if p.GetNumber():
                p.SetNet(nets[p.GetNumber()])
        self.pcb.Remove(old)
        self.footprints[ref] = new

    def courtyards(self, ref: str) -> list[tuple[Side, Box]]:
        f = self.footprints[ref]
        return [(side, self.kicad_box(b["x0"], b["y0"], b["x1"], b["y1"]))
                for side, layer in ((Side.FRONT, pcbnew.F_CrtYd), (Side.BACK, pcbnew.B_CrtYd))
                for b in courtyard_boxes(f, layer)]

    def problems(self) -> list[str]:
        outline = self.bbox(self.pcb.GetBoardEdgesBoundingBox())
        battery_zones = [z for z in self.pcb.Zones() if z.GetIsRuleArea() and z.GetZoneName() == "battery"]
        if len(battery_zones) != 1:
            raise SystemExit(f"expected one rule area named 'battery', found {len(battery_zones)}")
        battery = self.bbox(battery_zones[0].GetBoundingBox())
        antenna = self.bbox(list(self.footprints["U1"].Zones())[0].GetBoundingBox())
        parts = [(ref, side, box) for ref in sorted(self.footprints) if not ref.startswith("H")
                 for side, box in self.courtyards(ref)]
        problems = []
        for ref, side, box in parts:
            inside = outline.x0 <= box.x0 and box.x1 <= outline.x1 and outline.y0 <= box.y0 and box.y1 <= outline.y1
            if not inside and ref not in OVERHANG:
                problems.append(f"{ref} off the board {tuple(round(v, 1) for v in box)}")
            if side == Side.BACK and box.overlaps(battery):
                problems.append(f"{ref} in the battery area")
            if ref != "U1" and box.overlaps(antenna):
                problems.append(f"{ref} in the antenna keepout")
        for (ra, sa, ba), (rb, sb, bb) in combinations(parts, 2):
            if ra != rb and sa == sb and not {ra, rb} <= DPAD and ba.overlaps(bb):
                problems.append(f"{ra} overlaps {rb} on the {sa.value}")
        return list(dict.fromkeys(problems))


def main(args: list[str]):
    board = Board(args[0])
    if args[1:2] == ["--swap"]:
        board.swap(args[2], args[3])
        board.pcb.Save(board.path)
        print(f"{args[2]} is picopico:{args[3]}")
        return
    layouts = [a for a in args[1:] if a != "--save"]
    for layout in layouts:
        for ref, placement in runpy.run_path(layout)["LAYOUT"].items():
            board.place(ref, placement)
    print("\n".join(f"PROBLEM {p}" for p in board.problems()) or "no problems")
    if "--save" in args:
        board.pcb.Save(board.path)
        print("saved")


if __name__ == "__main__":
    # layouts import Side and Placement from `place`; run from that module so they're the same classes as here
    import place
    place.main(sys.argv[1:])
