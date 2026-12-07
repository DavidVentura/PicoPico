"""Landscape layout: display centred on the front, its ZIF on the back, battery taped to the back of the left half with
nothing under it. Only the parts this layout moved; everything else keeps its place on the board.

    python3 scripts/place.py picopico.kicad_pcb scripts/layout_landscape.py [--save]
"""
from place import Placement, Side

F, B = Side.FRONT, Side.BACK
DPAD_SHIFT = -2.0

# case coordinates: origin at the board centre, y up
LAYOUT = {
    # d-pad follows the display left so the cross keeps its wall to the touch opening
    "SW_T1": Placement(-33.88 + DPAD_SHIFT, -0.67, 45, F), "SW_L1": Placement(-27.65 + DPAD_SHIFT, 5.02, -45, F),
    "SW_B1": Placement(-21.62 + DPAD_SHIFT, -0.95, -135, F), "SW3": Placement(-27.89 + DPAD_SHIFT, -6.64, 135, F),
    # touch tail pads follow the touch, which follows the display's active area
    "J5": Placement(11.15, 21.82, 0, F),
    # the cell's long side fills the left half's height, so USB comes in through the left wall, low, where the front
    # has no d-pad pads for its through-hole pins to land on, and the slide switch keeps the upper part of that wall
    # with a strip of wall between the two openings
    "J3": Placement(-39.362, -11.8, 90, B), "SW1": Placement(-38.69, 5.7, 90, B),
    "R30": Placement(-30.4, -14.85, 0, F), "R31": Placement(-25.3, -14.85, 0, F),
    # power path in the strip left of the cell, around the slide switch
    "Q4": Placement(-35.6, 12.0, 90, B), "D2": Placement(-36.5, 16.0, 0, B), "TP1": Placement(-39.5, 2.5, 0, B),
    "R32": Placement(-36.0, -3.0, 90, B), "C8": Placement(-39.5, -3.0, 90, B),
    # the cell itself (board only, for the 3D view), centred in the battery rule area as case.py centres it
    "BAT1": Placement(-19.85, -3.1, 0, B),
    # charger in the strip above the cell. The battery plug's mouth faces the corner so the mated plug stays in the
    # strip and the leads come round its end down to the cell
    "BT1": Placement(-26.1, 22.9, 90, B), "U5": Placement(-19.8, 22.9, 0, B),
    "C9": Placement(-12.6, 24.3, 0, B), "R10": Placement(-12.6, 21.5, 0, B),
    # the battery divider above the ZIF, next to the module
    "C5": Placement(-3.0, 12.6, 0, B),
    "R24": Placement(7.2, 23.0, 90, B), "R25": Placement(9.7, 23.0, 90, B), "C10": Placement(12.2, 23.0, 90, B),
    # flashing pads in the open space above the ZIF, clear of the cell and the display's tail
    "TP2": Placement(-4.4, 7.6, 0, B), "TP4": Placement(-1.2, 7.6, 0, B), "TP3": Placement(2.0, 7.6, 0, B),
    # backlight driver beside the ZIF's LED pins (the +x end, seen from the front)
    "R29": Placement(7.9, 7.0, 90, B), "Q3": Placement(11.3, 8.8, 0, B),
    "R27": Placement(11.8, 4.6, 0, B), "R28": Placement(11.5, 1.6, 0, B),
    # buck and RTC below the ZIF, right of the tail
    "U3": Placement(10.0, -17.0, 0, B), "C1": Placement(6.0, -17.0, 90, B), "L1": Placement(15.5, -17.0, 0, B),
    "C2": Placement(15.5, -22.0, 0, B), "R18": Placement(9.0, -22.0, 0, B), "R19": Placement(9.0, -24.6, 0, B),
    "U6": Placement(10.0, -8.0, 0, B), "Y1": Placement(15.8, -8.0, 90, B), "C14": Placement(10.0, -2.6, 0, B),
}
