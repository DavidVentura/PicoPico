import argparse
import resource
import sys
import zlib
from pathlib import Path

from games import loads_json
from to_c import LUA_HEADER, cart_identifier, cart_sections, process_cart

PICOPICO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PICOPICO / "lua-but-worse"))
from lbw.c import KindChecks  # noqa: E402
from lbw.compile import compile_cart  # noqa: E402
from lbw.evaluate import load_evaluator  # noqa: E402

CONSOLE_API = (PICOPICO / "src" / "console_api.h", "CONSOLE_API", "p8_", "CONSOLE_DIRECT_API")
# carts compile in well under this; an analysis that blows up fails the build here instead of exhausting the
# machine's memory, as a parallel build compiles several carts at once
COMPILE_MEMORY_LIMIT = 1 << 30


def write_if_changed(path: Path, data: bytes):
    # a file left as it was keeps its time, so builds don't compile again a cart whose C came out the same
    if path.exists() and path.read_bytes() == data:
        return
    path.write_bytes(data)


def cart_lua(cart: Path) -> str:
    sections = cart_sections(cart.read_bytes())
    return b'\n'.join(sections[LUA_HEADER]).decode("utf-8")


def c_bytes(name: str, data: bytes) -> str:
    rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    return f"static const uint8_t {name}[{max(len(data), 1)}] = {{\n    " + ",\n    ".join(rows or ["0"]) + "\n};\n"


def c_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def cart_assets(cart: Path) -> str:
    """The cart's assets as C, after its code: a CartAssets named cart_assets that the image header points at."""
    assets = process_cart(cart_identifier(cart), cart.read_bytes())
    name, filename = cart.stem, cart.name
    if len(name.encode()) > 32 or len(filename.encode()) > 64:
        sys.exit(f"{cart}: name or file name too long for CartAssets (CART_NAME_MAX, CART_FILENAME_MAX)")
    sections = {"CART_GFX": assets.gfx, "CART_GFF": assets.gff, "CART_MAP": assets.map, "CART_SOUND": assets.sound,
                "CART_LABEL": assets.label}
    out = ["", "// ---- assets ----", '#include "cart_assets.h"']
    fields = []
    for kind, data in sections.items():
        array = f"asset_{kind[5:].lower()}"
        packed = zlib.compress(data, 9) if data else b""
        out.append(c_bytes(array, packed))
        fields.append(f"        [{kind}] = {{{array}, {len(packed)}, {len(data)}}},")
    out += ["const CartAssets cart_assets = {",
            f"    .name = {c_string(name)},",
            f"    .filename = {c_string(filename)},",
            "    .sections = {", *fields, "    },", "};", ""]
    return "\n".join(out)


def main():
    p = argparse.ArgumentParser(description='Compile pico-8 carts to C with lbw, for native execution')
    p.add_argument('--out-dir', type=Path, required=True)
    p.add_argument('--checked-kinds', action='store_true', help='test at runtime every kind the compiler relies on')
    p.add_argument('--cache', type=Path, required=True,
                   help='where the runtime the compiler runs builtins in is built and kept')
    p.add_argument('carts', nargs='+', type=Path)
    args = p.parse_args()
    evaluator = load_evaluator(args.cache)

    # only Linux enforces an address space limit
    if sys.platform == 'linux':
        _, hard = resource.getrlimit(resource.RLIMIT_AS)
        limit = COMPILE_MEMORY_LIMIT if hard == resource.RLIM_INFINITY else min(COMPILE_MEMORY_LIMIT, hard)
        resource.setrlimit(resource.RLIMIT_AS, (limit, hard))
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for cart in args.carts:
        out = args.out_dir / f'{cart_identifier(cart)}.c'
        try:
            compiled = compile_cart(evaluator, cart_lua(cart), [CONSOLE_API], source_name=f"{cart.stem}.lua",
                                    kind_checks=KindChecks.CHECKED if args.checked_kinds else KindChecks.TRUSTED)
        except MemoryError:
            sys.exit(f'{cart}: compiling it needed more than {COMPILE_MEMORY_LIMIT >> 30}GB')
        write_if_changed(out, (compiled.c + cart_assets(cart)).encode())
        # the carts its load() and reload() calls can name, which scripts/games.py makes its game of
        names = compiled.cart_names
        write_if_changed(out.with_suffix('.loads'), loads_json(names.names, names.unknown).encode())
        # the label alone, as the cart packs it, for catalogues to show before a cart is downloaded
        label = process_cart(cart_identifier(cart), cart.read_bytes()).label
        write_if_changed(out.with_suffix('.label'), zlib.compress(label, 9) if label else b'')
        print(f'{cart} -> {out}', file=sys.stderr)


if __name__ == '__main__':
    main()
