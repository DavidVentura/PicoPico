"""Copy a footprint with its thermal vias (heatsink through-hole pads) widened to JLCPCB's 2-layer via minimum.

    python3 scripts/jlc_thermal_vias.py SOURCE.kicad_mod picopico.pretty NAME
"""
import re
import sys
from pathlib import Path

# JLCPCB 1-2 layer boards: via hole >= 0.3, via diameter >= 0.5; the 0.15 ring keeps the drill off the pad edge
MIN_DRILL = 0.3
MIN_RING = 0.15

PAD = re.compile(r'\(pad (\S+) thru_hole circle (\(at [^)]*\)) \(size ([\d.]+) ([\d.]+)\) \(drill ([\d.]+)\)(.*?pad_prop_heatsink)')


def widen(match):
    number, at, w, h, drill, rest = match.groups()
    if w != h:
        raise SystemExit(f"thermal via {at} isn't round: {w} x {h}")
    new_drill = max(float(drill), MIN_DRILL)
    size = max(float(w), new_drill + 2 * MIN_RING)
    return f"(pad {number} thru_hole circle {at} (size {size:g} {size:g}) (drill {new_drill:g}){rest}"


def main(source, lib, name):
    text = Path(source).read_text()
    out, count = PAD.subn(widen, text)
    if count == 0:
        raise SystemExit(f"{source}: no thermal vias found")
    old_name = re.match(r'\((?:footprint|module) "?([^"\s]+)"?', out).group(1)
    out = out.replace(old_name, name, 1)
    Path(lib, f"{name}.kicad_mod").write_text(out)
    print(f"{name}: {count} thermal vias, drill >= {MIN_DRILL}")


if __name__ == "__main__":
    main(*sys.argv[1:])
