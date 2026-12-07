"""picopico:LCD_1.77in_FH12-10S: FH12 ZIF under the panel, glass outline on silk (origin = glass center, flex side at -y)."""
import sys
import pcbnew

GLASS_W, GLASS_H = 32.0, 44.0
# the tail folds back under the panel; its stiffener ends up ~11mm in from the glass edge
ZIF_ENTRY_FROM_EDGE = 11.0
FH12_ENTRY_Y = 4.55

lib = sys.argv[1]
fp = pcbnew.FootprintLoad("/usr/share/kicad/footprints/Connector_FFC-FPC.pretty", "Hirose_FH12-10S-0.5SH_1x10-1MP_P0.50mm_Horizontal")
origin = pcbnew.VECTOR2I(0, 0)
half = pcbnew.EDA_ANGLE(180, pcbnew.DEGREES_T)
shift = pcbnew.VECTOR2I(0, pcbnew.FromMM(-GLASS_H / 2 + ZIF_ENTRY_FROM_EDGE + FH12_ENTRY_Y))
for item in list(fp.Pads()) + list(fp.GraphicalItems()):
    item.Rotate(origin, half)
    item.Move(shift)
for text in (fp.Reference(), fp.Value()):
    text.SetPos(pcbnew.VECTOR2I(0, pcbnew.FromMM(GLASS_H / 2 - 3)))
    text.SetTextAngle(pcbnew.EDA_ANGLE(0, pcbnew.DEGREES_T))
fp.Value().SetLayer(pcbnew.F_Fab)
fp.Value().SetText("LCD_1.77in_FH12-10S")
model = fp.Models()[0]
model.m_Rotation.z = 180
# 3D offsets are y-up
model.m_Offset.y = -pcbnew.ToMM(shift.y)

def rect(layer, w, h, width):
    r = pcbnew.FP_SHAPE(fp, pcbnew.SHAPE_T_RECT)
    r.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(-w / 2), pcbnew.FromMM(-h / 2)))
    r.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(w / 2), pcbnew.FromMM(h / 2)))
    r.SetLayer(layer)
    r.SetWidth(pcbnew.FromMM(width))
    r.SetLocalCoord()
    fp.Add(r)

rect(pcbnew.F_SilkS, GLASS_W, GLASS_H, 0.12)
rect(pcbnew.F_Fab, GLASS_W, GLASS_H, 0.1)
note = pcbnew.FP_TEXT(fp)
note.SetText("panel glass, flex folds under to the ZIF")
note.SetLayer(pcbnew.F_Fab)
note.SetPos(pcbnew.VECTOR2I(0, 0))
note.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(1), pcbnew.FromMM(1)))
note.SetLocalCoord()
fp.Add(note)
fp.SetFPID(pcbnew.LIB_ID("picopico", "LCD_1.77in_FH12-10S"))
fp.SetDescription("1.77in ST7735 panel (32x44 glass) with its tail folded under into a Hirose FH12-10S ZIF")
pcbnew.FootprintSave(lib, fp)
