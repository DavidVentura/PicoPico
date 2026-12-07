"""Rewrite the picopico v2 schematic into v3: keep the parts that stay (with their uuids, so the PCB keeps their
placement), drop the v2-only parts, add the v3 parts, and connect everything with labelled wire stubs."""
import copy
import math
import re
import sys
import uuid
from pathlib import Path

SCH = Path(sys.argv[1])
PROJECT_SYMLIB = SCH.parent / "picopico.kicad_sym"
SYSLIB = Path("/usr/share/kicad/symbols")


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


# ---------------------------------------------------------------- library symbols

_lib_cache = {}


def load_lib(lib):
    if lib not in _lib_cache:
        path = PROJECT_SYMLIB if lib == "picopico" else SYSLIB / f"{lib}.kicad_sym"
        _lib_cache[lib] = parse(path.read_text())
    return _lib_cache[lib]


def lib_symbol(lib_id):
    """Flattened library symbol named like the schematic's embedded copies ("Lib:Name")."""
    lib, name = lib_id.split(":")
    syms = {s[1]: s for s in kids(load_lib(lib), "symbol")}
    sym = syms[name]
    ext = kids(sym, "extends")
    if ext:
        parent = copy.deepcopy(syms[ext[0][1]])
        props = kids(sym, "property")
        flat = [c for c in parent if not (isinstance(c, list) and c and c[0] == "property")]
        # keep the parent's position of properties in the list: right after the flags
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
            number = kid(p, "number")[1]
            pins[str(number)] = (float(at[1]), float(at[2]), float(at[3]), float(kid(p, "length")[1]))
    return pins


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


# ---------------------------------------------------------------- geometry

def transform(vx, vy, rot, mirror):
    """Library-space vector (y up) to schematic-space (y down) for a symbol at angle `rot` with optional mirror."""
    x, y = vx, -vy
    if mirror == "x":
        y = -y
    elif mirror == "y":
        x = -x
    a = math.radians(rot)
    c, s = round(math.cos(a)), round(math.sin(a))
    return x * c + y * s, -x * s + y * c


def pin_endpoint(inst, number):
    px, py, ang, _ = inst["pins"][number]
    dx, dy = transform(px, py, inst["rot"], inst["mirror"])
    ox, oy = transform(-math.cos(math.radians(ang)), -math.sin(math.radians(ang)), inst["rot"], inst["mirror"])
    return (round(inst["x"] + dx, 2), round(inst["y"] + dy, 2)), (round(ox), round(oy))


# ---------------------------------------------------------------- the design

R_FP = "Resistor_SMD:R_1206_3216Metric_Pad1.30x1.75mm_HandSolder"
C_FP = "Capacitor_SMD:C_1206_3216Metric_Pad1.33x1.80mm_HandSolder"
SOT23 = "Package_TO_SOT_SMD:SOT-23"

# ref: (lib_id, value, footprint); refs that exist in v2 and are listed in KEEP reuse the v2 instance
NEW = {
    "U1": ("RF_Module:ESP32-S3-WROOM-1", "ESP32-S3-WROOM-1-N8R2", "RF_Module:ESP32-S3-WROOM-1"),
    "C13": ("Device:C", "10uF", C_FP),
    "J4": ("Connector_Generic:Conn_01x06", "UART fallback", "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical"),
    "J3": ("Connector:USB_C_Receptacle_USB2.0_16P", "GT-USB-7107B", "picopico:USB-C-TH_GT-USB-7107B"),
    "R30": ("Device:R", "5.1k", R_FP),
    "R31": ("Device:R", "5.1k", R_FP),
    "U5": ("picopico:TP4056", "TP4056-MS", "Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.29x3mm_ThermalVias"),
    "C8": ("Device:C", "10uF", C_FP),
    "C9": ("Device:C", "10uF", C_FP),
    "D2": ("Diode:SS14", "B5819W", "Diode_SMD:D_SOD-123"),
    "Q4": ("Transistor_FET:AO3401A", "AO3401A", SOT23),
    "R32": ("Device:R", "10k", R_FP),
    "R24": ("Device:R", "1M", R_FP),
    "R25": ("Device:R", "1M", R_FP),
    "C10": ("Device:C", "100nF", C_FP),
    "U3": ("Regulator_Switching:TLV62569DBV", "TLV62569DBVR", "Package_TO_SOT_SMD:SOT-23-5_HandSoldering"),
    "L1": ("Device:L", "2.2uH", "Inductor_SMD:L_Sunlord_SWPA4012S"),
    "R18": ("Device:R", "100k", R_FP),
    "R19": ("Device:R", "22k", R_FP),
    "U4": ("picopico:NS4168", "NS4168", "Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.29x3mm_ThermalVias"),
    "R26": ("Device:R", "100k", R_FP),
    "C11": ("Device:C", "10uF", C_FP),
    "C12": ("Device:C", "1uF", C_FP),
    "Q3": ("Transistor_BJT:BC817", "BC817", SOT23),
    "R27": ("Device:R", "1k", R_FP),
    "R28": ("Device:R", "47k", R_FP),
    "R29": ("Device:R", "0", R_FP),
    "J2": ("Connector_Generic_MountingPin:Conn_01x10_MountingPin", "display ZIF 10p 0.5mm dual contact",
           "picopico:LCD_1.77in_FH12-10S"),
}
KEEP = {"SW3", "SW5", "SW6", "SW7", "SW8", "SW_T1", "SW_B1", "SW_L1", "SW1", "BT1", "LS1", "H1", "H2", "H3", "H5",
        "C1", "C2", "C3", "C4", "C5", "C6", "R9", "R10"}
KEEP_VALUES = {"C1": "10uF", "C3": "1uF", "R10": "2.4k"}

NC = None
CONN = {
    "U1": {"1": "GND", "40": "GND", "41": "GND", "2": "+3.3V", "3": "EN", "13": "USB_D-", "14": "USB_D+",
           # each group sits on the module side facing its part, in the same order as that part's pins
           "11": "BTN_B", "12": "BTN_A",
           "17": "I2S_DOUT", "18": "I2S_BCLK", "19": "I2S_WS", "20": "AMP_EN",
           "21": "BTN_LEFT", "22": "BTN_UP", "23": "BTN_RIGHT", "24": "BTN_SELECT", "25": "BTN_DOWN",
           "27": "BTN_START", "28": "LCD_BL", "29": "LCD_MOSI", "30": "LCD_SCLK", "31": "LCD_DC", "32": "LCD_RST",
           "33": "LCD_CS", "34": "LCD_TE", "35": "CHARGING", "36": "UART_RX", "37": "UART_TX", "38": "CHG_DONE",
           "39": "VBAT_SENSE",
           "4": NC, "5": NC, "6": NC, "7": NC, "8": NC, "9": NC, "10": NC, "15": NC, "16": NC, "26": NC},
    "C4": {"1": "+3.3V", "2": "GND"}, "C5": {"1": "+3.3V", "2": "GND"}, "C6": {"1": "+3.3V", "2": "GND"},
    "C13": {"1": "+3.3V", "2": "GND"},
    "R9": {"1": "+3.3V", "2": "EN"}, "C3": {"1": "EN", "2": "GND"},
    "J4": {"1": "+3.3V", "2": "GND", "3": "UART_TX", "4": "UART_RX", "5": "EN", "6": "BTN_START"},
    "SW_L1": {"1": "BTN_UP", "2": "GND"}, "SW3": {"1": "BTN_DOWN", "2": "GND"},
    "SW_T1": {"1": "BTN_LEFT", "2": "GND"}, "SW_B1": {"1": "BTN_RIGHT", "2": "GND"},
    "SW5": {"2": "BTN_A", "1": "GND"}, "SW6": {"2": "BTN_B", "1": "GND"},
    "SW7": {"2": "BTN_START", "1": "GND"}, "SW8": {"2": "BTN_SELECT", "1": "GND"},
    "J3": {"A4": "VBUS", "A9": "VBUS", "B4": "VBUS", "B9": "VBUS",
           "A1": "GND", "A12": "GND", "B1": "GND", "B12": "GND", "S1": "GND",
           "A5": "CC1", "B5": "CC2", "A6": "USB_D+", "B6": "USB_D+", "A7": "USB_D-", "B7": "USB_D-",
           "A8": NC, "B8": NC},
    "R30": {"1": "CC1", "2": "GND"}, "R31": {"1": "CC2", "2": "GND"},
    "U5": {"1": "GND", "2": "PROG", "3": "GND", "4": "VBUS", "5": "+BATT", "6": "CHG_DONE", "7": "CHARGING",
           "8": "VBUS", "9": "GND"},
    "R10": {"1": "PROG", "2": "GND"},
    "C8": {"1": "VBUS", "2": "GND"}, "C9": {"1": "+BATT", "2": "GND"},
    "D2": {"2": "VBUS", "1": "VSYS"},
    "Q4": {"1": "VBUS", "2": "VSYS", "3": "+BATT"},
    # Q4's gate is VBUS: without a pulldown it floats when USB is unplugged and the battery feeds through the body diode
    "R32": {"1": "VBUS", "2": "GND"},
    "BT1": {"1": "+BATT", "2": "GND"},
    "SW1": {"2": "VSYS", "1": "VIN", "3": NC},
    "R24": {"1": "+BATT", "2": "VBAT_SENSE"}, "R25": {"1": "VBAT_SENSE", "2": "GND"},
    "C10": {"1": "VBAT_SENSE", "2": "GND"},
    "U3": {"4": "VIN", "1": "VIN", "2": "GND", "3": "BUCK_SW", "5": "BUCK_FB"},
    "L1": {"1": "BUCK_SW", "2": "+3.3V"},
    "R18": {"1": "+3.3V", "2": "BUCK_FB"}, "R19": {"1": "BUCK_FB", "2": "GND"},
    "C1": {"1": "VIN", "2": "GND"}, "C2": {"1": "+3.3V", "2": "GND"},
    "U4": {"1": "AMP_EN", "2": "I2S_WS", "3": "I2S_BCLK", "4": "I2S_DOUT", "5": "SPK-", "6": "+3.3V",
           "7": "GND", "8": "SPK+", "9": "GND"},
    "R26": {"1": "AMP_EN", "2": "GND"},
    "C11": {"1": "+3.3V", "2": "GND"}, "C12": {"1": "+3.3V", "2": "GND"},
    "LS1": {"1": "SPK+", "2": "SPK-"},
    "Q3": {"1": "BL_BASE", "2": "GND", "3": "LCD_LED_K"},
    "R27": {"1": "LCD_BL", "2": "BL_BASE"}, "R28": {"1": "BL_BASE", "2": "GND"},
    "R29": {"1": "+3.3V", "2": "LCD_LED_A"},
    "J2": {"1": "LCD_LED_K", "2": "LCD_LED_A", "3": "+3.3V", "4": "LCD_TE", "5": "LCD_CS", "6": "LCD_RST",
           "7": "LCD_DC", "8": "LCD_SCLK", "9": "LCD_MOSI", "10": "GND", "MP": "GND"},
}
GROUPS = {
    "MCU": ["U1", "C4", "C5", "C6", "C13", "R9", "C3", "J4"],
    "USB-C": ["J3", "R30", "R31"],
    "Charger": ["U5", "R10", "C8", "C9"],
    "Battery, power path, power switch": ["BT1", "D2", "Q4", "R32", "SW1"],
    "3.3V buck": ["U3", "L1", "R18", "R19", "C1", "C2"],
    "Battery sensing": ["R24", "R25", "C10"],
    "Audio": ["U4", "LS1", "R26", "C11", "C12"],
    "Display": ["J2", "Q3", "R27", "R28", "R29"],
    "Buttons": ["SW_L1", "SW3", "SW_T1", "SW_B1", "SW5", "SW6", "SW7", "SW8"],
    "Mechanical": ["H1", "H2", "H3", "H5"],
}
GROUP_ROW_W = 110.0
POWER_NETS = {"GND": "power:GND", "+3.3V": "power:+3.3V", "+BATT": "power:+BATT", "VBUS": "power:VBUS"}
# nets fed only by passive pins (diode, fet, switch, inductor, connector) need a flag for ERC
FLAGGED = ["GND", "+3.3V", "+BATT", "VBUS", "VSYS", "VIN"]


def main():
    sch = parse(SCH.read_text())
    root_uuid = kid(sch, "uuid")[1]

    kept = {}
    removed = []
    for s in kids(sch, "symbol"):
        ref = str(prop(s, "Reference")[2])
        if ref in KEEP:
            kept[ref] = s
        else:
            removed.append(ref)
    missing = KEEP - set(kept)
    if missing:
        raise ValueError(f"kept refs not found: {missing}")
    for ref, value in KEEP_VALUES.items():
        prop(kept[ref], "Value")[2] = Q(value)

    # lib symbols: whatever the kept parts use, plus the new parts and power/flag symbols
    old_libs = {s[1]: s for s in kids(kid(sch, "lib_symbols"), "symbol")}
    lib_ids = {str(kid(s, "lib_id")[1]) for s in kept.values()}
    libs = {lid: old_libs[lid] for lid in lib_ids}
    for lid, _, _ in NEW.values():
        if lid not in libs:
            libs[lid] = lib_symbol(lid)
    for lid in list(POWER_NETS.values()) + ["power:PWR_FLAG"]:
        if lid not in libs:
            libs[lid] = old_libs[lid] if lid in old_libs else lib_symbol(lid)

    # every part: its lib pins, orientation and (for kept parts) the v2 node to move
    parts = {}
    for ref, node in kept.items():
        at = kid(node, "at")
        mirror = kids(node, "mirror")
        lid = str(kid(node, "lib_id")[1])
        parts[ref] = {"lid": lid, "rot": float(at[3]), "mirror": mirror[0][1] if mirror else None, "node": node}
    for ref, (lid, value, fp) in NEW.items():
        rot = 90.0 if lid in ("Device:R", "Device:C", "Device:L") else 0.0
        parts[ref] = {"lid": lid, "rot": rot, "mirror": None, "node": None, "value": value, "fp": fp}
    for ref, part in parts.items():
        part["pins"] = pins_of(libs[part["lid"]])
    grouped = [r for refs in GROUPS.values() for r in refs]
    if sorted(grouped) != sorted(parts):
        raise ValueError(f"group membership mismatch: missing {set(parts) - set(grouped)}, unknown {set(grouped) - set(parts)}")

    def local_box(ref):
        """Extent around the symbol origin, including wire stubs and their labels or power symbols."""
        part = parts[ref]
        minx, maxx, miny, maxy = body_extent(libs[part["lid"]])
        xs, ys = [], []
        for cx_, cy_ in ((minx, miny), (minx, maxy), (maxx, miny), (maxx, maxy)):
            tx, ty = transform(cx_, cy_, part["rot"], part["mirror"])
            xs.append(tx)
            ys.append(ty)
        probe = {"x": 0.0, "y": 0.0, "rot": part["rot"], "mirror": part["mirror"], "pins": part["pins"]}
        for number, net in CONN.get(ref, {}).items():
            (px, py), (ox, oy) = pin_endpoint(probe, number)
            reach = 2.54 + (4.0 if net is None or net in POWER_NETS else 1.0 + 1.1 * len(net))
            xs.append(px + ox * reach)
            ys.append(py + oy * reach)
            # labels run along the stub; give them some height across it
            xs.append(px + oy * 1.5)
            ys.append(py + ox * 1.5)
        # room for the reference and value text even on pinless parts like mounting holes
        return min(min(xs) - 2.54, -8.89), max(max(xs) + 2.54, 8.89), min(ys) - 5.08, max(ys) + 5.08

    def snap(v):
        return round(v / 2.54) * 2.54

    placed = {}
    frames = []
    group_x0, group_y0, sheet_w = 20.32, 25.4, 560.0
    gx, gy, grow_h = group_x0, group_y0, 0.0
    for title, refs in GROUPS.items():
        # shelf-pack the group's parts, then the group onto the sheet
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
        if gx > group_x0 and gx + frame_w > sheet_w:
            gx, gy, grow_h = group_x0, gy + grow_h + 7.62, 0.0
        for r, (lx, ly) in local.items():
            placed[r] = (snap(gx + 5.08 + lx), snap(gy + 10.16 + ly))
        frames.append((title, gx, gy, frame_w, frame_h))
        gx += frame_w + 7.62
        grow_h = max(grow_h, frame_h)
    if gy + grow_h > 400:
        raise ValueError("groups overflow the sheet")

    instances = {}
    for ref, part in parts.items():
        cx, cy = placed[ref]
        minx, maxx, miny, maxy = body_extent(libs[part["lid"]])
        if part["node"] is not None:
            node = part["node"]
            at = kid(node, "at")
            dx, dy = cx - float(at[1]), cy - float(at[2])
            at[1], at[2] = f"{cx:g}", f"{cy:g}"
            ys = [transform(a, b, part["rot"], part["mirror"])[1] for a in (minx, maxx) for b in (miny, maxy)]
            for pr in kids(node, "property"):
                pat = kid(pr, "at")
                # field angles are relative to the symbol: matching its rotation keeps the text horizontal
                if pr[1] == "Reference":
                    pat[1], pat[2], pat[3] = f"{cx:g}", f"{cy + min(ys) - 2.54:g}", f"{part['rot']:g}"
                elif pr[1] == "Value":
                    pat[1], pat[2], pat[3] = f"{cx:g}", f"{cy + max(ys) + 2.54:g}", f"{part['rot']:g}"
                else:
                    pat[1], pat[2] = f"{float(pat[1]) + dx:g}", f"{float(pat[2]) + dy:g}"
                for eff in kids(pr, "effects"):
                    for j in kids(eff, "justify"):
                        eff.remove(j)
        else:
            rot = part["rot"]
            # fields sit above and below the body as drawn
            half = (maxx - minx) / 2 if rot else (maxy - miny) / 2
            node = ["symbol", ["lib_id", Q(part["lid"])], ["at", f"{cx:g}", f"{cy:g}", f"{rot:g}"], ["unit", "1"],
                    ["in_bom", "yes"], ["on_board", "yes"], ["uuid", uid()],
                    ["property", Q("Reference"), Q(ref), ["id", "0"], ["at", f"{cx:g}", f"{cy - half - 2.54:g}", f"{rot:g}"],
                     ["effects", ["font", ["size", "1.27", "1.27"]]]],
                    ["property", Q("Value"), Q(part["value"]), ["id", "1"], ["at", f"{cx:g}", f"{cy + half + 2.54:g}", f"{rot:g}"],
                     ["effects", ["font", ["size", "1.27", "1.27"]]]],
                    ["property", Q("Footprint"), Q(part["fp"]), ["id", "2"], ["at", f"{cx:g}", f"{cy:g}", "0"],
                     ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                    ["property", Q("Datasheet"), Q("~"), ["id", "3"], ["at", f"{cx:g}", f"{cy:g}", "0"],
                     ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                    ] + [["pin", Q(n), ["uuid", uid()]] for n in part["pins"]]
        instances[ref] = {"x": cx, "y": cy, "rot": part["rot"], "mirror": part["mirror"], "pins": part["pins"], "node": node}

    for ref in CONN:
        if ref not in instances:
            raise ValueError(f"{ref} has connections but no symbol")
    for ref, inst in instances.items():
        if inst["pins"] and ref not in CONN:
            raise ValueError(f"{ref} has pins but no connections listed")
        unlisted = set(inst["pins"]) - set(CONN.get(ref, {}))
        if unlisted:
            raise ValueError(f"{ref}: pins {sorted(unlisted)} not listed")

    items = []
    power_nodes = []
    pwr_n = [0]

    def power_symbol(lid, px, py, rot):
        pwr_n[0] += 1
        ref = f"#PWR{pwr_n[0]:03d}" if lid != "power:PWR_FLAG" else f"#FLG{pwr_n[0]:03d}"
        value = str(prop(libs[lid], "Value")[2])
        pins = pins_of(libs[lid])
        return ["symbol", ["lib_id", Q(lid)], ["at", f"{px:g}", f"{py:g}", f"{rot:g}"], ["unit", "1"],
                ["in_bom", "yes"], ["on_board", "yes"], ["uuid", uid()],
                ["property", Q("Reference"), Q(ref), ["id", "0"], ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Value"), Q(value), ["id", "1"], ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Footprint"), Q(""), ["id", "2"], ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ["property", Q("Datasheet"), Q(""), ["id", "3"], ["at", f"{px:g}", f"{py:g}", "0"],
                 ["effects", ["font", ["size", "1.27", "1.27"]], "hide"]],
                ] + [["pin", Q(n), ["uuid", uid()]] for n in pins], ref, value

    # power symbols point away from the part: their own pin sits at their origin
    away_rot = {(0, -1): 0, (0, 1): 180, (1, 0): 270, (-1, 0): 90}

    def terminate(net, ex, ey, ox, oy):
        if net in POWER_NETS:
            rot = away_rot[(ox, oy)] if net != "GND" else away_rot[(-ox, -oy)]
            node, ref, value = power_symbol(POWER_NETS[net], ex, ey, rot)
            power_nodes.append((node, ref, value))
            return
        ang, just = {(1, 0): (0, "left"), (-1, 0): (180, "right"), (0, -1): (90, "left"), (0, 1): (270, "right")}[(ox, oy)]
        items.append(["label", Q(net), ["at", f"{ex:g}", f"{ey:g}", str(ang)],
                      ["effects", ["font", ["size", "1.27", "1.27"]], ["justify", just, "bottom"]], ["uuid", uid()]])

    for ref, conns in CONN.items():
        inst = instances[ref]
        for number, net in conns.items():
            (px, py), (ox, oy) = pin_endpoint(inst, number)
            if net is None:
                items.append(["no_connect", ["at", f"{px:g}", f"{py:g}"], ["uuid", uid()]])
                continue
            ex, ey = round(px + ox * 2.54, 2), round(py + oy * 2.54, 2)
            items.append(["wire", ["pts", ["xy", f"{px:g}", f"{py:g}"], ["xy", f"{ex:g}", f"{ey:g}"]],
                          ["stroke", ["width", "0"], ["type", "default"], ["color", "0", "0", "0", "0"]], ["uuid", uid()]])
            terminate(net, ex, ey, ox, oy)

    for title, fx0, fy0, fw, fh in frames:
        pts = [(fx0, fy0), (fx0 + fw, fy0), (fx0 + fw, fy0 + fh), (fx0, fy0 + fh), (fx0, fy0)]
        items.append(["polyline", ["pts"] + [["xy", f"{snap(a):g}", f"{snap(b):g}"] for a, b in pts],
                      ["stroke", ["width", "0"], ["type", "dash"], ["color", "0", "0", "0", "0"]], ["uuid", uid()]])
        items.append(["text", Q(title), ["at", f"{snap(fx0) + 2.54:g}", f"{snap(fy0) + 5.08:g}", "0"],
                      ["effects", ["font", ["size", "2.54", "2.54"], ["thickness", "0.508"], "bold"], ["justify", "left", "bottom"]],
                      ["uuid", uid()]])

    # power flags in a row under the groups, each on a stub with its net's label or power symbol
    fx, fy = group_x0 + 5.08, snap(gy + grow_h + 15.24)
    items.append(["text", Q("power flags (ERC)"), ["at", f"{snap(group_x0):g}", f"{fy - 7.62:g}", "0"],
                  ["effects", ["font", ["size", "2.54", "2.54"], ["thickness", "0.508"], "bold"], ["justify", "left", "bottom"]],
                  ["uuid", uid()]])
    for net in FLAGGED:
        node, ref, value = power_symbol("power:PWR_FLAG", fx, fy, 0)
        power_nodes.append((node, ref, value))
        ex, ey = fx, fy + 2.54
        items.append(["wire", ["pts", ["xy", f"{fx:g}", f"{fy:g}"], ["xy", f"{ex:g}", f"{ey:g}"]],
                      ["stroke", ["width", "0"], ["type", "default"], ["color", "0", "0", "0", "0"]], ["uuid", uid()]])
        terminate(net, ex, ey, 0, 1)
        fx += 17.78

    keep_heads = {"version", "generator", "uuid", "paper", "title_block"}
    out = [c for c in sch if not isinstance(c, list) or c[0] in keep_heads]
    out = [c if not (isinstance(c, list) and c[0] == "paper") else ["paper", Q("A2")] for c in out]
    out.append(["lib_symbols"] + [libs[k] for k in sorted(libs)])
    out += items
    out += [inst["node"] for inst in instances.values()]
    out += [n for n, _, _ in power_nodes]
    out.append(["sheet_instances", ["path", Q("/"), ["page", Q("1")]]])
    sym_inst = ["symbol_instances"]
    for inst in instances.values():
        n = inst["node"]
        sym_inst.append(["path", Q("/" + kid(n, "uuid")[1]), ["reference", prop(n, "Reference")[2]], ["unit", "1"],
                         ["value", prop(n, "Value")[2]], ["footprint", prop(n, "Footprint")[2]]])
    for n, ref, value in power_nodes:
        sym_inst.append(["path", Q("/" + kid(n, "uuid")[1]), ["reference", Q(ref)], ["unit", "1"], ["value", Q(value)],
                         ["footprint", Q("")]])
    out.append(sym_inst)
    SCH.write_text(dump(out) + "\n")
    print("removed:", " ".join(sorted(r for r in removed if not r.startswith("#"))))
    print(f"expected nets written to {Path(__file__).parent / 'v3_expected.txt'}")
    with open(Path(__file__).parent / "v3_expected.txt", "w") as f:
        for ref, conns in CONN.items():
            for number, net in conns.items():
                f.write(f"{ref} {number} {net}\n")


main()
