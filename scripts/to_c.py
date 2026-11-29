import argparse
import os
import sys
import textwrap

from dataclasses import dataclass

from pathlib import Path

@dataclass
class GameCart:
    name: str
    gfx: bytes
    gff: bytes
    label: bytes
    map: bytes
    # pico-8's memory from 0x3100 to 0x42ff: 64 music patterns, then 64 sfx
    sound: bytes

def chunked(lst, chunk_size: int):
    return [lst[i:i + chunk_size] for i in range(0, len(lst), chunk_size)]

LUA_HEADER = b'__lua__'
LABEL_HEADER = b"__label__"

def cart_sections(data: bytes) -> dict:
    headers = [LUA_HEADER, b'__gfx__', b"__gff__", LABEL_HEADER, b"__map__", b"__sfx__", b"__music__"]

    sections = {}
    section = None
    for line in data.splitlines():
        if line in headers:
            section = line
            sections.setdefault(section, [])
            continue
        elif section is None:
            section = 'marker'
            sections.setdefault(section, [])
            continue
        sections[section].append(bytes(line))
    return sections

def process_cart(name: str, data: bytes) -> GameCart:
    sections = cart_sections(data)
    return GameCart(name=name,
                    gfx=pack_pixels(to_char_value(b''.join(sections.get(b'__gfx__', [])))),
                    gff=hex_digits_to_bytes(b''.join(sections.get(b'__gff__', []))),
                    label=pack_pixels(label_pixels(b''.join(sections.get(LABEL_HEADER, [])))),
                    map=hex_digits_to_bytes(b''.join(sections.get(b'__map__', []))),
                    sound=music_bytes(non_empty(sections, b'__music__')) + sfx_bytes(non_empty(sections, b'__sfx__')),
                    )

def non_empty(sections: dict, header: bytes) -> list[bytes]:
    return [line for line in sections.get(header, []) if line]

SFX_COUNT = 64
SFX_SIZE = 68
PATTERN_COUNT = 64
# every channel disabled (bit 6), on sfx 1..4: what pico-8 holds for a pattern that was never written
EMPTY_PATTERN = bytes([0x41, 0x42, 0x43, 0x44])

def sfx_bytes(lines: list[bytes]) -> bytes:
    """`__sfx__` lines (editor mode, speed, loop start, loop end, then 32 notes of pitch, waveform, volume and
    effect) in pico-8's memory layout: 32 little-endian note words, then those 4 header bytes."""
    assert len(lines) <= SFX_COUNT, f'{len(lines)} sfx'
    out = bytearray()
    for line in lines:
        assert len(line) == 168, f'sfx line of {len(line)} characters'
        header = hex_digits_to_bytes(line[:8])
        for k in range(32):
            digits = line[8 + k * 5: 8 + (k + 1) * 5]
            pitch = int(digits[0:2], 16)
            waveform = int(digits[2:3], 16)
            volume = int(digits[3:4], 16)
            effect = int(digits[4:5], 16)
            assert pitch < 64 and volume < 8 and effect < 8, f'bad note {digits!r}'
            # waveforms 8-15 are the custom instruments, flagged by bit 15
            word = pitch | (waveform & 7) << 6 | volume << 9 | effect << 12 | (waveform >> 3) << 15
            out += word.to_bytes(2, 'little')
        out += header
    return bytes(out.ljust(SFX_COUNT * SFX_SIZE, b'\0'))

def music_bytes(lines: list[bytes]) -> bytes:
    """`__music__` lines (`FF AABBCCDD`) in pico-8's memory layout: a pattern's flags are bit 7 of its 4 bytes."""
    assert len(lines) <= PATTERN_COUNT, f'{len(lines)} music patterns'
    out = bytearray()
    for line in lines:
        flags, channels = line.split(b' ')
        flags = int(flags, 16)
        channels = hex_digits_to_bytes(channels)
        assert len(channels) == 4 and all(c < 0x80 for c in channels), f'bad pattern {line!r}'
        out += bytes(c | ((flags >> i) & 1) << 7 for i, c in enumerate(channels))
    return bytes(out) + EMPTY_PATTERN * (PATTERN_COUNT - len(lines))

def hex_digits_to_bytes(data: bytes) -> bytes:
    """
    0xa 0xf -> 0xaf ...
    """
    ret = []
    for i in range(0, len(data), 2):
        ret.append(_to_char(data[i]) << 4 | _to_char(data[i+1]))
    return bytes(ret)

def _to_char(c: int) -> int:
    if c >= 97:
        return c - 87 # 'a'-'f' -> 10-15
    elif c >= 48 and c <= 57:
        return c - 48 # '0'-9' -> 0-9
    raise ValueError(f"Can't convert {c}")

def pack_pixels(pixels: bytes) -> bytes:
    """Pixels two to a byte, the left one in the low nibble: pico-8's own layout for the sprite sheet."""
    assert len(pixels) % 2 == 0, "pixel rows are 128 wide"
    return bytes(pixels[i] | (pixels[i + 1] << 4) for i in range(0, len(pixels), 2))

def to_char_value(data: bytes) -> bytes:
    """
    0-f -> 0-15
    """
    return bytes(map(_to_char, data))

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


def _nearest_color(rgb: tuple[int, int, int]) -> int:
    return min(range(16), key=lambda i: sum((a - b) ** 2 for a, b in zip(rgb, PALETTE[i])))


def label_pixels(data: bytes) -> bytes:
    """A label as 128x128 pixels of the 16 standard colors, which is all the console draws.

    Labels may use the secret palette (g-v, 16-31); those become the nearest standard color. A short label is
    padded with black."""
    if not data:
        return b''
    pixels = to_char_value(data)
    mapped = bytes(p if p < 16 else _nearest_color(SECRET_PALETTE[p - 16]) for p in pixels)
    return mapped.ljust(128 * 128, b'\0')


def path_to_identifier(p: Path) -> str:
    pname = os.path.basename(os.path.dirname(p)).replace('.', '_').replace('-', '_').replace('/', '_')
    bname = os.path.basename(p).replace('.', '_').replace('-', '_')
    return f'{pname}_{bname}'

def cart_identifier(p: Path) -> str:
    # also names the cart's native C source and its image in the carts partition
    return path_to_identifier(p).replace('carts_', '')

def _chunk(data: bytes, join: str='\n', brace_enclosed=True) -> str:
    assert data
    output = []

    if brace_enclosed:
        output.append('{')

    for chunk in chunked(data, 32):
        output.append('  ' + ', '.join([f'0x{b:02x}' for b in chunk]) + ',')

    if brace_enclosed:
        output.append('}')
    return join.join(output)

def _type(varname: str, uniq: str, data: bytes) -> str:
    if not data:
        return ''
    return f'const uint8_t {varname}_{uniq}[] = {_chunk(data)};'

def _ref(varname: str, uniq: str, data: bytes) -> str:
    # an empty section has no array; a NULL pointer variable wouldn't be a constant initializer in C
    return f'{varname}_{uniq}' if data else 'NULL'

def parse_cart(fname: Path) -> str:
    bname = cart_identifier(fname)
    cart = process_cart(bname, fname.read_bytes())
    return textwrap.dedent(f'''
    {_type('gfx', bname, cart.gfx)}
    {_type('gff', bname, cart.gff)}
    {_type('sound', bname, cart.sound)}
    {_type('map', bname, cart.map)}
    {_type('label', bname, cart.label)}
    GameCart cart_{bname} = {{
        // name_len
        {len(cart.name)},
        "{cart.name}",
        // gff_len
        {len(cart.gff)},
        {_ref('gff', bname, cart.gff)},
        // gfx_len
        {len(cart.gfx)},
        {_ref('gfx', bname, cart.gfx)},
        // sound_len
        {len(cart.sound)},
        {_ref('sound', bname, cart.sound)},
        // map_len
        {len(cart.map)},
        {_ref('map', bname, cart.map)},
        // label_len
        {len(cart.label)},
        {_ref('label', bname, cart.label)},
        "{bname}",
        "{fname.name}",
    }};
    ''')

def parse_raw(fname: Path) -> str:
    bname = path_to_identifier(fname)
    # newlines are formatting only; every other byte is a 0-f digit
    data = to_char_value(b''.join(fname.read_bytes().splitlines()))
    return '\n'.join([
        f'const uint16_t {bname}_len = {len(data)};',
        f'const uint8_t {bname}[] = ',
        _chunk(data, join='\n'),
        ';',
    ])

def parse_args():
    p = argparse.ArgumentParser(description='Embed pico-8 cart assets as C; each cart must also be compiled natively')
    p.add_argument('--emit-artifacts', action='store_true', help='also embed the console font and HUD sprites')
    p.add_argument('--cart-prefix', required=False, default='')
    p.add_argument('carts', nargs='+', type=Path)
    return p.parse_args()

def main():
    args = parse_args()
    if args.emit_artifacts:
        print(parse_raw(Path('artifacts/font.lua')))
        print(parse_raw(Path('artifacts/hud.p8')))

    for cart in args.carts:
        if not cart.is_file():
            sys.exit(f"'{cart}' does not exist or is not a file")
        print(parse_cart(cart))

    print(f'GameCart* {args.cart_prefix}carts[] = {{')
    for cart in args.carts:
        print(f'&cart_{cart_identifier(cart)},')
    print('};')

if __name__ == '__main__':
    main()
