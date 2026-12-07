"""Place the v3 parts in case coordinates (origin board center, y up), outline + battery rule area, then check."""
import sys
import pcbnew

PCB = sys.argv[1]
CX, CY = 150.0, 100.0
W, H, R = 84.31, 52.08, 5.0
HOLE_INSET_X, HOLE_INSET_Y = 3.75, 3.75
BATTERY = (-34.6, -21.4, 13.8, 14.0)
BACK_STANDOFF_R = 3.35
FRONT_BOSS_R = 2.85

b = pcbnew.LoadBoard(PCB)
fps = {f.GetReference(): f for f in b.GetFootprints()}


def P(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(CX + x), pcbnew.FromMM(CY - y))


def case_xy(v):
    return pcbnew.ToMM(v.x) - CX, CY - pcbnew.ToMM(v.y)


def layer_box(f, kind):
    lid = {"CrtYd": (pcbnew.F_CrtYd, pcbnew.B_CrtYd), "Fab": (pcbnew.F_Fab, pcbnew.B_Fab), "SilkS": (pcbnew.F_SilkS, pcbnew.B_SilkS)}[kind][1 if f.IsFlipped() else 0]
    items = [g for g in f.GraphicalItems() if g.GetLayer() == lid and g.GetClass() not in ("PCB_TEXT", "FP_TEXT")]
    bb = items[0].GetBoundingBox()
    for g in items[1:]:
        bb.Merge(g.GetBoundingBox())
    x0, y1 = case_xy(pcbnew.VECTOR2I(bb.GetLeft(), bb.GetTop()))
    x1, y0 = case_xy(pcbnew.VECTOR2I(bb.GetRight(), bb.GetBottom()))
    return x0, y0, x1, y1


def place(ref, x, y, rot, side="F"):
    f = fps[ref]
    if f.IsFlipped() != (side == "B"):
        f.Flip(f.GetPosition(), False)
    f.SetOrientationDegrees(rot)
    f.SetPosition(P(x, y))


def align(ref, kind, *, x0=None, x1=None, y0=None, y1=None, cx=None, cy=None):
    """Shift a placed footprint so its layer bbox edge/center lands on the given case coordinate."""
    bx0, by0, bx1, by1 = layer_box(fps[ref], kind)
    dx = dy = 0.0
    if x0 is not None: dx = x0 - bx0
    if x1 is not None: dx = x1 - bx1
    if cx is not None: dx = cx - (bx0 + bx1) / 2
    if y0 is not None: dy = y0 - by0
    if y1 is not None: dy = y1 - by1
    if cy is not None: dy = cy - (by0 + by1) / 2
    px, py = case_xy(fps[ref].GetPosition())
    fps[ref].SetPosition(P(px + dx, py + dy))


def pad_xy(ref, num):
    return [case_xy(p.GetPosition()) for p in fps[ref].Pads() if p.GetNumber() == num][0]


hw, hh = W / 2, H / 2
# ---- battery rule area: only low parts under the cell (case.py checks their heights), copper may run under it
# reuse the existing area: removing zones through SWIG breaks later type lookups in KiCad 7
existing = [b.GetArea(i) for i in range(b.GetAreaCount()) if b.GetArea(i).GetZoneName() == "battery"]
zone = existing[0] if existing else pcbnew.ZONE(b)
zone.SetIsRuleArea(True)
zone.SetZoneName("battery")
zone.SetLayer(pcbnew.B_Cu)
zone.SetDoNotAllowFootprints(False)
zone.SetDoNotAllowTracks(False)
zone.SetDoNotAllowVias(False)
# front parts' locating bosses don't reach through the board
zone.SetDoNotAllowPads(False)
zone.SetDoNotAllowCopperPour(False)
bx0, by0, bx1, by1 = BATTERY
chain = pcbnew.SHAPE_LINE_CHAIN()
for x, y in ((bx0, by0), (bx1, by0), (bx1, by1), (bx0, by1)):
    chain.Append(P(x, y))
chain.SetClosed(True)
poly = pcbnew.SHAPE_POLY_SET()
poly.AddOutline(chain)
zone.SetOutline(poly)
if not existing:
    b.Add(zone)

# ---- holes
# H1 drops below the module's antenna keepout band and the decoupling at the module's 3V3 pin, but stays clear of SW6's
# courtyard on the front
H1_Y = 9.15
holes = {"H1": (hw - HOLE_INSET_X, H1_Y), "H2": (-hw + HOLE_INSET_X, hh - HOLE_INSET_Y),
         "H3": (-hw + HOLE_INSET_X, -hh + HOLE_INSET_Y), "H5": (hw - HOLE_INSET_X, -hh + HOLE_INSET_Y)}
for ref, (x, y) in holes.items():
    place(ref, x, y, 0)

# ---- front: same spots as v2, the case front is built around them
FRONT = {
    "SW3": (-27.889, -6.64, 135), "SW5": (26.303, -2.251, 90), "SW6": (34.395, 1.305, 90),
    "SW7": (-23.926, -18.58, 180), "SW8": (-31.162, -18.58, 180),
    "SW_B1": (-21.622, -0.947, -135), "SW_L1": (-27.654, 5.023, -45), "SW_T1": (-33.884, -0.671, 45),
    "LS1": (31.697, -17.607, 90),
    "J2": (2.997, -0.337, 0),
}
for ref, (x, y, rot) in FRONT.items():
    place(ref, x, y, rot)

fps["J2"].SetFPID(pcbnew.LIB_ID("picopico", "LCD_1.77in_FH12-10S"))
exec(open(sys.argv[2]).read())

# ---- checks
problems = []
def overlap(a, c, m=0.0):
    return a[0] < c[2] + m and c[0] < a[2] + m and a[1] < c[3] + m and c[1] < a[3] + m

def crt(f):
    if f.GetReference() == "U1":
        return layer_box(f, "Fab")
    try:
        return layer_box(f, "CrtYd")
    except IndexError:
        return layer_box(f, "SilkS") if f.GetReference() == "BT1" else None

boxes = [(r, "B" if f.IsFlipped() else "F", crt(f)) for r, f in fps.items() if not r.startswith("H")]
for i, (ra, sa, ba) in enumerate(boxes):
    if ba is None:
        continue
    if ba[0] < -hw - 0.6 or ba[2] > hw + 0.6 or ba[1] < -hh - 0.6 or ba[3] > hh + 0.6:
        if ra not in ("SW1", "J3", "U1"):
            problems.append(f"{ra} off board {tuple(round(v,1) for v in ba)}")
    for rb, sb, bb in boxes[i + 1:]:
        if bb is None or sa != sb:
            continue
        if ra == "J2" or rb == "J2":
            continue
        dpad = {"SW3", "SW_B1", "SW_L1", "SW_T1"}
        if ra in dpad and rb in dpad:
            continue
        if overlap(ba, bb):
            problems.append(f"{ra} overlaps {rb}")
    th = fps[ra].GetAttributes() & pcbnew.FP_THROUGH_HOLE
    if sa == "B" and overlap(ba, BATTERY):
        print(f"under the battery: {ra}")
    for h, (x, y) in holes.items():
        r = BACK_STANDOFF_R if sa == "B" else FRONT_BOSS_R
        nx, ny = min(max(x, ba[0]), ba[2]), min(max(y, ba[1]), ba[3])
        if (nx - x) ** 2 + (ny - y) ** 2 < r * r:
            problems.append(f"{ra} hits {'back standoff' if sa == 'B' else 'front boss'} at {h}")
# antenna keepout (inside the board) vs other parts' copper
ant = [z for z in fps["U1"].Zones()][0].GetBoundingBox()
ax0, ay1 = case_xy(pcbnew.VECTOR2I(ant.GetLeft(), ant.GetTop())); ax1, ay0 = case_xy(pcbnew.VECTOR2I(ant.GetRight(), ant.GetBottom()))
print(f"antenna keepout x {ax0:.1f}..{ax1:.1f} y {ay0:.1f}..{ay1:.1f}")
for r, f in fps.items():
    if r == "U1":
        continue
    for p in f.Pads():
        x, y = case_xy(p.GetPosition())
        if ax0 <= x <= ax1 and ay0 <= y <= ay1 and p.GetAttribute() != pcbnew.PAD_ATTRIB_NPTH:
            problems.append(f"{r} pad {p.GetNumber()} in antenna keepout"); break
for p in problems:
    print("PROBLEM", p)
for r in sorted(fps):
    f = fps[r]
    c = crt(f)
    print(f"{r:6} {'B' if f.IsFlipped() else 'F'} {f.GetOrientationDegrees():6.1f} crt {tuple(round(v,2) for v in c) if c else None}")
def draw_outline():
    for d in list(b.GetDrawings()):
        if d.GetLayer() == pcbnew.Edge_Cuts:
            b.Remove(d)
    hw, hh = W / 2, H / 2


    def seg(x0, y0, x1, y1):
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT)
        s.SetStart(P(x0, y0)); s.SetEnd(P(x1, y1)); s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(pcbnew.FromMM(0.1)); b.Add(s)


    def arc(cx, cy, sx, sy, ex, ey, mx, my):
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_ARC)
        s.SetArcGeometry(P(sx, sy), P(mx, my), P(ex, ey)); s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(pcbnew.FromMM(0.1)); b.Add(s)


    k = R * (1 - 0.7071067811865476)
    seg(-hw + R, hh, hw - R, hh); seg(hw, hh - R, hw, -hh + R); seg(hw - R, -hh, -hw + R, -hh); seg(-hw, -hh + R, -hw, hh - R)
    arc(0, 0, hw - R, hh, hw, hh - R, hw - k, hh - k)
    arc(0, 0, hw, -hh + R, hw - R, -hh, hw - k, -hh + k)
    arc(0, 0, -hw + R, -hh, -hw, -hh + R, -hw + k, -hh + k)
    arc(0, 0, -hw, hh - R, -hw + R, hh, -hw + k, hh - k)


if "--save" in sys.argv:
    # last: removing drawings through SWIG breaks later type lookups in KiCad 7
    draw_outline()
    b.Save(PCB)
    print("saved")
