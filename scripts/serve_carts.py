"""Serves a build's games as a catalogue the console downloads from, or exports it for a static host.

A catalogue is a directory per console API, named by the ABI hash the carts were linked against (as 8 hex
digits), since a cart only loads on firmware with the same one. It lists games, the build's games.txt
(scripts/games.py): a cart, or several that load() each other, which the console installs as one. Games are
listed by name, a page at a time; each page links to its neighbours, and the index to the first page and to the
page each starting letter is on. Links are relative to the catalogue's directory. Integers are little-endian:

    <abi>/index.bin     "PCI2"  u16 count  link first
    <abi>/page-<n>.bin  "PCP5"  link prev  link next  u8 count
                        {id[32]  name[32]  author[32]  version[32]  u32 size  u16 cover_len  cover[cover_len]
                         u8 carts  {id[32]  u32 size  u32 image_size  u32 crc32} * carts} * count
    <abi>/<id>.cart     a cart file, as scripts/cart_file.py makes it

where count is of games, a game's id is its entry's (the cart it starts from) and its size all its cart files'
together, its carts are listed in the order they install, the parts first and the entry last, a cart's size is
its file's and image_size the part of it the console maps (its header's), a link is u8 length and its characters
(length 0 for none), ids, names, authors and versions are NUL-padded, the name, author and version are what the
console's menu shows of the entry, in P8SCII (scripts/compile_native_carts.py), empty for what the entry doesn't say,
and a cover is the entry's label, 128x128, two pixels to a byte
(the left one in the low nibble), zlib-compressed; cover_len 0 for a game without a label.

A build is the ESP's (its carts linked for the console's flash) or a PC's (cart_file.py --loaded, for that
machine); --build can be given for several, and each gets its own directory.

  serve_carts.py --build build                  serve on the local network
  serve_carts.py --build build --build build-pc a catalogue for the console and for the PC
  serve_carts.py --build build --export DIR     write the same files under DIR
"""
import argparse
import http.server
import re
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent


# cart_image_header's image_size, after magic, abi and link_offset
IMAGE_SIZE_OFFSET = 12


def layout_constant(name: str) -> int:
    header = (PICOPICO / "esp" / "cart_layout.h").read_text()
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)


LOADED_MAGIC = 0x334C4350  # "PCL3", scripts/cart_file.py --loaded


# the ABI this build's console has and where its cart files are: an ESP build's vector script records its ABI,
# a PC build's cart_vector.py --abi-out
def build_carts(build: Path) -> tuple[int, Path]:
    vector = build / "esp-idf" / "esp" / "cart_vector.ld"
    if vector.exists():
        abi = int(re.search(r"CART_ABI = (0x[0-9a-fA-F]+);", vector.read_text()).group(1), 16)
        return abi, build / "esp-idf" / "esp" / "carts"
    loaded = build / "carts" / "abi"
    if loaded.exists():
        return int(loaded.read_text(), 16), build / "carts"
    raise SystemExit(f"{build}: neither an ESP build nor a PC one with cart files")


PAGE_SIZE = 10
LABEL_SIZE = 128
FIELD_LEN = 32


# the label as it is: the console's menu shows a cover as it shows an installed cart's label, the whole screen
def cover(label_zlib: bytes) -> bytes:
    if not label_zlib:
        return b""
    if len(zlib.decompress(label_zlib)) != LABEL_SIZE * LABEL_SIZE // 2:
        raise SystemExit(f"a label of {len(zlib.decompress(label_zlib))} bytes, not {LABEL_SIZE * LABEL_SIZE // 2}")
    return label_zlib


def page_name(n: int) -> str:
    return f"page-{n}.bin"


def link(name: str | None) -> bytes:
    encoded = (name or "").encode()
    assert len(encoded) < 256
    return bytes([len(encoded)]) + encoded


def field(text: bytes) -> bytes:
    if len(text) >= FIELD_LEN:
        raise SystemExit(f"{text!r}: longer than {FIELD_LEN - 1} bytes")
    return text.ljust(FIELD_LEN, b"\0")


def build_games(cart_dir: Path) -> list[list[str]]:
    """The build's games (scripts/games.py's games.txt), each as its carts' ids in the order they install: the
    parts, then the entry."""
    listed = cart_dir / "games.txt"
    if not listed.exists():
        raise SystemExit(f"{cart_dir}: no games.txt; is the build finished?")
    games = []
    for line in listed.read_text().splitlines():
        game, entry, *parts = line.split()
        assert game == entry, f"{listed}: {game}'s entry is {entry}, but a game is named by its entry"
        games.append([*parts, entry])
    return games


def cart_file(cart_dir: Path, cart_id: str, abi: int) -> bytes:
    path = cart_dir / f"{cart_id}.cart"
    data = path.read_bytes()
    file_magic, file_abi = struct.unpack_from("<II", data)
    if file_magic not in (layout_constant("CART_MAGIC"), LOADED_MAGIC):
        raise SystemExit(f"{path}: not a cart file")
    if file_abi != abi:
        raise SystemExit(f"{path}: built for API {file_abi:08x}, but the build's is {abi:08x}; is the build finished?")
    return data


@dataclass(frozen=True)
class Listed:
    """What the console's menu shows of a game, which scripts/compile_native_carts.py writes next to its entry's C."""
    name: bytes
    author: bytes
    version: bytes

    @staticmethod
    def read(native: Path, entry: str) -> "Listed":
        return Listed(*((native / f"{entry}.{part}").read_bytes() for part in ("name", "author", "version")))


def game_entry(listed: Listed, game: list[str], files: dict[str, bytes], image: bytes) -> bytes:
    """A game as a page lists it."""
    carts = b""
    for cart_id in game:
        data = files[f"{cart_id}.cart"]
        image_size = struct.unpack_from("<I", data, IMAGE_SIZE_OFFSET)[0]
        carts += field(cart_id.encode()) + struct.pack("<III", len(data), image_size, zlib.crc32(data))
    size = sum(len(files[f"{cart_id}.cart"]) for cart_id in game)
    assert len(game) < 256, f"{game[-1]}: too many carts for one game"
    return (field(game[-1].encode()) + field(listed.name) + field(listed.author) + field(listed.version) +
            struct.pack("<IH", size, len(image)) + image + bytes([len(game)]) + carts)


def catalogue(build: Path) -> tuple[str, dict[str, bytes], int]:
    abi, cart_dir = build_carts(build)
    # scripts/compile_native_carts.py's, next to each cart's C
    native = build / "generated" / "native"
    games = []
    files: dict[str, bytes] = {}
    for game in build_games(cart_dir):
        for cart_id in game:
            files[f"{cart_id}.cart"] = cart_file(cart_dir, cart_id, abi)
        entry = game[-1]
        # listed as the console's menu lists it once it's installed
        games.append((Listed.read(native, entry), game, cover((native / f"{entry}.label").read_bytes())))
    # by name, as the console sorts its own list: ignoring case, which in P8SCII is only ASCII's
    games.sort(key=lambda g: g[0].name.lower())
    pages = [games[i:i + PAGE_SIZE] for i in range(0, len(games), PAGE_SIZE)] or [[]]
    for n, page in enumerate(pages):
        body = b"PCP5" + link(page_name(n - 1) if n > 0 else None) + link(page_name(n + 1) if n + 1 < len(pages) else None)
        body += bytes([len(page)])
        for listed, game, image in page:
            body += game_entry(listed, game, files, image)
        files[page_name(n)] = body
    files["index.bin"] = b"PCI2" + struct.pack("<H", len(games)) + link(page_name(0))
    return f"{abi:08x}", files, len(games)


Catalogue = tuple[str, dict[str, bytes], int]


def export(catalogues: list[Catalogue], out: Path):
    for abi, files, count in catalogues:
        directory = out / abi
        directory.mkdir(parents=True, exist_ok=True)
        for name, data in files.items():
            (directory / name).write_bytes(data)
        print(f"{count} games for API {abi} in {directory}")


def serve(catalogues: list[Catalogue], port: int):
    paths = {f"/{abi}/{name}": data for abi, files, _ in catalogues for name, data in files.items()}

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = paths.get(self.path)
            if body is None:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    server = http.server.ThreadingHTTPServer(("0.0.0.0", port), Handler)
    for abi, _, count in catalogues:
        print(f"serving {count} games for API {abi} on port {port}")
    server.serve_forever()


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--build", type=Path, action="append", help="a build directory, ESP or PC; again for more")
    p.add_argument("--export", type=Path, help="write the catalogue here instead of serving it")
    p.add_argument("--port", type=int, default=8008)
    args = p.parse_args()
    catalogues = [catalogue(build) for build in args.build or [PICOPICO / "build"]]
    if len({abi for abi, _, _ in catalogues}) != len(catalogues):
        raise SystemExit("two of the builds are for the same console API")
    if args.export:
        export(catalogues, args.export)
    else:
        serve(catalogues, args.port)


if __name__ == "__main__":
    main()
