import argparse
import re
import subprocess
import sys
from pathlib import Path

from to_c import LUA_HEADER, cart_identifier, cart_sections

ENTRY_POINTS = {'init': '_init', 'update': '_update', 'update60': '_update60', 'draw': '_draw'}


def cart_lua(cart: Path) -> bytes:
    sections = cart_sections(cart.read_bytes())
    return b'\n'.join(sections[LUA_HEADER])


def compile_to_c(lua_but_worse: Path, lua: bytes) -> str:
    # run with an interpreter that has the compiler's dependencies (lark); the build passes it in
    result = subprocess.run([sys.executable, str(lua_but_worse / 'compiler.py'), '/dev/stdin'],
                            input=lua, stdout=subprocess.PIPE, check=True)
    return result.stdout.decode()


def exports_glue(c_code: str) -> str:
    def entry(fn: str) -> str:
        defined = re.search(rf'^TValue_t {fn}\(TVSlice_t \w+\) {{', c_code, re.MULTILINE)
        return fn if defined else 'NULL'

    fields = '\n'.join(f'    .{field} = {entry(fn)},' for field, fn in ENTRY_POINTS.items())
    return f'''
static const CartExports exports = {{
    .lua_main = _lua_main,
{fields}
}};

__attribute__((visibility("default"))) const CartExports* cart_exports(void) {{
    return &exports;
}}
'''


def main():
    p = argparse.ArgumentParser(description='Compile pico-8 carts to C with lua-but-worse, for native execution')
    p.add_argument('--lua-but-worse', type=Path, required=True)
    p.add_argument('--out-dir', type=Path, default=Path('src/generated/native'))
    p.add_argument('carts', nargs='+', type=Path)
    args = p.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for cart in args.carts:
        c_code = compile_to_c(args.lua_but_worse, cart_lua(cart))
        name = cart_identifier(cart)
        out = args.out_dir / f'{name}.c'
        out.write_text(c_code + exports_glue(c_code))
        print(f'{cart} -> {out}', file=sys.stderr)


if __name__ == '__main__':
    main()
