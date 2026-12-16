import argparse
import functools
import os
import re
import resource
import signal
import sys
import traceback
import zlib
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from bbs_listing import BbsListing, read_listing
from games import loads_json
from to_c import LUA_HEADER, cart_identifier, cart_sections, process_cart

PICOPICO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PICOPICO / "lua-but-worse"))
from lbw.kindchecks import KindChecks  # noqa: E402
from lbw.builtin_headers import ApiSpec  # noqa: E402
from lbw.cartfold import Folding  # noqa: E402
from lbw.compile import CompiledCart  # noqa: E402
from lbw.compile_cache import CompileInputs, cache_from_environment, cached_compile  # noqa: E402
from lbw.evaluate import load_evaluator  # noqa: E402
from lbw import p8scii  # noqa: E402

CONSOLE_API = ApiSpec(PICOPICO / "src" / "console_api.h", "CONSOLE_API", "p8_", "CONSOLE_DIRECT_API")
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


# the characters a line of pico-8's cartridge label holds; a title longer than that is cut there as the label cuts it,
# and the console's own fields are as long
LABEL_LINE_CHARS = 31
# a version as the console shows it, after the author
VERSION_CHARS = 15


@dataclass(frozen=True)
class Labelled:
    """A version the BBS lists the cart with, added to its post's title in its own: "1.2" of "Slimeclimb 1.2"."""
    text: str


@dataclass(frozen=True)
class Revision:
    """The upload of the cart the BBS has, for a cart listed with no version of its own: mot_taxi-7's 7."""
    number: int


Version = Labelled | Revision


@dataclass(frozen=True)
class Bbs:
    """What the BBS lists the cart by (scripts/bbs_listing.py)."""
    name: str
    author: str
    version: Version


@dataclass(frozen=True)
class CodeComment:
    """The two lines of text pico-8 draws on the cart's label, P8SCII as pico-8 prints it: lowercase letters are its
    capitals and uppercase ones its small capitals. Empty for a line it draws nothing on; not both."""
    title: bytes
    author: bytes

    def __post_init__(self):
        assert self.title or self.author, "a cart whose label has neither line is Untitled"


@dataclass(frozen=True)
class Untitled:
    pass


CartInfo = Bbs | CodeComment | Untitled

# a version added to a title: "1.2", "v1.4.3", "(v1.4.3)"
VERSION_SUFFIX = re.compile(r"\(?(v?[0-9]+(?:\.[0-9]+)*[a-z]?)\)?", re.IGNORECASE)


def bbs_info(listing: BbsListing) -> Bbs:
    """The cart's name is its post's title; the cart's own title adds the version to that, when it has one. A post
    titled in characters pico-8 has none for names it by the cart's own title, which splore lists it by."""
    try:
        p8scii.encode(listing.thread)
    except ValueError:
        return Bbs(listing.title, listing.author, Revision(listing.lid.revision))
    extends = listing.title.casefold().startswith(listing.thread.casefold())
    version = VERSION_SUFFIX.fullmatch(listing.title[len(listing.thread):].strip(" ")) if extends else None
    if version is None:
        return Bbs(listing.thread, listing.author, Revision(listing.lid.revision))
    return Bbs(listing.thread, listing.author, Labelled(version.group(1)))


def label_line(line: str) -> bytes:
    """What pico-8 draws on the label for a line of code: a comment without the "--" and one space after it. A line
    that isn't a comment draws nothing, nor does an indented one or a comment of nothing but spaces."""
    if not line.startswith("--"):
        return b""
    text = line[2:].removeprefix(" ")
    if text.strip(" ") == "":
        return b""
    encoded = p8scii.encode(text)
    if 0 in encoded:
        raise ValueError(f"the label line {text!r} holds a NUL, which ends a C string")
    return encoded[:LABEL_LINE_CHARS]


def code_comment(lua: str) -> CodeComment | Untitled:
    """The title and author pico-8 0.2.7 draws on the label when it saves a .p8.png: the code's first line and its
    second, each on its own. It skips no blank lines, so a title on the second line is drawn where the author goes."""
    lines = lua.split("\n", 2)
    title, author = label_line(lines[0]), label_line(lines[1]) if len(lines) > 1 else b""
    if not title and not author:
        return Untitled()
    return CodeComment(title, author)


def bbs_text(text: str) -> bytes:
    """The BBS's text in P8SCII, cases swapped so it reads as it does on the BBS: pico-8's capitals are its lowercase
    letters, as pasting into pico-8 swaps them."""
    encoded = p8scii.encode(text.swapcase())
    if 0 in encoded:
        raise ValueError(f"{text!r} holds a NUL, which ends a C string")
    return encoded


@dataclass(frozen=True)
class Shown:
    """What the console's menu and its catalogue show of a game, in P8SCII; empty for what it has none of."""
    name: bytes
    author: bytes
    version: bytes


def shown(info: CartInfo, cart_id: str) -> Shown:
    """The name is the BBS's, or the label's title, or else the cart's id."""
    match info:
        case Bbs(name, author, Labelled(text)):
            return Shown(bbs_text(name)[:LABEL_LINE_CHARS], bbs_text(author)[:LABEL_LINE_CHARS],
                         bbs_text(text)[:VERSION_CHARS])
        case Bbs(name, author, Revision(number)):
            return Shown(bbs_text(name)[:LABEL_LINE_CHARS], bbs_text(author)[:LABEL_LINE_CHARS], f"#{number}".encode())
        case CodeComment(title, author):
            return Shown(title or cart_id.encode(), author, b"")
        case Untitled():
            return Shown(cart_id.encode(), b"", b"")


def cart_info(cart: Path) -> CartInfo:
    listing = read_listing(cart)
    if listing is not None:
        return bbs_info(listing)
    return code_comment(cart_lua(cart))


def cart_shown(cart: Path) -> Shown:
    return shown(cart_info(cart), cart_identifier(cart))


def cart_assets(cart: Path) -> str:
    """The cart's assets as C, after its code: a CartAssets named cart_assets that the image header points at."""
    assets = process_cart(cart_identifier(cart), cart.read_bytes())
    listed, filename = cart_shown(cart), cart.name.encode()
    if len(filename) > 64:
        sys.exit(f"{cart}: file name too long for CartAssets (CART_FILENAME_MAX)")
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
            f"    .name = {c_string(listed.name)},",
            f"    .author = {c_string(listed.author)},",
            f"    .version = {c_string(listed.version)},",
            f"    .filename = {c_string(filename)},",
            "    .sections = {", *fields, "    },", "};", ""]
    return "\n".join(out)


class Compiler:
    """Compiles carts as the console runs them, each within the time and memory a compile gets, through the
    compiler's cache (LBW_CACHE) when the environment names one. Once made, it keeps the process's address space
    to that memory."""

    def __init__(self, evaluator_cache: Path, checks: KindChecks):
        # built the first time a compile isn't in the cache, which with every cart in it is never
        self.evaluator = functools.cache(lambda: load_evaluator(evaluator_cache))
        self.cache = cache_from_environment()
        self.checks = checks
        # only Linux enforces an address space limit
        if sys.platform == 'linux':
            _, hard = resource.getrlimit(resource.RLIMIT_AS)
            limit = COMPILE_MEMORY_LIMIT if hard == resource.RLIM_INFINITY else min(COMPILE_MEMORY_LIMIT, hard)
            resource.setrlimit(resource.RLIMIT_AS, (limit, hard))

    def compile(self, cart: Path) -> CompiledCart:
        try:
            with time_limited(cart):
                return cached_compile(self.cache, self.evaluator, CompileInputs(
                    cart_lua(cart), (CONSOLE_API,), "cart_exports", f"{cart.stem}.lua", False, self.checks,
                    Folding.BUILTINS_AND_FUNCTIONS))
        except MemoryError:
            sys.exit(f'{cart}: compiling it needed more than {COMPILE_MEMORY_LIMIT >> 30}GB')


def main():
    p = argparse.ArgumentParser(description='Compile pico-8 carts to C with lbw, for native execution')
    p.add_argument('--out-dir', type=Path, required=True)
    p.add_argument('--checked-kinds', action='store_true', help='test at runtime every kind the compiler relies on')
    p.add_argument('--cache', type=Path, required=True,
                   help='where the runtime the compiler runs builtins in is built and kept')
    p.add_argument('carts', nargs='+', type=Path)
    args = p.parse_args()
    compiler = Compiler(args.cache, KindChecks.CHECKED if args.checked_kinds else KindChecks.TRUSTED)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for cart in args.carts:
        out = args.out_dir / f'{cart_identifier(cart)}.c'
        compiled = compiler.compile(cart)
        write_if_changed(out, (compiled.c + cart_assets(cart)).encode())
        # the carts its load() and reload() calls can name, which scripts/games.py makes its game of
        names = compiled.cart_names
        write_if_changed(out.with_suffix('.loads'), loads_json(names.names, names.unknown).encode())
        # the label alone, as the cart packs it, for catalogues to show before a cart is downloaded
        label = process_cart(cart_identifier(cart), cart.read_bytes()).label
        write_if_changed(out.with_suffix('.label'), zlib.compress(label, 9) if label else b'')
        # and what the menu shows of it, for catalogues to list the game by before it's installed
        listed = cart_shown(cart)
        write_if_changed(out.with_suffix('.name'), listed.name)
        write_if_changed(out.with_suffix('.author'), listed.author)
        write_if_changed(out.with_suffix('.version'), listed.version)
        print(f'{cart} -> {out}', file=sys.stderr)


if __name__ == '__main__':
    main()
