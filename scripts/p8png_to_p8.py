"""Converts a pico-8 cartridge image (.p8.png, as the BBS serves them) to the .p8 text format.

The image's pixels carry the cart in the low two bits of each ARGB channel: 0x0000-0x42ff is the cart's ROM
(sprites, map, flags, music, sfx) and 0x4300-0x7fff its code, compressed in one of pico-8's two formats. The
label is the visible picture.
"""
import argparse
import sys
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "lua-but-worse"))
from lbw.p8scii import CHARS  # noqa: E402

# the old format's literal bytes 0x01-0x3b
OLD_LUT = "\n 0123456789abcdefghijklmnopqrstuvwxyz!#%(){}[]<>+=/*:;.,~_"

# PICO-8 0.1 appended one of these to a 60 fps cart's code when saving it, so that older players would run it, and
# PICO-8 drops it again when it loads the cart
FPS60_FOOTERS = (
    b"if(_update60)_update=function()_update60()_update_buttons()_update60()end",
    b"if(_update60)_update=function()_update60()_update60()end",
)

PALETTE = [
    (0, 0, 0), (29, 43, 83), (126, 37, 83), (0, 135, 81), (171, 82, 54), (95, 87, 79), (194, 195, 199),
    (255, 241, 232), (255, 0, 77), (255, 163, 0), (255, 236, 39), (0, 228, 54), (41, 173, 255), (131, 118, 156),
    (255, 119, 168), (255, 204, 170),
]
SECRET_PALETTE = [
    (41, 24, 20), (17, 29, 53), (66, 33, 54), (18, 83, 89), (116, 47, 41), (73, 51, 59), (162, 136, 121),
    (243, 239, 125), (190, 18, 80), (255, 108, 36), (168, 231, 46), (0, 181, 67), (6, 90, 181), (117, 70, 101),
    (255, 110, 89), (255, 157, 129),
]


def cart_bytes(img: "Image.Image") -> bytes:
    pixels = img.convert("RGBA").getdata()
    return bytes(((a & 3) << 6) | ((r & 3) << 4) | ((g & 3) << 2) | (b & 3) for r, g, b, a in pixels)


def decompress_old(data: bytes) -> bytes:
    length = (data[4] << 8) | data[5]
    out = bytearray()
    i = 8
    while len(out) < length:
        b = data[i]
        i += 1
        if b == 0:
            out.append(data[i])
            i += 1
        elif b < 0x3c:
            out.append(ord(OLD_LUT[b - 1]))
        else:
            offset = (b - 0x3c) * 16 + (data[i] & 0xf)
            count = (data[i] >> 4) + 2
            i += 1
            start = len(out) - offset
            for k in range(count):
                out.append(out[start + k])
    return bytes(out)


class Bits:
    """Reads the new format's bit stream, least significant bit first."""

    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def bit(self) -> int:
        b = (self.data[self.pos >> 3] >> (self.pos & 7)) & 1
        self.pos += 1
        return b

    def bits(self, n: int) -> int:
        return sum(self.bit() << i for i in range(n))


def decompress_pxa(data: bytes) -> bytes:
    length = (data[4] << 8) | data[5]
    r = Bits(data[8:])
    mtf = list(range(256))
    out = bytearray()
    while len(out) < length:
        if r.bit():
            extra = 0
            while r.bit():
                extra += 1
            index = r.bits(4 + extra) + (((1 << extra) - 1) << 4)
            ch = mtf.pop(index)
            mtf.insert(0, ch)
            out.append(ch)
            continue
        offset_bits = (5 if r.bit() else 10) if r.bit() else 15
        offset = r.bits(offset_bits) + 1
        if offset_bits == 10 and offset == 1:
            # a run of uncompressed bytes, ended by a zero
            while (ch := r.bits(8)) != 0:
                out.append(ch)
            continue
        count = 3
        while (part := r.bits(3)) == 7:
            count += part
        count += part
        start = len(out) - offset
        for k in range(count):
            out.append(out[start + k])
    return bytes(out)


def code_text(code: bytes) -> str:
    if code[:4] == b":c:\0":
        decompressed = decompress_old(code)
    elif code[:4] == b"\0pxa":
        decompressed = decompress_pxa(code)
    else:
        decompressed = code
    # PICO-8 reads the code as a C string, so a NUL ends it even inside the length a compressed format states;
    # PICO-8 0.1's old format counted the NUL that ended the code it saved
    raw = decompressed.split(b"\0", 1)[0]
    for footer in FPS60_FOOTERS:
        raw = raw.removesuffix(footer)
    return "".join(CHARS[b] for b in raw)


def nearest_color(rgb) -> int:
    colors = PALETTE + SECRET_PALETTE
    best = min(range(32), key=lambda i: sum((a - b) ** 2 for a, b in zip(rgb[:3], colors[i])))
    return best


def label_lines(img: "Image.Image") -> list[str]:
    # the label sits at (16, 24) in the 160x205 cartridge picture
    rgb = img.convert("RGB")
    digits = "0123456789abcdefghijklmnopqrstuv"
    return ["".join(digits[nearest_color(rgb.getpixel((16 + x, 24 + y)))] for x in range(128)) for y in range(128)]


def sfx_lines(rom: bytes) -> list[str]:
    lines = []
    for n in range(64):
        s = rom[0x3200 + n * 68: 0x3200 + (n + 1) * 68]
        line = f"{s[64]:02x}{s[65]:02x}{s[66]:02x}{s[67]:02x}"
        for k in range(32):
            note = s[k * 2] | (s[k * 2 + 1] << 8)
            pitch = note & 0x3f
            waveform = ((note >> 6) & 7) | ((note >> 15) << 3)
            line += f"{pitch:02x}{waveform:x}{(note >> 9) & 7:x}{(note >> 12) & 7:x}"
        lines.append(line)
    return lines


def music_lines(rom: bytes) -> list[str]:
    lines = []
    for n in range(64):
        p = rom[0x3100 + n * 4: 0x3100 + (n + 1) * 4]
        flags = (p[0] >> 7) | ((p[1] >> 7) << 1) | ((p[2] >> 7) << 2) | ((p[3] >> 7) << 3)
        lines.append(f"{flags:02x} " + "".join(f"{b & 0x7f:02x}" for b in p))
    return lines


def to_p8(img: "Image.Image") -> str:
    data = cart_bytes(img)
    rom, code = data[:0x4300], data[0x4300:0x8000]
    gfx = ["".join(f"{rom[y * 64 + x // 2] >> (4 * (x & 1)) & 0xf:x}" for x in range(128)) for y in range(128)]
    gff = [rom[0x3000 + row * 128: 0x3000 + (row + 1) * 128].hex() for row in range(2)]
    map_ = [rom[0x2000 + row * 128: 0x2000 + (row + 1) * 128].hex() for row in range(32)]
    sections = [
        "pico-8 cartridge // http://www.pico-8.com",
        "version 41",
        "__lua__",
        code_text(code),
        "__gfx__", *gfx,
        "__label__", *label_lines(img),
        "__gff__", *gff,
        "__map__", *map_,
        "__sfx__", *sfx_lines(rom),
        "__music__", *music_lines(rom),
    ]
    return "\n".join(sections) + "\n"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("png", type=Path, nargs="+")
    p.add_argument("--out-dir", type=Path, required=True)
    args = p.parse_args()
    # imported here, so the code's decoding runs where PIL isn't installed, as in the tests' environment
    from PIL import Image
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for png in args.png:
        out = args.out_dir / png.name.replace(".p8.png", ".p8")
        out.write_text(to_p8(Image.open(png)), encoding="utf-8")
        print(f"{png} -> {out}")


if __name__ == "__main__":
    main()
