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
    sfx: bytes
    music: bytes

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
                    gfx=to_char_value(b''.join(sections.get(b'__gfx__', []))),
                    gff=hex_digits_to_bytes(b''.join(sections.get(b'__gff__', []))),
                    label=to_char_value(b''.join(sections.get(LABEL_HEADER, []))),
                    map=hex_digits_to_bytes(b''.join(sections.get(b'__map__', []))),
                    sfx=b''.join(sections.get(b'__sfx__', [])),
                    music=b'\n'.join(sections.get(b'__music__', []))
                    )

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

def to_char_value(data: bytes) -> bytes:
    """
    0-f -> 0-15
    """
    return bytes(map(_to_char, data))

def path_to_identifier(p: Path) -> str:
    pname = os.path.basename(os.path.dirname(p)).replace('.', '_').replace('-', '_').replace('/', '_')
    bname = os.path.basename(p).replace('.', '_').replace('-', '_')
    return f'{pname}_{bname}'

def cart_identifier(p: Path) -> str:
    # also names the cart's native C source and ELF, whose embedded linker symbols are derived from it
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

def elf_decls(bname: str, static_carts: bool) -> str:
    if static_carts:
        return ''
    # the build embeds the cart's native ELF as binary data under these linker symbols
    return f'extern const uint8_t _binary_{bname}_elf_start[]; extern const uint8_t _binary_{bname}_elf_end[];'

def elf_fields(bname: str, static_carts: bool) -> str:
    # statically linked carts have no image to load
    if static_carts:
        return 'NULL, NULL,'
    return f'_binary_{bname}_elf_start, _binary_{bname}_elf_end,'

def parse_cart(fname: Path, static_carts: bool) -> str:
    bname = cart_identifier(fname)
    cart = process_cart(bname, fname.read_bytes())
    return textwrap.dedent(f'''
    {elf_decls(bname, static_carts)}
    {_type('gfx', bname, cart.gfx)}
    {_type('gff', bname, cart.gff)}
    {_type('sfx', bname, cart.sfx)}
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
        // sfx_len
        {len(cart.sfx)},
        {_ref('sfx', bname, cart.sfx)},
        // map_len
        {len(cart.map)},
        {_ref('map', bname, cart.map)},
        // label_len
        {len(cart.label)},
        {_ref('label', bname, cart.label)},
        {elf_fields(bname, static_carts)}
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
    p.add_argument('--static-carts', action='store_true', help='carts are linked into the executable instead of embedded as ELF images')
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
        print(parse_cart(cart, args.static_carts))

    print(f'GameCart* {args.cart_prefix}carts[] = {{')
    for cart in args.carts:
        print(f'&cart_{cart_identifier(cart)},')
    print('};')

if __name__ == '__main__':
    main()
