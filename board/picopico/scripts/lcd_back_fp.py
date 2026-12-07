"""J2 variant: panel on the front, its flex U-folded flat under the glass, the narrow tail down a slot to an FH12-14S
ZIF on the back. Derived from LCD_1.8in_STP0177B_FH12-14S (flex edge at footprint -y, glass centred on the origin).

    python3 scripts/lcd_back_fp.py
"""
from pathlib import Path

import pcbnew

LIB = str(Path(__file__).resolve().parent.parent / "picopico.pretty")
GLASS_H = 45.83
EDGE_Y = -GLASS_H / 2
WIDE_L = 8.6
WIDE_W = 25.6
# the wide section sits off-centre: 1.67 from one glass side, 6.75 from the other (drawing, flex end at the bottom)
WIDE_X = (6.75 - 1.67) / 2
TAIL_W = 7.5
SLOT_W = TAIL_W + 1.1
SLOT_L = 1.6
SLOT_Y = EDGE_Y + WIDE_L + 3.5 + SLOT_L / 2
# where the ZIF mouth lands, measured from the glass edge along the board. The measured 35 tail (drawing: 36.75 +-0.5)
# spends ~2 on the U-fold under the glass, ~2.5 dropping through the slot with its two bends and a measured 2.5 of its
# 3.5 stiffened end inside the FH12, leaving 28. Set 2 short: bends never come out as tight as drawn, and a long tail
# only bows on the back while a short one doesn't reach the contacts
MOUTH_FROM_EDGE = 26.0
OLD_MOUTH_Y = 10.13

fp = pcbnew.FootprintLoad(LIB, "LCD_1.8in_STP0177B_FH12-14S")
dy = pcbnew.FromMM(EDGE_Y + MOUTH_FROM_EDGE - OLD_MOUTH_Y)
to_back = {pcbnew.F_SilkS: pcbnew.B_SilkS, pcbnew.F_Fab: pcbnew.B_Fab, pcbnew.F_CrtYd: pcbnew.B_CrtYd}
back_cu = pcbnew.LSET()
for layer in (pcbnew.B_Cu, pcbnew.B_Paste, pcbnew.B_Mask):
    back_cu.AddLayer(layer)

for p in fp.Pads():
    p.Move(pcbnew.VECTOR2I(0, dy))
    p.SetLayerSet(back_cu)

zif_zone = lambda bb: pcbnew.ToMM(bb.GetTop()) > 6.9 and abs(pcbnew.ToMM(bb.GetLeft())) < 7
for g in list(fp.GraphicalItems()):
    if g.GetClass() in ("FP_TEXT", "PCB_TEXT"):
        if "tail folds under" in g.GetText():
            g.SetText("STP0177B: flex edge, tail U-folds under the glass and drops through the slot")
        continue
    bb = g.GetBoundingBox()
    if g.GetLayer() == pcbnew.F_Fab and g.GetShapeStr() == "Rect" and pcbnew.ToMM(bb.GetWidth()) < 9:
        # the old tail outline
        fp.Remove(g)
        continue
    if zif_zone(bb) and g.GetLayer() in to_back:
        g.Move(pcbnew.VECTOR2I(0, dy))
        g.SetLayer(to_back[g.GetLayer()])


def rect(layer, x0, y0, x1, y1, width):
    r = pcbnew.FP_SHAPE(fp, pcbnew.SHAPE_T_RECT)
    r.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(x0), pcbnew.FromMM(y0)))
    r.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(x1), pcbnew.FromMM(y1)))
    r.SetLayer(layer)
    r.SetWidth(pcbnew.FromMM(width))
    r.SetLocalCoord()
    fp.Add(r)


mouth_y = EDGE_Y + MOUTH_FROM_EDGE
# folded under the glass the wide section lies flat, mirrored in y but not in x
rect(pcbnew.F_Fab, WIDE_X - WIDE_W / 2, EDGE_Y, WIDE_X + WIDE_W / 2, EDGE_Y + WIDE_L, 0.1)
rect(pcbnew.F_Fab, -TAIL_W / 2, EDGE_Y + WIDE_L, TAIL_W / 2, SLOT_Y, 0.1)
rect(pcbnew.B_Fab, -TAIL_W / 2, SLOT_Y, TAIL_W / 2, mouth_y, 0.1)
# nothing but the folded flex and the tape fits under the glass
rect(pcbnew.F_CrtYd, -34.0 / 2 - 0.25, -GLASS_H / 2 - 0.25, 34.0 / 2 + 0.25, GLASS_H / 2 + 0.25, 0.05)
# the ZIF's courtyard and the tail's path from the slot to it become one outline: KiCad rejects overlapping courtyards
zif_lines = [g for g in fp.GraphicalItems() if g.GetLayer() == pcbnew.B_CrtYd]
# from the line ends: a bounding box would include the stroke width
ends = [p for g in zif_lines for p in (g.GetStart(), g.GetEnd())]
for g in zif_lines:
    fp.Remove(g)
zx0, zx1 = pcbnew.ToMM(min(p.x for p in ends)), pcbnew.ToMM(max(p.x for p in ends))
zy0, zy1 = pcbnew.ToMM(min(p.y for p in ends)), pcbnew.ToMM(max(p.y for p in ends))
tx, ty0 = SLOT_W / 2 + 0.25, SLOT_Y - SLOT_L / 2 - 0.25
if not (zx0 < -tx and tx < zx1 and ty0 < zy0 < mouth_y < zy1):
    raise SystemExit(f"tail path {-tx}..{tx} x {ty0}..{mouth_y} doesn't run into the ZIF courtyard {zx0},{zy0} {zx1},{zy1}")
back_courtyard = [(-tx, ty0), (tx, ty0), (tx, zy0), (zx1, zy0), (zx1, zy1), (zx0, zy1), (zx0, zy0), (-tx, zy0)]

slot = pcbnew.PAD(fp)
slot.SetAttribute(pcbnew.PAD_ATTRIB_NPTH)
slot.SetShape(pcbnew.PAD_SHAPE_OVAL)
slot.SetDrillShape(pcbnew.PAD_DRILL_SHAPE_OBLONG)
slot.SetSize(pcbnew.VECTOR2I(pcbnew.FromMM(SLOT_W), pcbnew.FromMM(SLOT_L)))
slot.SetDrillSize(pcbnew.VECTOR2I(pcbnew.FromMM(SLOT_W), pcbnew.FromMM(SLOT_L)))
npth = pcbnew.LSET.AllCuMask()
npth.AddLayer(pcbnew.F_Mask)
npth.AddLayer(pcbnew.B_Mask)
slot.SetLayerSet(npth)
slot.SetNumber("")
slot.SetPosition(pcbnew.VECTOR2I(0, pcbnew.FromMM(SLOT_Y)))
slot.SetLocalCoord()
fp.Add(slot)

name = "LCD_1.8in_STP0177B_FH12-14S_Back"
fp.SetFPID(pcbnew.LIB_ID("picopico", name))
fp.Value().SetText(name)
fp.SetDescription("STP0177B-128160 1.8in ST7735S panel (34x45.83) on foam tape, its flex U-folded under the glass and the "
                  "14p 0.5mm tail dropping through a slot to a Hirose FH12-14S ZIF on the back")
pcbnew.FootprintSave(LIB, fp)
print("slot y", round(SLOT_Y, 3), "mouth y", round(mouth_y, 3), "zif shift", round(pcbnew.ToMM(dy), 3))

path = f"{LIB}/{name}.kicad_mod"
text = open(path).read()
# written as text: this pcbnew's FP_SHAPE polygons don't keep their points through SetLocalCoord, and its model
# objects are copies whose edits never reach the saved file
poly = "".join(f" (xy {x:.3f} {y:.3f})" for x, y in back_courtyard)
i = text.index("\n  (pad ")
text = text[:i] + f'\n  (fp_poly (pts{poly})\n    (stroke (width 0.05) (type solid)) (fill none) (layer "B.CrtYd"))' + text[i:]
text = text.replace('${KIPRJMOD}/picopico.3dshapes/LCD_1.8in_STP0177B_FH12-14S.step"', '${KIPRJMOD}/picopico.3dshapes/LCD_1.8in_STP0177B_FH12-14S_Back.step"')
i = text.index('Hirose_FH12-14S-0.5SH_1x14-1MP_P0.50mm_Horizontal.step"')
zif_y = -(11.985 + pcbnew.ToMM(dy))
text = text[:i] + text[i:].replace("(offset (xyz 0 -11.985 0))", f"(offset (xyz 0 {zif_y:.3f} -1.6))", 1).replace("(rotate (xyz 0 0 180))", "(rotate (xyz 180 0 0))", 1)
open(path, "w").write(text)
