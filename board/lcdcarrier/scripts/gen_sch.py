"""Write lcdcarrier.kicad_sch from design.py: every part in its group's frame, each pin on a short wire stub ending in
its net's label or power symbol.

    python3 scripts/gen_sch.py
"""
import copy
import json
import math
import re
import uuid
from pathlib import Path

from design import CONN, PARTS, Group

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent
SCH = PROJECT / "lcdcarrier.kicad_sch"
PRO = PROJECT / "lcdcarrier.kicad_pro"
TEMPLATE_PRO = PROJECT.parent / "picopico" / "picopico.kicad_pro"
SYSLIB = Path("/usr/share/kicad/symbols")
FP_ROOT = Path("/usr/share/kicad/footprints")

POWER_NETS = {"GND": "power:GND", "+3.3V": "power:+3.3V"}
# nets fed only by passive pins (the sockets and the header) need a flag for ERC
FLAGGED = ["GND", "+3.3V", "VSYS"]
GROUP_ROW_W = 120.0
SHEET_W = 560.0
SHEET_H = 400.0


class Q(str):
    """A quoted string token."""


def parse(text):
    tokens = re.findall(r'\(|\)|"(?:\\.|[^"\\])*"|[^\s()"]+', text)
    stack = [[]]
    for t in tokens:
        if t == "(":
            stack.append([])
        elif t == ")":
            done = stack.pop()
            stack[-1].append(done)
        elif t.startswith('"'):
            stack[-1].append(Q(t[1:-1]))
        else:
            stack[-1].append(t)
    return stack[0][0]


def dump(node, indent=0):
    if not isinstance(node, list):
        return f'"{node}"' if isinstance(node, Q) else node
    if not any(isinstance(c, list) for c in node):
        return "(" + " ".join(dump(c) for c in node) + ")"
    head = []
    rest = []
    for c in node:
        (rest if (rest or isinstance(c, list)) else head).append(c)
    pad = "  " * (indent + 1)
    inner = "\n".join(pad + dump(c, indent + 1) for c in rest)
    return "(" + " ".join(dump(c) for c in head) + "\n" + inner + "\n" + "  " * indent + ")"


def kids(node, head):
    return [c for c in node if isinstance(c, list) and c and c[0] == head]


def kid(node, head):
    found = kids(node, head)
    if len(found) != 1:
        raise ValueError(f"expected one {head}, found {len(found)}")
    return found[0]


def prop(node, name):
    for p in kids(node, "property"):
        if p[1] == name:
            return p
    raise KeyError(name)


def uid():
    return str(uuid.uuid4())


_lib_cache = {}


def lib_symbol(lib_id):
    """Flattened library symbol named like the schematic's embedded copies ("Lib:Name")."""
    lib, name = lib_id.split(":")
    if lib not in _lib_cache:
        _lib_cache[lib] = parse((SYSLIB / f"{lib}.kicad_sym").read_text())
    syms = {s[1]: s for s in kids(_lib_cache[lib], "symbol")}
    sym = syms[name]
    ext = kids(sym, "extends")
    if ext:
        parent = copy.deepcopy(syms[ext[0][1]])
        props = kids(sym, "property")
        flat = [c for c in parent if not (isinstance(c, list) and c and c[0] == "property")]
        first_list = next(i for i, c in enumerate(flat) if isinstance(c, list) and c[0] == "symbol")
        flat = flat[:first_list] + copy.deepcopy(props) + flat[first_list:]
        for u in kids(flat, "symbol"):
            u[1] = Q(u[1].replace(ext[0][1], name, 1))
        sym = flat
    else:
        sym = copy.deepcopy(sym)
    sym[1] = Q(lib_id)
    return sym


def pins_of(sym):
    pins = {}
    for unit in kids(sym, "symbol"):
        for p in kids(unit, "pin"):
            at = kid(p, "at")
            pins[str(kid(p, "number")[1])] = (float(at[1]), float(at[2]), float(at[3]))
    return pins


def in_bom(footprint):
    """Follow the footprint: a solder jumper is copper on the board, not a part to buy."""
    lib, name = footprint.split(":")
    fp = parse((FP_ROOT / f"{lib}.pretty" / f"{name}.kicad_mod").read_text())
    attrs = kids(fp, "attr")
    return "no" if attrs and "exclude_from_bom" in attrs[0] else "yes"


def body_extent(sym):
    xs, ys = [0.0], [0.0]
    for unit in kids(sym, "symbol"):
        for p in kids(unit, "pin"):
            at = kid(p, "at")
            xs.append(float(at[1]))
            ys.append(float(at[2]))
        for r in kids(unit, "rectangle"):
            for k in ("start", "end"):
                xs.append(float(kid(r, k)[1]))
                ys.append(float(kid(r, k)[2]))
    return min(xs), max(xs), min(ys), max(ys)


def transform(vx, vy, rot):
    """Library-space vector (y up) to schematic-space (y down) for a symbol at angle `rot`."""
    x, y = vx, -vy
    a = math.radians(rot)
    c, s = round(math.cos(a)), round(math.sin(a))
    return x * c + y * s, -x * s + y * c


def pin_endpoint(x, y, rot, pins, number):
    px, py, ang = pins[number]
    dx, dy = transform(px, py, rot)
    ox, oy = transform(-math.cos(math.radians(ang)), -math.sin(math.radians(ang)), rot)
    return (round(x + dx, 2), round(y + dy, 2)), (round(ox), round(oy))


def snap(v):
    return round(v / 2.54) * 2.54


def check_connections(pins_by_ref):
    for ref, part_pins in pins_by_ref.items():
        listed = set(CONN[ref])
        if listed != set(part_pins):
            raise ValueError(f"{ref}: pins {sorted(set(part_pins) - listed)} unlisted, {sorted(listed - set(part_pins))} unknown")


def write_project(root_uuid):
    pro = json.loads(TEMPLATE_PRO.read_text())
    pro["meta"]["filename"] = PRO.name
    pro["sheets"] = [[root_uuid, ""]]
    pro["libraries"] = {"pinned_footprint_libs": [], "pinned_symbol_libs": []}
    pro["boards"] = []
    classes = {c["name"]: c for c in pro["net_settings"]["classes"]}
    default = copy.deepcopy(classes["Default"])
    # the panel connector's 0.5mm pitch leaves 0.2 between its pads
    default.update({"track_width": 0.25, "clearance": 0.2, "via_diameter": 0.6, "via_drill": 0.3})
    power = copy.deepcopy(default)
    power.update({"name": "Power", "track_width": 0.5})
    pro["net_settings"]["classes"] = [default, power]
    pro["net_settings"]["netclass_patterns"] = [
        {"netclass": "Power", "pattern": r"^(GND|\+3\.3V|/VSYS|/BL_SW|/BL_A)$"}]
    PRO.write_text(json.dumps(pro, indent=2) + "\n")


def main():
    libs = {}
    for part in PARTS.values():
        libs.setdefault(part.lib_id, lib_symbol(part.lib_id))
    for lid in list(POWER_NETS.values()) + ["power:PWR_FLAG"]:
        libs.setdefault(lid, lib_symbol(lid))
    pins_by_ref = {ref: pins_of(libs[p.lib_id]) for ref, p in PARTS.items()}
    check_connections(pins_by_ref)
    rot_of = {ref: (90.0 if p.lib_id in ("Device:R", "Device:C", "Device:L") else 0.0) for ref, p in PARTS.items()}

    def local_box(ref):
        """Extent around the symbol origin, including wire stubs and their labels or power symbols."""
        minx, maxx, miny, maxy = body_extent(libs[PARTS[ref].lib_id])
        xs, ys = [], []
        for cx_, cy_ in ((minx, miny), (minx, maxy), (maxx, miny), (maxx, maxy)):
            tx, ty = transform(cx_, cy_, rot_of[ref])
            xs.append(tx)
            ys.append(ty)
        for number, net in CONN[ref].items():
            (px, py), (ox, oy) = pin_endpoint(0.0, 0.0, rot_of[ref], pins_by_ref[ref], number)
            reach = 2.54 + (4.0 if net is None or net in POWER_NETS else 1.0 + 1.1 * len(net))
            xs.append(px + ox * reach)
            ys.append(py + oy * reach)
            xs.append(px + oy * 1.5)
            ys.append(py + ox * 1.5)
        return min(min(xs) - 2.54, -8.89), max(max(xs) + 2.54, 8.89), min(ys) - 5.08, max(ys) + 5.08

    placed = {}
    frames = []
    group_x0, group_y0 = 20.32, 25.4
    gx, gy, grow_h = group_x0, group_y0, 0.0
    for group in Group:
        refs = [r for r, p in PARTS.items() if p.group is group]
        boxes = {r: local_box(r) for r in refs}
        row_w = max(GROUP_ROW_W, max(b[1] - b[0] for b in boxes.values()))
        x = y = row_h = 0.0
        local = {}
        for r in refs:
            bx0, bx1, by0, by1 = boxes[r]
            if x > 0 and x + (bx1 - bx0) > row_w:
                x, y, row_h = 0.0, y + row_h, 0.0
            local[r] = (x - bx0, y - by0)
            x += bx1 - bx0
            row_h = max(row_h, by1 - by0)
        w = max(lx + boxes[r][1] for r, (lx, ly) in local.items())
        h = max(ly + boxes[r][3] for r, (lx, ly) in local.items())
        frame_w, frame_h = w + 10.16, h + 15.24
        if gx > group_x0 and gx + frame_w > SHEET_W:
            gx, gy, grow_h = group_x0, gy + grow_h + 7.62, 0.0
        for r, (lx, ly) in local.items():
            placed[r] = (snap(gx + 5.08 + lx), snap(gy + 10.16 + ly))
        frames.append((group.value, gx, gy, frame_w, frame_h))
        gx += frame_w + 7.62
        grow_h = max(grow_h, frame_h)
    if gy + grow_h > SHEET_H:
        raise ValueError(f"groups overflow the sheet: bottom at {gy + grow_h:.0f}")

    # the board links each footprint to its symbol by uuid, so a regenerated schematic keeps the ones it had and the
    # board can be updated from it without losing its routing
    previous = parse(SCH.read_text()) if SCH.exists() else None
    root_uuid = str(kid(previous, "uuid")[1]) if previous else uid()
    symbol_uuid = {str(prop(sym, "Reference")[2]): str(kid(sym, "uuid")[1])
                   for sym in (kids(previous, "symbol") if previous else [])}
    instances = []

    def instance_block(ref):
        return ["instances", ["project", Q("lcdcarrier"), ["path", Q("/" + root_uuid), ["reference", Q(ref)], ["unit", "1"]]]]

    symbols = {}
    for ref, part in PARTS.items():
        cx, cy = placed[ref]
        rot = rot_of[ref]
        minx, maxx, miny, maxy = body_extent(libs[part.lib_id])
        half = (maxx - minx) / 2 if rot else (maxy - miny) / 2
        node = ["symbol", ["lib_id", Q(part.lib_id)], ["at", f"{cx:g}", f"{cy:g}", f"{rot:g}"], ["unit", "1"],
                ["in_bom", in_bom(part.footprint)], ["on_board", "yes"], ["dnp", "no"], ["uuid", symbol_uuid.get(ref) or uid()],
                ["property", Q("Reference"), Q(ref), ["at", f"{cx:g}", f"{cy - half - 2.54:g}", f"{rot:g}"],
                 ["effects", ["font", ["size", "1.27", "1.27"]]]],
                ["property", Q("Value"), Q(part.value), ["at", f"{cx:g}", f"{cy + half + 2.54:g}", f"{rot:g}"],
                 ["effects", ["font", ["size", "1.27", "1.27"]]]],
                ["property", Q("Footprint"), Q(part.footprint), ["at", f"{cx:g}", f"{cy:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Datasheet"), Q("~"), ["at", f"{cx:g}", f"{cy:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ] + [["pin", Q(n), ["uuid", uid()]] for n in pins_by_ref[ref]] + [instance_block(ref)]
        symbols[ref] = node
        instances.append(node)

    items = []
    pwr_n = [0]

    def power_symbol(lid, px, py, rot):
        pwr_n[0] += 1
        ref = f"#FLG{pwr_n[0]:03d}" if lid == "power:PWR_FLAG" else f"#PWR{pwr_n[0]:03d}"
        value = str(prop(libs[lid], "Value")[2])
        node = ["symbol", ["lib_id", Q(lid)], ["at", f"{px:g}", f"{py:g}", f"{rot:g}"], ["unit", "1"],
                ["in_bom", "yes"], ["on_board", "yes"], ["dnp", "no"], ["uuid", uid()],
                ["property", Q("Reference"), Q(ref), ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Value"), Q(value), ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Footprint"), Q(""), ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Datasheet"), Q(""), ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ] + [["pin", Q(n), ["uuid", uid()]] for n in pins_of(libs[lid])] + [instance_block(ref)]
        instances.append(node)

    # power symbols point away from the part: their own pin sits at their origin
    away_rot = {(0, -1): 0, (0, 1): 180, (1, 0): 270, (-1, 0): 90}

    def terminate(net, ex, ey, ox, oy):
        if net in POWER_NETS:
            rot = away_rot[(ox, oy)] if net != "GND" else away_rot[(-ox, -oy)]
            power_symbol(POWER_NETS[net], ex, ey, rot)
            return
        ang, just = {(1, 0): (0, "left"), (-1, 0): (180, "right"), (0, -1): (90, "left"), (0, 1): (270, "right")}[(ox, oy)]
        items.append(["label", Q(net), ["at", f"{ex:g}", f"{ey:g}", str(ang)],
                      ["effects", ["font", ["size", "1.27", "1.27"]], ["justify", just, "bottom"]], ["uuid", uid()]])

    def stub(px, py, ex, ey):
        items.append(["wire", ["pts", ["xy", f"{px:g}", f"{py:g}"], ["xy", f"{ex:g}", f"{ey:g}"]],
                      ["stroke", ["width", "0"], ["type", "default"]], ["uuid", uid()]])

    for ref, conns in CONN.items():
        cx, cy = placed[ref]
        for number, net in conns.items():
            (px, py), (ox, oy) = pin_endpoint(cx, cy, rot_of[ref], pins_by_ref[ref], number)
            if net is None:
                items.append(["no_connect", ["at", f"{px:g}", f"{py:g}"], ["uuid", uid()]])
                continue
            ex, ey = round(px + ox * 2.54, 2), round(py + oy * 2.54, 2)
            stub(px, py, ex, ey)
            terminate(net, ex, ey, ox, oy)

    for title, fx0, fy0, fw, fh in frames:
        pts = [(fx0, fy0), (fx0 + fw, fy0), (fx0 + fw, fy0 + fh), (fx0, fy0 + fh), (fx0, fy0)]
        items.append(["polyline", ["pts"] + [["xy", f"{snap(a):g}", f"{snap(b):g}"] for a, b in pts],
                      ["stroke", ["width", "0"], ["type", "dash"]], ["uuid", uid()]])
        items.append(["text", Q(title), ["at", f"{snap(fx0) + 2.54:g}", f"{snap(fy0) + 5.08:g}", "0"],
                      ["effects", ["font", ["size", "2.54", "2.54"], ["thickness", "0.508"], "bold"], ["justify", "left", "bottom"]],
                      ["uuid", uid()]])

    fx, fy = group_x0 + 5.08, snap(gy + grow_h + 15.24)
    for net in FLAGGED:
        power_symbol("power:PWR_FLAG", fx, fy, 0)
        ex, ey = fx, fy + 2.54
        stub(fx, fy, ex, ey)
        terminate(net, ex, ey, 0, 1)
        fx += 17.78

    out = ["kicad_sch", ["version", "20231120"], ["generator", Q("eeschema")], ["generator_version", Q("8.0")],
           ["uuid", Q(root_uuid)], ["paper", Q("A2")],
           ["title_block", ["title", Q("Pico carrier for a 720x720 RGB panel")]],
           ["lib_symbols"] + [libs[k] for k in sorted(libs)]]
    out += items
    out += instances
    out.append(["sheet_instances", ["path", Q("/"), ["page", Q("1")]]])
    SCH.write_text(dump(out) + "\n")
    write_project(root_uuid)
    print(f"wrote {SCH.name}: {len(PARTS)} parts")


if __name__ == "__main__":
    main()
