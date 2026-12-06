import argparse
import os
import resource
import signal
import sys
import traceback
import zlib
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from games import loads_json
from to_c import LUA_HEADER, cart_identifier, cart_sections, process_cart

PICOPICO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PICOPICO / "lua-but-worse"))
from lbw.c import KindChecks  # noqa: E402
from lbw.compile import compile_cart  # noqa: E402
from lbw.evaluate import load_evaluator  # noqa: E402
from lbw import p8scii  # noqa: E402

CONSOLE_API = (PICOPICO / "src" / "console_api.h", "CONSOLE_API", "p8_", "CONSOLE_DIRECT_API")
# carts compile in well under this; an analysis that blows up fails the build here instead of exhausting the
# machine's memory, as a parallel build compiles several carts at once
COMPILE_MEMORY_LIMIT = 1 << 30
# likewise for time: a cart compiles in seconds or its analysis blows up and never finishes, so a build fails here
# rather than leave a developer waiting. It's the compiler's own processor time, which other jobs of a parallel
# build don't stretch as they do the time on the clock.
COMPILE_TIME_LIMIT = 60
# the compiler's steps are the functions these call
COMPILE_DRIVERS = ("lbw/compile.py", "lbw/codegen.py")


def compile_phase(stack: traceback.StackSummary) -> str:
    """The step of the compile the stack is in: what the innermost frame of the driver calls, or the driver's
    frame itself."""
    driver = max(i for i, frame in enumerate(stack) if frame.filename.endswith(COMPILE_DRIVERS))
    step = stack[min(driver + 1, len(stack) - 1)]
    return f"{Path(step.filename).stem}.{step.name}"


@contextmanager
def time_limited(cart: Path):
    def exceeded(_signal, frame):
        stack = traceback.extract_stack(frame)
        print("".join(stack.format()), file=sys.stderr)
        print(f"compile of {cart} exceeded {COMPILE_TIME_LIMIT}s in {compile_phase(stack)}", file=sys.stderr,
              flush=True)
        # an exception could be caught by what it interrupts
        os._exit(1)

    signal.signal(signal.SIGPROF, exceeded)
    signal.setitimer(signal.ITIMER_PROF, COMPILE_TIME_LIMIT)
    try:
        yield
    finally:
        signal.setitimer(signal.ITIMER_PROF, 0)
        signal.signal(signal.SIGPROF, signal.SIG_DFL)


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


def c_string(text: bytes) -> str:
    """Bytes as a C string literal: printable ASCII as it is, but for " and \\ and ? (which could start a trigraph),
    and everything else in octal, whose three digits can't run into the next character."""
    return '"' + "".join(chr(b) if 0x20 <= b < 0x7f and b not in b'"\\?' else f"\\{b:03o}" for b in text) + '"'


# the characters a line of pico-8's cartridge label holds; a title longer than that is cut there as the label cuts it
LABEL_LINE_CHARS = 31


@dataclass(frozen=True)
class Named:
    # P8SCII, as pico-8 prints it: lowercase letters are its capitals and uppercase ones its small capitals
    text: bytes


@dataclass(frozen=True)
class Untitled:
    pass


Title = Named | Untitled


def cart_title(lua: str) -> Title:
    """The title pico-8 draws on the cart's label: the first line of its code when that's a comment, without the
    "--" and one space after it. pico-8 looks at that line only, so a title on a later line, or a comment indented
    on the first, is none; nor is a comment of nothing but spaces, which draws nothing."""
    first = lua.split("\n", 1)[0]
    if not first.startswith("--"):
        return Untitled()
    text = first[2:].removeprefix(" ")
    if text.strip(" ") == "":
        return Untitled()
    encoded = p8scii.encode(text)
    if 0 in encoded:
        raise ValueError(f"the title {text!r} holds a NUL, which ends a C string")
    return Named(encoded[:LABEL_LINE_CHARS])


def shown_name(title: Title, cart_id: str) -> bytes:
    """What the console's menu and its catalogue list a game as: its title, or its id for a cart without one."""
    match title:
        case Named(text):
            return text
        case Untitled():
            return cart_id.encode()


def cart_shown_name(cart: Path) -> bytes:
    return shown_name(cart_title(cart_lua(cart)), cart_identifier(cart))


def cart_assets(cart: Path) -> str:
    """The cart's assets as C, after its code: a CartAssets named cart_assets that the image header points at."""
    assets = process_cart(cart_identifier(cart), cart.read_bytes())
    name, filename = cart_shown_name(cart), cart.name.encode()
    if len(name) > 32 or len(filename) > 64:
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
        lua = cart_lua(cart)
        try:
            with time_limited(cart):
                compiled = compile_cart(evaluator, lua, [CONSOLE_API], source_name=f"{cart.stem}.lua",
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
        # and the name the menu lists it by, for catalogues to list the game by before it's installed
        write_if_changed(out.with_suffix('.name'), cart_shown_name(cart))
        print(f'{cart} -> {out}', file=sys.stderr)


if __name__ == '__main__':
    main()
