# /// script
# requires-python = ">=3.10"
# dependencies = ["build123d"]
# ///
"""Two-part case (front + back shell) plus button caps, built around board.json.

    uv run case.py

Coordinates: x right, y up (KiCad y flipped), origin at the board outline center.
z = 0 is the PCB front face; the PCB occupies -PCB_T..0.
"""
import json
import math
from collections.abc import Callable
from dataclasses import dataclass
from enum import Enum
from pathlib import Path

from OCP.BRepBuilderAPI import BRepBuilderAPI_Transform
from OCP.gp import gp_Trsf
from build123d import (
    Align, Axis, Box, Circle, Compound, Cone, Cylinder, Kind, Plane, Polygon, Pos, Rectangle, RectangleRounded, Rot, SlotCenterToCenter,
    SlotOverall, export_step, export_stl, extrude, fillet, loft, offset,
)

HERE = Path(__file__).parent
OUT = HERE / "out"

PCB_T = 1.6
BOARD_CLEARANCE = 0.5
WALL = 2.0
# JLC3DP: walls > 1.2, thinnest feature (flanges, sprue) >= 0.8
MIN_WALL = 1.2
# the touch tail's notch comes within 1.3mm of the front edge's flat
FRONT_EDGE_FILLET = 1.3
OUTER_CORNER_R = 6.5

# the back runs straight down far enough to clear the parts at the board edge (slide switch 4.7, USB),
# then curves inward to a smaller flat bottom.
# the curve is a plain fillet: OCCT meshes a lofted curve badly where the corner screw pockets cut through it
BACK_STRAIGHT = 5.0
BACK_EDGE_R = 2.5
LOFT_STEPS = 8

# solid grip lobes under the thumbs, added below the flat bottom; GRIP_DEPTH = 0 leaves the back flat.
# solid so the cavity floor stays flat for the battery
GRIP_DEPTH = 0.0
GRIP_W = 20.0
GRIP_H = 44.0
GRIP_X = 28.0
GRIP_CORNER_R = 8.0
GRIP_INSET = 5.5

# the display and the touch panel stuck on top of it belong to the board, not the case: the tails get soldered and
# plugged on the bench, and the front lifts off over them. The display's flex U-folds flat under the glass and its tail
# drops through a slot to the ZIF on the back, so the glass sits on low supports that only clear the folded flex
PANEL_T = 2.3
# where the backlight's own flex is soldered onto the wide section (the black square on the drawing) two flexes and
# the joints stack up
DISPLAY_FLEX_UNDER_T = 0.4
# the plate covers the strip of display glass below the touch
PLATE_OVER_PANEL_CLEARANCE = 0.1
PLATE_T = MIN_WALL
# ER-TP018-2 resistive touch panel, stuck on the display with the adhesive frame on its back, coming up through an
# opening in the plate. Its tail drops at the display's edge away from the flex: the display's own flex folds under
# its edge across most of its width, where the touch tail would have to drop. The touch's wide border then overhangs
# the display's edge on the tail side; the view area still lies over the glass
TOUCH_W = 33.73
TOUCH_H = 43.32
# the drawing's 1.1 includes the adhesive frame
TOUCH_T = 1.1
TOUCH_VA_W = 29.23
TOUCH_VA_H = 36.24
# view area border on the side away from the tail
TOUCH_VA_FAR_BORDER = 2.03
TOUCH_TAIL_W = 3.6
TOUCH_FAB_STROKE = 0.1
# the case must never press on the touch: an edge pressed by the bezel reads as a touch. Covers the drawing's +-0.2 on
# the outline with the touch aligned through the opening when it's stuck down
TOUCH_GAP = 0.25
# glass corners are square: an opening corner radius r needs r * (sqrt(2) - 1) <= TOUCH_GAP
TOUCH_OPENING_CORNER_R = 0.5
# notch in the opening's edge for the tail's 90 degree bend down, wide enough for its +-0.3 position and +-0.2 width
TOUCH_TAIL_NOTCH_MARGIN = 0.5
TOUCH_TAIL_BEND_L = 0.6
# a touch sitting proud catches its edge; a slightly sunken one still feels flush
TOUCH_RECESS = 0.2
TOUCH_MAX_RECESS = 0.3


# the battery is taped flat to the back of the board in the PCB's "battery" rule area, with nothing under it, so the
# back is as deep as tape + battery; every other back part sits beside it and only has to clear the floor
BACK_PARTS_HEIGHT = 5.0
BACK_PART_HEIGHT_OVERRIDES = {"SW1": 4.7}
BATTERY_L = 45.0
BATTERY_W = 26.0
BATTERY_T = 7.0
BATTERY_GAP = 0.5
BATTERY_TAPE_T = 0.3
# room around the cell inside the rule area for placing it by hand
BATTERY_MARGIN = 0.3

# M2 screws from the back into heat-set inserts in the front shell
INSERT_HOLE_D = 3.2
INSERT_DEPTH = 3.5
FRONT_BOSS_D = 6.5
SCREW_CLEARANCE_D = 2.4
SCREW_HEAD_D = 4.2
SCREW_LEN = 12.0
# the post beside the cell carries only the screw shank, so the holes can sit close to the battery
BACK_STANDOFF_D = SCREW_CLEARANCE_D + 2 * MIN_WALL
# the head's pocket gets its own wider collar, down in the floor below the cell, tapering into the post up to the seat
HEAD_COLLAR_D = 6.7
# screw heads must land on the flat bottom: a pocket breaking through the curve leaves a knife edge around its rim
SCREW_HEAD_FLAT_MARGIN = 0.8

# print layout
CAPS_GAP = 3.0
CAPS_ROW_W = 32.0
SPRUE_W = 1.2
SPRUE_T = 1.2

# display: ST7735S 1.8" panel, outline and active area from the STP0177B-128160 drawing (flex at the bottom of the drawing).
# the drawing doesn't dimension the side borders; the active area is taken as centered.
PANEL_W = 34.0
PANEL_H = 45.83
AA_LEFT = 2.985
AA_RIGHT = 2.985
AA_TOP = 2.83
AA_H = 35.04
# 14mm round speaker; the ones on hand measure 2.0-2.2 thick
SPEAKER_HEIGHT = 2.2
# its own foam tape, sticking it to the plate
SPEAKER_TAPE_T = 0.2
SPEAKER_HOLE_D = 1.2
SPEAKER_HOLE_PITCH = 2.4
# the speaker's own tape seals its face to the plate: holes past the face would vent into the case
SPEAKER_GRILLE_MARGIN = 1.0
# arcs under the plate locate the speaker for its one-shot tape; the gaps between them let the bare leads out anywhere
SPEAKER_RIM_T = 0.8
SPEAKER_RIM_H = 0.8
SPEAKER_RIM_ARCS = 4
SPEAKER_RIM_ARC_DEG = 50.0
SPEAKER_RIM_CLEARANCE = 0.2

USB_OPENING_W = 11.0
USB_OPENING_H = 7.0
# through-hole receptacle hanging under the board: center of the opening below the PCB's back face
USB_CENTER_BELOW_PCB = 1.88
# the receptacle's courtyard edge may sit this far inside the board edge with its mouth still flush with the wall
EDGE_PART_TOLERANCE = 0.3

POWER_SWITCH_BODY_H = 4.7
POWER_SWITCH_TRAVEL = 2.0
POWER_SLOT_CLEARANCE = 0.3
POWER_KNOB_H = 2.0

# switch heights including the plunger/push plate
SWITCH_HEIGHT = {"evqq2": 2.0, "b3u": 1.6}
SWITCH_TRAVEL = 0.2

CAP_CLEARANCE = 0.25
FLANGE_W = 0.8
FLANGE_T = 0.8
# room above the flange; the d-pad rocks, so the far arm lifts by roughly travel * span / arm radius
FLANGE_GAP = 0.4
CAP_PROTRUDE = 1.8
PLUNGER_GAP = 0.05
NUB_D = 2.0
CAP_TOP_FILLET = 0.5

FACE_CAP_D = 6.8
# start/select pills, side by side: switch spacing must be >= SMALL_CAP_L + 2 * FLANGE_W + ~0.4 for the flanges to clear
SMALL_CAP_L = 4.2
SMALL_CAP_W = 2.4
SMALL_CAP_ANGLE = 0.0
DPAD_SEPARATE_CAP_D = 6.5
DPAD_ARM_W = 7.0
DPAD_ARM_PAST_SWITCH = 3.0
DPAD_PIVOT_D = 2.0

# the plate sits just above the cap flanges, which ride on the switches; the display then sits on supports low enough
# that the touch on top of it ends up TOUCH_RECESS under the case top
FRONT_INNER_HEIGHT = max(SWITCH_HEIGHT.values()) + PLUNGER_GAP + FLANGE_T + FLANGE_GAP
PANEL_TOP = FRONT_INNER_HEIGHT + PLATE_T - TOUCH_RECESS - TOUCH_T
DISPLAY_SUPPORT_H = PANEL_TOP - PANEL_T

DPAD_REFS = ("SW_T1", "SW_B1", "SW_L1", "SW3")
FACE_REFS = ("SW5", "SW6")
SMALL_REFS = ("SW7", "SW8")


class Half(Enum):
    FRONT = "front"
    BACK = "back"


class DpadStyle(Enum):
    CROSS = "cross"
    SEPARATE = "separate"


@dataclass(frozen=True)
class Rect:
    x0: float
    y0: float
    x1: float
    y1: float

    @property
    def cx(self):
        return (self.x0 + self.x1) / 2

    @property
    def cy(self):
        return (self.y0 + self.y1) / 2

    @property
    def w(self):
        return self.x1 - self.x0

    @property
    def h(self):
        return self.y1 - self.y0

    def grown(self, d: float) -> "Rect":
        return Rect(self.x0 - d, self.y0 - d, self.x1 + d, self.y1 + d)


@dataclass(frozen=True)
class Point:
    x: float
    y: float


@dataclass(frozen=True)
class Switch:
    ref: str
    kind: str
    at: Point


@dataclass(frozen=True)
class Keepout:
    ref: str
    footprint: str
    side: str
    rect: Rect


class Edge(Enum):
    TOP = "top"
    BOTTOM = "bottom"


class Wall(Enum):
    LEFT = "left"
    RIGHT = "right"
    TOP = "top"
    BOTTOM = "bottom"


@dataclass(frozen=True)
class EdgePart:
    """A part that comes out through the case wall at the board edge it reaches."""
    rect: Rect
    wall: Wall

    @property
    def centre_along_wall(self) -> float:
        return self.rect.cy if self.wall in (Wall.LEFT, Wall.RIGHT) else self.rect.cx

    @property
    def length_along_wall(self) -> float:
        return self.rect.h if self.wall in (Wall.LEFT, Wall.RIGHT) else self.rect.w


@dataclass(frozen=True)
class Touch:
    outline: Rect
    # where the tail leaves the glass: zero height, on the outline's tail edge
    tail: Rect
    tail_edge: Edge


@dataclass(frozen=True)
class Board:
    """Board features in case coordinates (y up, origin at outline center)."""
    outline: Rect
    corner_radius: float
    holes: dict[str, Point]
    switches: dict[str, Switch]
    display_silk: Rect
    # the panel edge its flex folds under
    display_flex: Edge
    touch: Touch
    speaker: Point
    speaker_r: float
    usb: EdgePart
    power_knob: EdgePart
    # rule area for the battery (with its locating ribs) on the back; only low parts may sit in it
    battery: Rect
    battery_connector: Point
    keepouts: list[Keepout]


@dataclass(frozen=True)
class Button:
    name: str
    # 2D outline in case coords, grown outward by the given amount (hole clearance, flange)
    profile: Callable[[float], object]
    presses: tuple[Switch, ...]
    # points where the cap rests on the PCB and rocks (the d-pad cross)
    pivots: tuple[Point, ...] = ()


def parse_board(path: Path) -> Board:
    raw = json.loads(path.read_text())
    o = raw["outline"]
    cx, cy = (o["x0"] + o["x1"]) / 2, (o["y0"] + o["y1"]) / 2

    def point(d):
        return Point(d["x"] - cx, cy - d["y"])

    def rect(d):
        return Rect(d["x0"] - cx, cy - d["y1"], d["x1"] - cx, cy - d["y0"])

    # the footprint draws the panel as in its drawing, flex at the bottom, turned flex-up at 0 degrees
    flex_by_rotation = {180.0: Edge.BOTTOM, 0.0: Edge.TOP}
    rotation = raw["display_rotation"] % 360.0
    if rotation not in flex_by_rotation:
        raise ValueError(f"the display footprint J2 must sit at 0 or 180 degrees, board has {raw['display_rotation']}")
    touch_box, tail_box = rect(raw["touch"]), rect(raw["touch_tail"])
    # the Fab rectangle's bbox includes its stroke
    if abs(touch_box.w - TOUCH_W) > TOUCH_FAB_STROKE + 0.01 or abs(touch_box.h - TOUCH_H) > TOUCH_FAB_STROKE + 0.01:
        raise ValueError(f"touch outline on the board is {touch_box.w:.2f} x {touch_box.h:.2f}, expected {TOUCH_W} x {TOUCH_H}")
    touch_outline = Rect(touch_box.cx - TOUCH_W / 2, touch_box.cy - TOUCH_H / 2, touch_box.cx + TOUCH_W / 2, touch_box.cy + TOUCH_H / 2)
    tail_edge = Edge.TOP if tail_box.cy > touch_outline.cy else Edge.BOTTOM
    tail_y = touch_outline.y1 if tail_edge is Edge.TOP else touch_outline.y0
    touch = Touch(touch_outline, Rect(tail_box.cx - TOUCH_TAIL_W / 2, tail_y, tail_box.cx + TOUCH_TAIL_W / 2, tail_y), tail_edge)
    outline = rect(o)

    def edge_part(r: Rect, what: str) -> EdgePart:
        reaches = {
            Wall.LEFT: r.x0 <= outline.x0 + EDGE_PART_TOLERANCE,
            Wall.RIGHT: r.x1 >= outline.x1 - EDGE_PART_TOLERANCE,
            Wall.BOTTOM: r.y0 <= outline.y0 + EDGE_PART_TOLERANCE,
            Wall.TOP: r.y1 >= outline.y1 - EDGE_PART_TOLERANCE,
        }
        walls = [wall for wall, reached in reaches.items() if reached]
        if len(walls) != 1:
            raise ValueError(f"the {what} must reach exactly one board edge, it reaches {[w.value for w in walls]}")
        return EdgePart(r, walls[0])
    switches = {s["ref"]: Switch(s["ref"], s["kind"], point(s)) for s in raw["switches"]}
    expected = set(DPAD_REFS + FACE_REFS + SMALL_REFS)
    if set(switches) != expected:
        raise ValueError(f"switch refs on board {sorted(switches)} != expected {sorted(expected)}")
    return Board(
        outline=outline,
        corner_radius=o["corner_radius"],
        holes={h["ref"]: point(h) for h in raw["holes"]},
        switches=switches,
        display_silk=rect(raw["display_silk"]),
        display_flex=flex_by_rotation[rotation],
        touch=touch,
        speaker=point(raw["speaker"]),
        speaker_r=raw["speaker"]["r"],
        usb=edge_part(rect(raw["usb"]), "USB receptacle"),
        power_knob=edge_part(rect(raw["power_knob"]), "power switch's knob"),
        battery=rect(raw["battery"]),
        battery_connector=point(raw["battery_connector"]),
        keepouts=[Keepout(k["ref"], k["footprint"], k["side"], rect(k)) for k in raw["keepouts"]],
    )


def circle_hits_rect(c: Point, r: float, rect: Rect) -> bool:
    nearest_x = min(max(c.x, rect.x0), rect.x1)
    nearest_y = min(max(c.y, rect.y0), rect.y1)
    return math.hypot(c.x - nearest_x, c.y - nearest_y) < r


def battery_cell(board: Board) -> Rect:
    """The cell centred in its rule area, long side along the area's long side."""
    area = board.battery
    w, h = (BATTERY_L, BATTERY_W) if area.w >= area.h else (BATTERY_W, BATTERY_L)
    return Rect(area.cx - w / 2, area.cy - h / 2, area.cx + w / 2, area.cy + h / 2)


def check_front_stack():
    problems = []
    if DISPLAY_SUPPORT_H < DISPLAY_FLEX_UNDER_T:
        problems.append(f"display supports {DISPLAY_SUPPORT_H:.2f}mm can't clear the flex folded under the glass ({DISPLAY_FLEX_UNDER_T}mm)")
    if PANEL_TOP + PLATE_OVER_PANEL_CLEARANCE > FRONT_INNER_HEIGHT + 1e-9:
        problems.append(f"display glass top {PANEL_TOP:.2f} is too close to the plate underside {FRONT_INNER_HEIGHT:.2f}")
    if SPEAKER_HEIGHT + SPEAKER_TAPE_T > FRONT_INNER_HEIGHT:
        problems.append(f"speaker {SPEAKER_HEIGHT}mm + tape doesn't fit under the plate at {FRONT_INNER_HEIGHT:.2f}")
    if problems:
        raise ValueError("front stack problems:\n  " + "\n  ".join(problems))


def check_clearances(board: Board):
    problems = []
    usb, knob = board.usb, board.power_knob
    power_half = power_slot_length(knob) / 2
    if (usb.wall is knob.wall and abs(usb.centre_along_wall - knob.centre_along_wall) < USB_OPENING_W / 2 + power_half + MIN_WALL):
        problems.append(f"the USB and power switch openings in the {usb.wall.value} wall leave less than MIN_WALL between them")
    battery = board.battery
    cell = battery_cell(board)
    if min(battery.w, battery.h) < BATTERY_W + 2 * BATTERY_MARGIN - 0.01 or max(battery.w, battery.h) < BATTERY_L + 2 * BATTERY_MARGIN - 0.01:
        problems.append(f"battery area {battery.w:.1f}x{battery.h:.1f} is smaller than the cell {cell.w:.1f}x{cell.h:.1f} + {BATTERY_MARGIN} around it")
    for k in board.keepouts:
        r = k.rect
        if k.side == "back" and r.x0 < battery.x1 and r.x1 > battery.x0 and r.y0 < battery.y1 and r.y1 > battery.y0:
            problems.append(f"{k.ref} is in the battery area: the cell is taped straight to the board")
    for ref, hole in board.holes.items():
        for k in board.keepouts:
            if k.ref == ref:
                continue
            if k.side == "front" and circle_hits_rect(hole, FRONT_BOSS_D / 2, k.rect):
                problems.append(f"front boss at {ref} hits {k.ref}")
            if k.side == "back" and circle_hits_rect(hole, BACK_STANDOFF_D / 2, k.rect):
                problems.append(f"back standoff at {ref} hits {k.ref}")
        if circle_hits_rect(hole, BACK_STANDOFF_D / 2, battery):
            problems.append(f"back standoff at {ref} hits the battery area")
        if circle_hits_rect(hole, head_collar_r_at(cell_bottom_z()), cell):
            problems.append(f"head collar at {ref} reaches under the cell's bottom face")
    if problems:
        raise ValueError("clearance problems:\n  " + "\n  ".join(problems))


def z_levels():
    plate_bottom = FRONT_INNER_HEIGHT
    top = plate_bottom + PLATE_T
    back_floor = -(PCB_T + BATTERY_TAPE_T + BATTERY_T + BATTERY_GAP)
    bottom = back_floor - WALL
    return plate_bottom, top, back_floor, bottom


def cell_bottom_z():
    return -(PCB_T + BATTERY_TAPE_T + BATTERY_T)


def screw_seat_z():
    return INSERT_DEPTH - 0.2 - SCREW_LEN


def head_collar_r_at(z: float) -> float:
    """Radius of the collar around a screw head's pocket at height z: full width up to the back floor, then a straight
    taper that meets the post at the seat, so the band beside the cell stays narrow."""
    _, _, back_floor, _ = z_levels()
    seat = screw_seat_z()
    if z <= back_floor:
        return HEAD_COLLAR_D / 2
    if z >= seat:
        return BACK_STANDOFF_D / 2
    t = (z - back_floor) / (seat - back_floor)
    return HEAD_COLLAR_D / 2 + t * (BACK_STANDOFF_D / 2 - HEAD_COLLAR_D / 2)


def pillow(w: float, h: float, r: float, z_top: float, straight: float, curve_h: float, inset: float):
    """Rounded-rect solid hanging down from z_top: vertical for `straight`, then a quarter-ellipse curving `inset` inward."""
    if inset >= r:
        raise ValueError(f"inset {inset} must stay below the corner radius {r}")
    straight_part = Pos(0, 0, z_top - straight) * extrude(RectangleRounded(w, h, r), straight)
    # only the curve is lofted: a smooth loft through the repeated straight profile overshoots into ripples
    sections = []
    for i in range(LOFT_STEPS + 1):
        theta = math.pi / 2 * i / LOFT_STEPS
        d = inset * (1 - math.cos(theta))
        z = z_top - straight - curve_h * math.sin(theta)
        sections.append(Plane.XY.offset(z) * RectangleRounded(w - 2 * d, h - 2 * d, r - d))
    return straight_part + loft(sections)


def back_body(outer_w: float, outer_h: float, wall: float):
    """The back half's outer body (wall=0), or its cavity (wall=WALL): every surface moved inward by `wall`.

    OCCT's shell offset fails on the lofted body, so the cavity is built from the same recipe.
    """
    _, _, _, bottom = z_levels()
    if -PCB_T - bottom - BACK_EDGE_R < BACK_STRAIGHT:
        raise ValueError(f"BACK_EDGE_R {BACK_EDGE_R} leaves less than {BACK_STRAIGHT}mm of straight wall")
    # the cavity pokes 1mm above the split plane so the subtraction leaves the top open
    open_top = 1.0 if wall else 0.0
    z0 = bottom + wall
    body = Pos(0, 0, z0) * extrude(RectangleRounded(outer_w - 2 * wall, outer_h - 2 * wall, OUTER_CORNER_R - wall), -PCB_T + open_top - z0)
    # inner fillet radius = outer - wall keeps the wall a constant thickness around the curve
    body = fillet(body.edges().group_by(Axis.Z)[0], BACK_EDGE_R - wall)
    if wall or GRIP_DEPTH == 0:
        return body
    flat_half_w = outer_w / 2 - BACK_EDGE_R
    flat_half_h = outer_h / 2 - BACK_EDGE_R
    if GRIP_X + GRIP_W / 2 > flat_half_w or GRIP_H / 2 > flat_half_h:
        raise ValueError(f"grip lobes must stay inside the flat bottom ({2 * flat_half_w:.1f} x {2 * flat_half_h:.1f})")
    for side in (-1, 1):
        # starts 1mm inside the flat bottom so the union is a single solid
        body += Pos(side * GRIP_X, 0, 0) * pillow(GRIP_W, GRIP_H, GRIP_CORNER_R, bottom + 1, 1, GRIP_DEPTH, GRIP_INSET)
    return body


def shell_blank(board: Board) -> tuple:
    """Front outer body, back outer body, back cavity, and the board-sized inner profile of the front."""
    _, top, _, _ = z_levels()
    inner_w = board.outline.w + 2 * BOARD_CLEARANCE
    inner_h = board.outline.h + 2 * BOARD_CLEARANCE
    outer_w = inner_w + 2 * WALL
    outer_h = inner_h + 2 * WALL

    front = Pos(0, 0, -PCB_T) * extrude(RectangleRounded(outer_w, outer_h, OUTER_CORNER_R), top + PCB_T)
    front = fillet(front.edges().group_by(Axis.Z)[-1], FRONT_EDGE_FILLET)

    inner_r = board.corner_radius + BOARD_CLEARANCE
    # the board's tight corners sit closest to the outside on the diagonal
    corner_wall = OUTER_CORNER_R - (OUTER_CORNER_R - WALL - inner_r) * math.sqrt(2) - inner_r
    if corner_wall < MIN_WALL:
        raise ValueError(f"OUTER_CORNER_R {OUTER_CORNER_R} leaves a {corner_wall:.2f}mm wall at the board corners")
    if BACK_EDGE_R >= OUTER_CORNER_R:
        raise ValueError(f"BACK_EDGE_R {BACK_EDGE_R} must stay below OUTER_CORNER_R {OUTER_CORNER_R}, else the corner fillet folds over itself")
    inner_profile = RectangleRounded(inner_w, inner_h, inner_r)
    return front, back_body(outer_w, outer_h, 0.0), back_body(outer_w, outer_h, WALL), inner_profile


def active_area(board: Board) -> Rect:
    """Active area of the panel in case coords; the drawing's AA_TOP border is the one away from the flex."""
    panel = panel_rect(board)
    if board.display_flex is Edge.BOTTOM:
        return Rect(panel.x0 + AA_LEFT, panel.y1 - AA_TOP - AA_H, panel.x1 - AA_RIGHT, panel.y1 - AA_TOP)
    return Rect(panel.x0 + AA_RIGHT, panel.y0 + AA_TOP, panel.x1 - AA_LEFT, panel.y0 + AA_TOP + AA_H)


def touch_va_rect(board: Board) -> Rect:
    touch = board.touch
    o = touch.outline
    if touch.tail_edge is Edge.TOP:
        y0 = o.y0 + TOUCH_VA_FAR_BORDER
    else:
        y0 = o.y1 - TOUCH_VA_FAR_BORDER - TOUCH_VA_H
    return Rect(o.cx - TOUCH_VA_W / 2, y0, o.cx + TOUCH_VA_W / 2, y0 + TOUCH_VA_H)


def touch_opening_profile(board: Board, grow: float):
    opening = board.touch.outline.grown(TOUCH_GAP + grow)
    tail = board.touch.tail
    notch_x0, notch_x1 = tail.x0 - TOUCH_TAIL_NOTCH_MARGIN - grow, tail.x1 + TOUCH_TAIL_NOTCH_MARGIN + grow
    if board.touch.tail_edge is Edge.TOP:
        notch = Rect(notch_x0, opening.cy, notch_x1, tail.y1 + TOUCH_TAIL_BEND_L + grow)
    else:
        notch = Rect(notch_x0, tail.y0 - TOUCH_TAIL_BEND_L - grow, notch_x1, opening.cy)
    return (Pos(opening.cx, opening.cy) * RectangleRounded(opening.w, opening.h, TOUCH_OPENING_CORNER_R + grow)
            + Pos(notch.cx, notch.cy) * Rectangle(notch.w, notch.h))


def check_touch_fits(board: Board, button_set: list[Button]):
    """The opening needs a full wall to the button holes, the speaker grille and the rounded front edge, the touch must
    end up flush, and its view area must cover the display's active area."""
    _, top, _, _ = z_levels()
    keepout = touch_opening_profile(board, MIN_WALL)
    problems = []
    for button in button_set:
        if (keepout & button.profile(CAP_CLEARANCE)).area > 1e-6:
            problems.append(f"touch opening is closer than {MIN_WALL}mm to the {button.name} hole")
    if (keepout & Pos(board.speaker.x, board.speaker.y) * Circle(speaker_grille_r(board))).area > 1e-6:
        problems.append(f"touch opening is closer than {MIN_WALL}mm to the speaker grille")
    flat_w = board.outline.w + 2 * (BOARD_CLEARANCE + WALL - FRONT_EDGE_FILLET)
    flat_h = board.outline.h + 2 * (BOARD_CLEARANCE + WALL - FRONT_EDGE_FILLET)
    if (keepout - RectangleRounded(flat_w, flat_h, OUTER_CORNER_R - FRONT_EDGE_FILLET)).area > 1e-6:
        problems.append(f"touch opening is closer than {MIN_WALL}mm to the rounded front edge")
    recess = top - PANEL_TOP - TOUCH_T
    if not 0 <= recess <= TOUCH_MAX_RECESS:
        problems.append(f"touch sits {recess:.2f}mm below the case top, outside 0..{TOUCH_MAX_RECESS}")
    aa, va = active_area(board), touch_va_rect(board)
    if aa.x0 < va.x0 or aa.y0 < va.y0 or aa.x1 > va.x1 or aa.y1 > va.y1:
        problems.append("touch view area doesn't cover the display's active area")
    if board.touch.tail_edge is board.display_flex:
        problems.append("touch tail drops over the edge the display's flex folds under")
    tail = board.touch.tail
    if tail.y1 > board.outline.y1 or tail.y0 < board.outline.y0:
        problems.append("touch tail lands beyond the board edge")
    if problems:
        raise ValueError("touch problems:\n  " + "\n  ".join(problems))


def panel_rect(board: Board) -> Rect:
    silk = board.display_silk
    return Rect(silk.cx - PANEL_W / 2, silk.cy - PANEL_H / 2, silk.cx + PANEL_W / 2, silk.cy + PANEL_H / 2)


def dpad_center(board: Board) -> Point:
    pts = [board.switches[r].at for r in DPAD_REFS]
    return Point(sum(p.x for p in pts) / 4, sum(p.y for p in pts) / 4)


def dpad_cross_profile(board: Board, grow: float):
    c = dpad_center(board)
    reach = max(math.hypot(board.switches[r].at.x - c.x, board.switches[r].at.y - c.y) for r in DPAD_REFS)
    span = 2 * (reach + DPAD_ARM_PAST_SWITCH)
    cross = Rectangle(span, DPAD_ARM_W) + Rectangle(DPAD_ARM_W, span)
    rounded = offset(offset(cross, -1.0), 1.0, kind=Kind.ARC)
    if grow:
        rounded = offset(rounded, grow, kind=Kind.ARC)
    return Pos(c.x, c.y) * rounded


def round_button(sw: Switch, diameter: float) -> Button:
    return Button(sw.ref, lambda grow: Pos(sw.at.x, sw.at.y) * Circle(diameter / 2 + grow), (sw,))


def pill_button(sw: Switch) -> Button:
    return Button(
        sw.ref,
        lambda grow: Pos(sw.at.x, sw.at.y) * SlotOverall(SMALL_CAP_L + 2 * grow, SMALL_CAP_W + 2 * grow, rotation=SMALL_CAP_ANGLE),
        (sw,),
    )


def buttons(board: Board, style: DpadStyle) -> list[Button]:
    result = [round_button(board.switches[r], FACE_CAP_D) for r in FACE_REFS]
    result += [pill_button(board.switches[r]) for r in SMALL_REFS]
    if style == DpadStyle.CROSS:
        presses = tuple(board.switches[r] for r in DPAD_REFS)
        result.append(Button("dpad", lambda grow: dpad_cross_profile(board, grow), presses, (dpad_center(board),)))
    else:
        result += [round_button(board.switches[r], DPAD_SEPARATE_CAP_D) for r in DPAD_REFS]
    return result


def power_slot_length(knob: EdgePart) -> float:
    return knob.length_along_wall + POWER_SWITCH_TRAVEL + 2 * POWER_SLOT_CLEARANCE


def wall_opening(board: Board, part: EdgePart, length: float, height: float, z: float):
    """A box through the wall the part reaches, centred on the part along that wall."""
    o = board.outline
    reach = BOARD_CLEARANCE + WALL + 1.0
    along = part.centre_along_wall
    return {
        Wall.LEFT: Pos(o.x0 - reach / 2, along, z) * Box(reach + 2, length, height),
        Wall.RIGHT: Pos(o.x1 + reach / 2, along, z) * Box(reach + 2, length, height),
        Wall.BOTTOM: Pos(along, o.y0 - reach / 2, z) * Box(length, reach + 2, height),
        Wall.TOP: Pos(along, o.y1 + reach / 2, z) * Box(length, reach + 2, height),
    }[part.wall]


def side_openings(board: Board, half: Half):
    """Solids cut from both shells: USB, power slide switch."""
    usb = wall_opening(board, board.usb, USB_OPENING_W, USB_OPENING_H, -PCB_T - USB_CENTER_BELOW_PCB)
    power = wall_opening(board, board.power_knob, power_slot_length(board.power_knob), POWER_KNOB_H + 2 * POWER_SLOT_CLEARANCE,
                         -PCB_T - POWER_SWITCH_BODY_H / 2)

    if half == Half.FRONT:
        return usb + power
    # an opening just under the split would leave a sliver of back wall above it: open it up to the split instead
    result = []
    for opening in (usb, power):
        bb = opening.bounding_box()
        gap = -PCB_T - bb.max.Z
        if 0 < gap < MIN_WALL:
            opening += Pos(bb.center().X, bb.center().Y, bb.max.Z) * Box(bb.size.X, bb.size.Y, gap + 1, align=(Align.CENTER, Align.CENTER, Align.MIN))
        result.append(opening)
    return result[0] + result[1]


def speaker_grille_r(board: Board) -> float:
    """Radius the grille holes' edges stay within, inset from the speaker's face."""
    return board.speaker_r - SPEAKER_GRILLE_MARGIN


def speaker_grille(board: Board, z0: float, z1: float):
    sp = board.speaker
    centre_r = speaker_grille_r(board) - SPEAKER_HOLE_D / 2
    holes = []
    rows = int(centre_r // (SPEAKER_HOLE_PITCH * 0.866))
    for row in range(-rows, rows + 1):
        y = row * SPEAKER_HOLE_PITCH * 0.866
        shift = SPEAKER_HOLE_PITCH / 2 if row % 2 else 0.0
        cols = int(centre_r // SPEAKER_HOLE_PITCH) + 1
        for col in range(-cols, cols + 1):
            x = col * SPEAKER_HOLE_PITCH + shift
            if math.hypot(x, y) > centre_r:
                continue
            holes.append(Pos(sp.x + x, sp.y + y, z0) * Cylinder(SPEAKER_HOLE_D / 2, z1 - z0, align=(Align.CENTER, Align.CENTER, Align.MIN)))
    return Compound(holes)


def speaker_rim(board: Board, plate_bottom: float):
    inner_r = board.speaker_r + SPEAKER_RIM_CLEARANCE
    ring = Circle(inner_r + SPEAKER_RIM_T) - Circle(inner_r)
    # wedges reaching past the ring cut it into arcs
    reach = 2 * (inner_r + SPEAKER_RIM_T)
    half = math.radians(SPEAKER_RIM_ARC_DEG / 2)
    wedges = None
    for i in range(SPEAKER_RIM_ARCS):
        mid = 2 * math.pi * (i + 0.5) / SPEAKER_RIM_ARCS
        pts = [(0, 0)] + [(reach * math.cos(mid + a), reach * math.sin(mid + a)) for a in (-half, 0, half)]
        wedge = Polygon(*pts, align=None)
        wedges = wedge if wedges is None else wedges + wedge
    arcs = Pos(board.speaker.x, board.speaker.y) * (ring & wedges)
    # reaches 0.1 into the plate so the union fuses instead of touching face to face
    return Pos(0, 0, plate_bottom - SPEAKER_RIM_H) * extrude(arcs, SPEAKER_RIM_H + 0.1)


def front_shell(board: Board, front_outer, inner_profile, button_set: list[Button]):
    plate_bottom, top, _, _ = z_levels()
    shell = front_outer - Pos(0, 0, -PCB_T - 1) * extrude(inner_profile, plate_bottom + PCB_T + 1)

    for button in button_set:
        shell -= Pos(0, 0, plate_bottom - 1) * extrude(button.profile(CAP_CLEARANCE), PLATE_T + 2)

    shell -= Pos(0, 0, plate_bottom - 1) * extrude(touch_opening_profile(board, 0.0), PLATE_T + 2)

    shell -= speaker_grille(board, plate_bottom - 1, top + 1)
    shell += speaker_rim(board, plate_bottom)

    for hole in board.holes.values():
        shell += Pos(hole.x, hole.y, 0) * Cylinder(FRONT_BOSS_D / 2, plate_bottom + 0.5, align=(Align.CENTER, Align.CENTER, Align.MIN))
        shell -= Pos(hole.x, hole.y, -0.01) * Cylinder(INSERT_HOLE_D / 2, INSERT_DEPTH, align=(Align.CENTER, Align.CENTER, Align.MIN))

    return shell - side_openings(board, Half.FRONT)


def inside_rounded_rect(p: Point, half_w: float, half_h: float, corner_r: float) -> bool:
    qx, qy = abs(p.x) - (half_w - corner_r), abs(p.y) - (half_h - corner_r)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) <= corner_r


def nearest_wall_direction(p: Point, half_w: float, half_h: float, corner_r: float) -> tuple[float, float]:
    """Unit vector from p toward the closest point of a centered rounded rectangle's outline (p inside it)."""
    in_corner_x = abs(p.x) > half_w - corner_r
    in_corner_y = abs(p.y) > half_h - corner_r
    if in_corner_x and in_corner_y:
        cx = math.copysign(half_w - corner_r, p.x)
        cy = math.copysign(half_h - corner_r, p.y)
        d = math.hypot(p.x - cx, p.y - cy)
        return (p.x - cx) / d, (p.y - cy) / d
    if half_w - abs(p.x) < half_h - abs(p.y):
        return math.copysign(1.0, p.x), 0.0
    return 0.0, math.copysign(1.0, p.y)


def back_shell(board: Board, back_outer, back_cavity):
    lowest = back_outer.bounding_box().min.Z
    shell = back_outer - back_cavity

    flat = back_outer.bounding_box()
    flat_half_w, flat_half_h = flat.size.X / 2 - BACK_EDGE_R, flat.size.Y / 2 - BACK_EDGE_R
    for ref, hole in board.holes.items():
        dx, dy = nearest_wall_direction(hole, flat_half_w, flat_half_h, OUTER_CORNER_R - BACK_EDGE_R)
        # distance to the flat bottom's edge along the nearest-wall direction
        lo, hi = 0.0, 100.0
        for _ in range(60):
            mid = (lo + hi) / 2
            if inside_rounded_rect(Point(hole.x + dx * mid, hole.y + dy * mid), flat_half_w, flat_half_h, OUTER_CORNER_R - BACK_EDGE_R):
                lo = mid
            else:
                hi = mid
        if lo < SCREW_HEAD_D / 2 + SCREW_HEAD_FLAT_MARGIN:
            raise ValueError(f"{ref}: screw head is {lo - SCREW_HEAD_D / 2:.2f}mm from the curve, BACK_EDGE_R {BACK_EDGE_R} is too big")

    seat_z = screw_seat_z()
    _, _, back_floor, _ = z_levels()
    if seat_z >= -PCB_T or seat_z <= lowest:
        raise ValueError(f"screw length {SCREW_LEN} puts the head seat at z={seat_z:.2f}, outside the back standoff")
    cavity = back_cavity.bounding_box()
    for hole in board.holes.values():
        dx, dy = nearest_wall_direction(hole, cavity.max.X, cavity.max.Y, OUTER_CORNER_R - WALL)
        # one round end on the hole, the other far outside, so the post runs straight into the wall
        reach = math.hypot(cavity.size.X, cavity.size.Y)
        along = Pos(hole.x + dx * reach / 2, hole.y + dy * reach / 2)
        angle = math.degrees(math.atan2(dy, dx))
        standoff = Pos(0, 0, lowest) * extrude(along * SlotCenterToCenter(reach, BACK_STANDOFF_D, rotation=angle), -PCB_T - lowest)
        standoff += Pos(0, 0, lowest) * extrude(along * SlotCenterToCenter(reach, HEAD_COLLAR_D, rotation=angle), back_floor - lowest)
        if seat_z > back_floor:
            standoff += Pos(hole.x, hole.y, back_floor) * Cone(HEAD_COLLAR_D / 2, BACK_STANDOFF_D / 2, seat_z - back_floor, align=(Align.CENTER, Align.CENTER, Align.MIN))
        # clipped to the outer body: near the corners the curved back is lower than the standoff's footprint
        shell += standoff & back_outer
        shell -= Pos(hole.x, hole.y, lowest - 1) * Cylinder(SCREW_CLEARANCE_D / 2, -lowest + 2, align=(Align.CENTER, Align.CENTER, Align.MIN))
        shell -= Pos(hole.x, hole.y, lowest - 1) * Cylinder(SCREW_HEAD_D / 2, seat_z - lowest + 1, align=(Align.CENTER, Align.CENTER, Align.MIN))

    return shell - side_openings(board, Half.BACK)


def flange_bottom_z():
    return FRONT_INNER_HEIGHT - FLANGE_GAP - FLANGE_T


def cap(button: Button):
    _, top, _, _ = z_levels()
    fb = flange_bottom_z()
    body = Pos(0, 0, fb) * extrude(button.profile(0.0), top + CAP_PROTRUDE - fb)
    body = fillet(body.edges().group_by(Axis.Z)[-1], CAP_TOP_FILLET)
    result = body + Pos(0, 0, fb) * extrude(button.profile(FLANGE_W), FLANGE_T)
    for sw in button.presses:
        switch_top = SWITCH_HEIGHT[sw.kind] + PLUNGER_GAP
        if switch_top > fb:
            raise ValueError(f"{sw.ref}: switch top {switch_top} is above the cap flange {fb}")
        result += Pos(sw.at.x, sw.at.y, switch_top) * Cylinder(NUB_D / 2, fb - switch_top + 0.01, align=(Align.CENTER, Align.CENTER, Align.MIN))
    for p in button.pivots:
        pivot = Pos(p.x, p.y, 0) * Cylinder(DPAD_PIVOT_D / 2, fb + 0.01, align=(Align.CENTER, Align.CENTER, Align.MIN))
        result += fillet(pivot.edges().group_by(Axis.Z)[0], DPAD_PIVOT_D / 2 * 0.8)
    return result


def clipped_to(rect: Rect, outline: Rect) -> Rect:
    """Parts overhanging the board edge (USB, slide switch knob) go through dedicated openings, so only the on-board part is checked."""
    return Rect(max(rect.x0, outline.x0), max(rect.y0, outline.y0), min(rect.x1, outline.x1), min(rect.y1, outline.y1))


def check_parts_fit(board: Board, front, back):
    _, _, back_floor, _ = z_levels()
    bodies = []
    for k in board.keepouts:
        if k.side != "back":
            continue
        r = clipped_to(k.rect, board.outline)
        height = BACK_PART_HEIGHT_OVERRIDES.get(k.ref, BACK_PARTS_HEIGHT)
        bodies.append((f"{k.ref} ({height}mm)", back, Pos(r.cx, r.cy, -PCB_T) * Box(r.w, r.h, height, align=(Align.CENTER, Align.CENTER, Align.MAX))))
    cell = battery_cell(board)
    bodies.append(("battery", back, Pos(cell.cx, cell.cy, -PCB_T - BATTERY_TAPE_T) * Box(cell.w, cell.h, BATTERY_T, align=(Align.CENTER, Align.CENTER, Align.MAX))))
    p = panel_rect(board)
    bodies.append(("display panel", front, Pos(p.cx, p.cy, DISPLAY_SUPPORT_H) * Box(p.w, p.h, PANEL_T, align=(Align.CENTER, Align.CENTER, Align.MIN))))
    t = board.touch.outline
    bodies.append(("touch panel", front, Pos(t.cx, t.cy, PANEL_TOP) * Box(t.w, t.h, TOUCH_T, align=(Align.CENTER, Align.CENTER, Align.MIN))))
    plate_bottom = z_levels()[0]
    # taped to the plate's underside, hanging toward the board
    bodies.append(("speaker", front, Pos(board.speaker.x, board.speaker.y, plate_bottom - SPEAKER_TAPE_T) * Cylinder(board.speaker_r, SPEAKER_HEIGHT, align=(Align.CENTER, Align.CENTER, Align.MAX))))
    problems = [f"{name} intersects the {'front' if shell is front else 'back'} shell" for name, shell, body in bodies if (body & shell).volume > 1e-3]
    if problems:
        raise ValueError("part fit problems:\n  " + "\n  ".join(problems))


def check_caps_fit(named_caps: dict, front):
    problems = []
    names = list(named_caps)
    for i, a in enumerate(names):
        if (named_caps[a] & front).volume > 1e-3:
            problems.append(f"cap {a} intersects the front shell")
        for b in names[i + 1:]:
            if (named_caps[a] & named_caps[b]).volume > 1e-3:
                problems.append(f"caps {a} and {b} overlap")
    if problems:
        raise ValueError("cap fit problems:\n  " + "\n  ".join(problems))


def print_oriented_upside_down(shape):
    # exact matrix instead of Rot(180, 0, 0): sin(180deg) noise tilts flat faces by ~1e-16, and after moving them to z=0
    # slicers' triangle-intersection checks flag coplanar neighbours as intersecting
    flip = gp_Trsf()
    flip.SetValues(1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, shape.bounding_box().max.Z)
    return shape.__class__(BRepBuilderAPI_Transform(shape.wrapped, flip, True).Shape())


def laid_out_in_rows(parts: list, gap: float, row_w: float) -> list:
    """Shelf-pack print-oriented parts on the XY plane: tallest (in Y) first, rows no wider than row_w."""
    placed = []
    x = y = row_h = 0.0
    for part in sorted(parts, key=lambda p: p.bounding_box().size.Y, reverse=True):
        bb = part.bounding_box()
        if x > 0 and x + bb.size.X > row_w:
            x, y, row_h = 0.0, y - row_h - gap, 0.0
        placed.append(Pos(x - bb.min.X, y - bb.max.Y, 0) * part)
        x += bb.size.X + gap
        row_h = max(row_h, bb.size.Y)
    return placed


def sprued_caps(caps_printed: list):
    """Print-oriented caps joined into one body: print services reject files with several bodies.

    The bars run center to center at flange height, so the snapped-off stubs end up hidden under the plate.
    In print orientation the flange is the far end of each cap, so the bars are short bridges between them.
    """
    _, top, _, _ = z_levels()
    flange_z0 = top + CAP_PROTRUDE - flange_bottom_z() - FLANGE_T
    placed = laid_out_in_rows(caps_printed, CAPS_GAP, CAPS_ROW_W)
    # the bars are thicker than the flange, growing toward the cap top so the flange's switch side stays clean
    bar_z0 = flange_z0 + FLANGE_T - SPRUE_T
    bars = []
    for a, b in zip(placed, placed[1:]):
        ca, cb = a.bounding_box().center(), b.bounding_box().center()
        length = math.hypot(cb.X - ca.X, cb.Y - ca.Y)
        bar = Box(length, SPRUE_W, SPRUE_T, align=(Align.MIN, Align.CENTER, Align.MIN))
        bars.append(Pos(ca.X, ca.Y, bar_z0) * Rot(0, 0, math.degrees(math.atan2(cb.Y - ca.Y, cb.X - ca.X))) * bar)
    # bars only bridge the gaps: inside a cap's footprint the extra thickness would stay stuck to its flange
    footprints = []
    for c in placed:
        flange = c & Pos(0, 0, flange_z0) * Box(1000, 1000, FLANGE_T, align=(Align.CENTER, Align.CENTER, Align.MIN))
        outline = flange.faces().sort_by(Axis.Z)[0]
        footprints.append(Pos(0, 0, bar_z0 - 1) * extrude(Plane.XY * outline.moved(Pos(0, 0, -outline.center().Z)), SPRUE_T + 2))
    result = Compound(placed) + (Compound(bars) - Compound(footprints))
    if len(result.solids()) != 1:
        raise ValueError(f"sprued caps came out as {len(result.solids())} bodies")
    return result


def main():
    board = parse_board(HERE / "board.json")
    check_front_stack()
    check_clearances(board)
    front_outer, back_outer, back_cavity, inner_profile = shell_blank(board)
    OUT.mkdir(exist_ok=True)

    back = back_shell(board, back_outer, back_cavity)
    # rim on the bed: the outside prints clean, supports only go inside the cavity under the floor
    export_stl(print_oriented_upside_down(back), OUT / "back.stl")

    pcb = Pos(0, 0, -PCB_T) * extrude(RectangleRounded(board.outline.w, board.outline.h, board.corner_radius), PCB_T)
    for style in DpadStyle:
        button_set = buttons(board, style)
        check_touch_fits(board, button_set)
        front = front_shell(board, front_outer, inner_profile, button_set)
        check_parts_fit(board, front, back)
        named_caps = {b.name: cap(b) for b in button_set}
        check_caps_fit(named_caps, front)
        button_caps = Compound(list(named_caps.values()))
        front_printed = print_oriented_upside_down(front)
        caps_printed = [print_oriented_upside_down(c) for c in named_caps.values()]
        export_stl(front_printed, OUT / f"front_dpad-{style.value}.stl")
        export_stl(sprued_caps(caps_printed), OUT / f"caps_dpad-{style.value}.stl")
        export_step(Compound([front, back, button_caps, pcb]), OUT / f"assembly_dpad-{style.value}.step")

    _, top, _, bottom = z_levels()
    size = back_outer.bounding_box().size
    print(f"case {size.X:.1f} x {size.Y:.1f} x {top - back.bounding_box().min.Z:.1f} mm")
    print(f"caps stick out {CAP_PROTRUDE} mm")
    tail = board.touch.tail
    print(f"touch {top - PANEL_TOP - TOUCH_T:.2f} mm below the top; tail drops at x {tail.x0:.2f}..{tail.x1:.2f}, y {tail.y1:.2f}")
    print(f"display on {DISPLAY_SUPPORT_H:.2f} mm supports; battery taped to the board")
    print(f"screws: M2x{SCREW_LEN:g} from the back, M2 heat-set inserts <= {INSERT_DEPTH - 0.3:.1f} mm long")


if __name__ == "__main__":
    main()
