import argparse
import sys
from pathlib import Path

from to_c import LUA_HEADER, cart_identifier, cart_sections

PICOPICO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PICOPICO / "lua-but-worse"))
from lbw.compile import compile_source  # noqa: E402

CONSOLE_API = (PICOPICO / "src" / "console_api.h", "CONSOLE_API", "p8_")


def cart_lua(cart: Path) -> str:
    sections = cart_sections(cart.read_bytes())
    return b'\n'.join(sections[LUA_HEADER]).decode("utf-8")


def main():
    p = argparse.ArgumentParser(description='Compile pico-8 carts to C with lbw, for native execution')
    p.add_argument('--out-dir', type=Path, required=True)
    p.add_argument('carts', nargs='+', type=Path)
    args = p.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for cart in args.carts:
        out = args.out_dir / f'{cart_identifier(cart)}.c'
        out.write_text(compile_source(cart_lua(cart), [CONSOLE_API], source_name=f"{cart.stem}.lua"))
        print(f'{cart} -> {out}', file=sys.stderr)


if __name__ == '__main__':
    main()
