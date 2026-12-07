# /// script
# requires-python = ">=3.10"
# dependencies = ["build123d"]
# ///
"""Simple STEP bodies for the picopico footprints that have no vendor model.

    uv run scripts/models3d.py

Each model is drawn in its footprint's coordinates (x right, y up = KiCad -y, z up from the board), so the footprints
reference them with zero offset. Sizes come from the parts' datasheets.
"""
from dataclasses import dataclass
from pathlib import Path

from build123d import Align, Box, Color, Compound, Cylinder, Pos, Rot, export_step, fillet, Axis

OUT = Path(__file__).parent.parent / "picopico.3dshapes"
BOTTOM = (Align.CENTER, Align.CENTER, Align.MIN)
# flex in kapton orange, so the tail's path stands out against the board and the parts in the 3D view
FLEX = Color(0.9, 0.45, 0.1)
GLASS = Color(0.12, 0.14, 0.2)
ACTIVE = Color(0.02, 0.02, 0.02)
TOUCH = Color(0.75, 0.8, 0.85)


def colored(*parts):
    """One model from (shape, colour) pairs: export_step writes each child's colour into the STEP."""
    children = []
    for shape, color in parts:
        shape.color = color
        children.append(shape)
    return Compound(children=children)


@dataclass(frozen=True)
class Model:
    name: str
    build: object


def evqq2():
    # Panasonic EVQ-Q2x01W (H = 2.0): 6.5 x 6.0 body 1.8 tall, 3.0 plunger to H; footprint Fab centres the body at (-0.338, 0.202)
    body = Pos(-0.338, -0.202, 0) * Box(6.5, 6.0, 1.8, align=BOTTOM)
    plunger = Pos(-0.338, -0.202, 1.8) * Cylinder(1.5, 0.2, align=BOTTOM)
    return body + plunger


def slide_switch():
    # C&K OS102011MA1QN1 (right angle): 8.6 x 4.4 x 4.7 body, 2.0 x 1.2 knob sticking out 4.0, centred 2.6 above the board
    body = Pos(4.3, -2.2, 0) * Box(8.6, 4.4, 4.7, align=BOTTOM)
    knob = Pos(6.61, -6.45, 2.0) * Box(2.0, 4.0, 1.2, align=BOTTOM)
    return body + knob


def usb_c():
    # G-Switch GT-USB-7107B: through-hole, on-board, 8.94 x 9.17 x 3.46 shell, mouth at footprint +y (board edge)
    shell = Pos(0, -1.845, 0) * Box(8.94, 9.17, 3.46, align=BOTTOM)
    return fillet(shell.edges().filter_by(Axis.Y), 1.2)


def speaker_box():
    # 20 x 10 box speaker lying face-up; leads leave the right end toward the pads
    return Box(20.0, 10.0, 3.0, align=BOTTOM)


def speaker_round():
    # 14mm round speaker, 3 thick, hanging from the front plate's underside (case.py's FRONT_INNER_HEIGHT 3.25) on its
    # 0.2 tape
    return Pos(0, 0, 0.05) * Cylinder(7.0, 3.0, align=BOTTOM)


def stp0177b_panel():
    # STP0177B-128160: 34 x 45.83 x 2.25 glass on supports 0.2 taller than the 2.0 ZIF, flex edge at footprint +y (KiCad -y);
    # 28.03 x 35.04 active area 2.83 from the far edge; the 0.3 tail wraps round the flex edge and runs back under the
    # glass into the ZIF, whose mouth faces the flex edge at footprint y -10.085
    glass_z = 2.2
    glass = Pos(0, 0, glass_z) * Box(34.0, 45.83, 2.25, align=BOTTOM)
    active = Pos(0, -2.565, glass_z + 2.25) * Box(28.03, 35.04, 0.02, align=BOTTOM)
    fold_y = 45.83 / 2 + 0.5
    under = Pos(0, (fold_y - 10.085) / 2, 0.9) * Box(7.5, fold_y + 10.085, 0.3, align=BOTTOM)
    fold = Pos(0, fold_y, 0.9) * Box(7.5, 0.3, glass_z + 1.0 - 0.9, align=BOTTOM)
    return colored((glass, GLASS), (active, ACTIVE), (under + fold, FLEX))


def stp0177b_panel_back():
    # same panel on supports of case.py's DISPLAY_SUPPORT_H; the flex U-folds flat under the glass at the flex edge
    # (footprint +y here), the 25.6 wide section lying off-centre, and the 7.5 tail drops through the slot at y 10.015
    # and runs along the back to the ZIF mouth at y -3.085
    glass_z = 0.85
    edge_y = 45.83 / 2
    slot_y = 10.015
    mouth_y = -3.085
    flex_t = 0.3
    glass = Pos(0, 0, glass_z) * Box(34.0, 45.83, 2.25, align=BOTTOM)
    active = Pos(0, -2.565, glass_z + 2.25) * Box(28.03, 35.04, 0.02, align=BOTTOM)
    fold = Pos(0, edge_y + 0.3, 0) * Box(7.5, flex_t, glass_z + 1.0, align=BOTTOM)
    wide = Pos(2.54, edge_y - 4.3, 0.1) * Box(25.6, 8.6, flex_t, align=BOTTOM)
    under = Pos(0, (edge_y - 8.6 + slot_y) / 2, 0.1) * Box(7.5, edge_y - 8.6 - slot_y, flex_t, align=BOTTOM)
    drop = Pos(0, slot_y, -1.6 - flex_t) * Box(7.5, flex_t, 1.6 + flex_t + 0.4, align=BOTTOM)
    back = Pos(0, (slot_y + mouth_y) / 2, -1.6 - flex_t) * Box(7.5, slot_y - mouth_y, flex_t, align=BOTTOM)
    return colored((glass, GLASS), (active, ACTIVE), (fold + wide + under + drop + back, FLEX))


def battery_pouch():
    # 26 x 45 x 7 LiPo pouch taped to the back of the board on case.py's BATTERY_TAPE_T 0.3; pouch cells are soft and
    # rounded along every edge, so a filleted block is as close as the case's fit needs
    cell = Pos(0, 0, 0.3) * Box(26.0, 45.0, 7.0, align=BOTTOM)
    return fillet(cell.edges(), 1.5)


def touch_tail():
    # ER-TP018-2: 33.73 x 43.32 x 1.1 touch stuck on the display (top at case.py's PANEL_TOP 3.15), tail-up; footprint
    # origin is the pad centre, 1.35 in from where the tail leaves the glass edge. The tail drops past the edge and folds
    # back onto the pads
    glass = Pos(-11.45, -20.31, 3.15) * Box(33.73, 43.32, 1.1, align=BOTTOM)
    drop = Pos(0, 1.8, 0) * Box(3.6, 0.1, 4.0, align=BOTTOM)
    flat = Pos(0, 0.3, 0) * Box(3.6, 3.0, 0.1, align=BOTTOM)
    return colored((glass, TOUCH), (drop + flat, FLEX))


MODELS = [
    Model("evqq2_compact", evqq2),
    Model("switch_slide_OS102011MA1QN1", slide_switch),
    Model("USB-C-TH_GT-USB-7107B", usb_c),
    Model("Speaker_Box_20x10", speaker_box),
    Model("Speaker_Round_14mm", speaker_round),
    Model("LCD_1.8in_STP0177B_FH12-14S", stp0177b_panel),
    Model("LCD_1.8in_STP0177B_FH12-14S_Back", stp0177b_panel_back),
    Model("Touch_ER-TP018-2_Tail", touch_tail),
    Model("Battery_LiPo_26x45x7", battery_pouch),
]


def main():
    OUT.mkdir(exist_ok=True)
    for m in MODELS:
        export_step(m.build(), OUT / f"{m.name}.step")
        print("wrote", m.name)


if __name__ == "__main__":
    main()
