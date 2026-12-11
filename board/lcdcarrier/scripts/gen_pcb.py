"""Write lcdcarrier.kicad_pcb from design.py and the generated schematic: the outline, every footprint placed and linked
to its symbol, every pad on its net, and the header's pins named on the silkscreen. Routing is left to be done by hand.

Runs under KiCad's own python (pcbnew is not pip-installable):
    python3 scripts/gen_pcb.py
"""
import math
import subprocess
import tempfile
from pathlib import Path

import pcbnew

from design import BOARD_H, BOARD_W, CONN, CORNER_R, HEADER, HEADER_SILK, PARTS, PICO_L, PICO_W, PICO_X, PICO_Y
from gen_sch import FP_ROOT, SCH, kid, kids, parse, prop

PCB = SCH.with_suffix(".kicad_pcb")
ORIGIN = (100.0, 100.0)
SILK_TEXT_H = 0.8
SILK_TEXT_T = 0.15
# clear of the header's own silk outline, which sits 1.33 from a pad centre
HEADER_LABEL_OFFSET = 3.2
PANEL_NOTE_X = 4.0
PANEL_NOTE_Y = 17.5
SILK_LINE_W = 0.15


def mm(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(ORIGIN[0] + x), pcbnew.FromMM(ORIGIN[1] + y))


def symbol_uuids():
    sch = parse(SCH.read_text())
    uuids = {}
    for s in kids(sch, "symbol"):
        ref = str(prop(s, "Reference")[2])
        if ref in PARTS:
            uuids[ref] = str(kid(s, "uuid")[1])
    if set(uuids) != set(PARTS):
        raise ValueError(f"schematic is missing {sorted(set(PARTS) - set(uuids))}; run gen_sch.py first")
    return uuids


def schematic_nets():
    """(ref, pad) -> net name from the schematic's netlist, checked against design.py's CONN."""
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "netlist.net"
        subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadsexpr", "-o", str(out), str(SCH)],
                       check=True, capture_output=True)
        netlist = parse(out.read_text())
    pads = {}
    for net in kids(kid(netlist, "nets"), "net"):
        name = str(kid(net, "name")[1])
        for node in kids(net, "node"):
            pads[(str(kid(node, "ref")[1]), str(kid(node, "pin")[1]))] = name
    for ref, conns in CONN.items():
        for number, net in conns.items():
            got = pads.get((ref, number))
            wanted_unconnected = net is None and got is not None and got.startswith("unconnected-")
            if not (wanted_unconnected or (got is not None and got.lstrip("/") == net)):
                raise ValueError(f"{ref} pad {number}: schematic has {got}, design.py has {net}; rerun gen_sch.py")
    return pads


def pads_centre(fp):
    pads = list(fp.Pads())
    xs = [p.GetPosition().x for p in pads]
    ys = [p.GetPosition().y for p in pads]
    return pcbnew.VECTOR2I((min(xs) + max(xs)) // 2, (min(ys) + max(ys)) // 2)


def place(board, ref, part, uuid, nets, pad_nets):
    lib, name = part.footprint.split(":")
    fp = pcbnew.FootprintLoad(str(FP_ROOT / f"{lib}.pretty"), name)
    if fp is None:
        raise ValueError(f"{ref}: footprint {part.footprint} not found")
    fp.SetFPID(pcbnew.LIB_ID(lib, name))
    fp.SetReference(ref)
    fp.SetValue(part.value)
    fp.SetPath(pcbnew.KIID_PATH(f"/{uuid}"))
    fp.SetSheetname("")
    fp.SetSheetfile(SCH.name)
    board.Add(fp)
    fp.SetOrientationDegrees(part.rot)
    fp.SetPosition(mm(0, 0))
    target = mm(part.x, part.y)
    centre = pads_centre(fp)
    fp.SetPosition(pcbnew.VECTOR2I(target.x - (centre.x - fp.GetPosition().x), target.y - (centre.y - fp.GetPosition().y)))
    for pad in fp.Pads():
        number = pad.GetNumber()
        if number == "":
            continue
        pad.SetNet(nets[pad_nets[(ref, number)]])
    return fp


def outline(board):
    r = CORNER_R
    corners = [(r, r, 180), (BOARD_W - r, r, 270), (BOARD_W - r, BOARD_H - r, 0), (r, BOARD_H - r, 90)]
    edges = [((r, 0), (BOARD_W - r, 0)), ((BOARD_W, r), (BOARD_W, BOARD_H - r)),
             ((BOARD_W - r, BOARD_H), (r, BOARD_H)), ((0, BOARD_H - r), (0, r))]
    for (x0, y0), (x1, y1) in edges:
        seg = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_SEGMENT)
        seg.SetStart(mm(x0, y0))
        seg.SetEnd(mm(x1, y1))
        seg.SetLayer(pcbnew.Edge_Cuts)
        seg.SetWidth(pcbnew.FromMM(0.1))
        board.Add(seg)
    for cx, cy, start_deg in corners:
        a0, a1 = math.radians(start_deg), math.radians(start_deg + 90)
        am = (a0 + a1) / 2
        arc = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_ARC)
        arc.SetArcGeometry(mm(cx + r * math.cos(a0), cy + r * math.sin(a0)), mm(cx + r * math.cos(am), cy + r * math.sin(am)),
                           mm(cx + r * math.cos(a1), cy + r * math.sin(a1)))
        arc.SetLayer(pcbnew.Edge_Cuts)
        arc.SetWidth(pcbnew.FromMM(0.1))
        board.Add(arc)


def silk_text(board, text, pos, angle):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(text)
    t.SetLayer(pcbnew.F_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(SILK_TEXT_H), pcbnew.FromMM(SILK_TEXT_H)))
    t.SetTextThickness(pcbnew.FromMM(SILK_TEXT_T))
    t.SetTextAngleDegrees(angle)
    t.SetPosition(pos)
    board.Add(t)


def pico_outline(board):
    """The Pico's outline with its USB end marked, so it goes into the sockets the right way round."""
    x0, x1 = PICO_X - PICO_L / 2, PICO_X + PICO_L / 2
    y0, y1 = PICO_Y - PICO_W / 2, PICO_Y + PICO_W / 2
    for (ax, ay), (bx, by) in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))):
        seg = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_SEGMENT)
        seg.SetStart(mm(ax, ay))
        seg.SetEnd(mm(bx, by))
        seg.SetLayer(pcbnew.F_SilkS)
        seg.SetWidth(pcbnew.FromMM(SILK_LINE_W))
        board.Add(seg)
    silk_text(board, "USB", mm(x1 - 3.5, PICO_Y), 90)
    silk_text(board, "Raspberry Pi Pico", mm(PICO_X - 12, PICO_Y), 0)


def header_labels(board, header):
    """Each header pin's signal beside it, outside the header, so jumper wires can be checked by eye."""
    centre = pads_centre(header)
    for pad in header.Pads():
        p = pad.GetPosition()
        side = -1 if p.y < centre.y else 1
        pos = pcbnew.VECTOR2I(p.x, p.y + side * pcbnew.FromMM(HEADER_LABEL_OFFSET))
        silk_text(board, HEADER_SILK[HEADER[pad.GetNumber()]], pos, 90)


def main():
    if PCB.exists() and len(pcbnew.LoadBoard(str(PCB)).GetTracks()) > 0:
        raise SystemExit(f"{PCB.name} has routing on it; this script rebuilds the board from scratch and would lose it")
    uuids = symbol_uuids()
    board = pcbnew.NewBoard(str(PCB))
    pad_nets = schematic_nets()
    nets = {}
    for net in sorted(set(pad_nets.values())):
        item = pcbnew.NETINFO_ITEM(board, net)
        board.Add(item)
        nets[net] = item
    outline(board)
    footprints = {ref: place(board, ref, part, uuids[ref], nets, pad_nets) for ref, part in PARTS.items()}
    header_labels(board, footprints["J4"])
    pico_outline(board)
    # below the parts beside the connector's pin-40 end, where panel pin 1 lands
    silk_text(board, "panel", mm(PANEL_NOTE_X, PANEL_NOTE_Y), 0)
    silk_text(board, "pin 1", mm(PANEL_NOTE_X, PANEL_NOTE_Y + 1.2), 0)
    silk_text(board, "face up", mm(PANEL_NOTE_X, PANEL_NOTE_Y + 2.4), 0)
    board.Save(str(PCB))
    print(f"wrote {PCB.name}: {len(footprints)} footprints, {len(nets)} nets")


if __name__ == "__main__":
    main()
