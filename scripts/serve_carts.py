"""Serves a build's compiled carts as a catalogue the console downloads from, or exports it for a static host.

A catalogue is a directory per console API, named by the ABI hash the carts were linked against (as 8 hex
digits), since a cart only loads on firmware with the same one. Carts are listed by name, a page at a time; each
page links to its neighbours, and the index to the first page and to the page each starting letter is on. Links
are relative to the catalogue's directory. Integers are little-endian:

    <abi>/index.bin     "PCI1"  u16 count  link first  u8 letters  {u8 letter  link page} * letters
    <abi>/page-<n>.bin  "PCP2"  link prev  link next  u8 count
                        {id[32]  name[32]  u32 size  u32 image_size  u32 crc32  u16 cover_len  cover[cover_len]} * count
    <abi>/<id>.cart     the cart file, as scripts/cart_file.py makes it

where size is the cart file's, image_size the part of it the console maps (its header's), a link is u8 length and its characters (length 0 for none), ids and names are NUL-padded, and a cover is the
cart's label at 96x96, sampled as the console's menu draws labels, two pixels to a byte (the left one in the low
nibble), zlib-compressed; cover_len 0 for a cart without a label.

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
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent


# cart_image_header's image_size, after magic, abi and link_offset
IMAGE_SIZE_OFFSET = 12


def layout_constant(name: str) -> int:
    header = (PICOPICO / "esp" / "cart_layout.h").read_text()
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)


LOADED_MAGIC = 0x314C4350  # "PCL1", scripts/cart_file.py --loaded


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
COVER_SIZE = 96
LABEL_SIZE = 128
FIELD_LEN = 32


# the label as the console's menu shows it: render_stretched takes 127 of its pixels to 96 with a 16.16 step
def cover(label_zlib: bytes) -> bytes:
    if not label_zlib:
        return b""
    packed = zlib.decompress(label_zlib)
    pixels = [packed[i // 2] >> (4 * (i % 2)) & 0xf for i in range(LABEL_SIZE * LABEL_SIZE)]
    step = ((LABEL_SIZE - 1) << 16) // COVER_SIZE
    sampled = [pixels[((y * step) >> 16) * LABEL_SIZE + ((x * step) >> 16)]
               for y in range(COVER_SIZE) for x in range(COVER_SIZE)]
    return zlib.compress(bytes(sampled[i] | sampled[i + 1] << 4 for i in range(0, len(sampled), 2)), 9)


def page_name(n: int) -> str:
    return f"page-{n}.bin"


def link(name: str | None) -> bytes:
    encoded = (name or "").encode()
    assert len(encoded) < 256
    return bytes([len(encoded)]) + encoded


def field(text: str) -> bytes:
    encoded = text.encode()
    if len(encoded) >= FIELD_LEN:
        raise SystemExit(f"{text}: longer than {FIELD_LEN - 1} bytes")
    return encoded.ljust(FIELD_LEN, b"\0")


def catalogue(build: Path) -> tuple[str, dict[str, bytes], int]:
    magics = (layout_constant("CART_MAGIC"), LOADED_MAGIC)
    abi, cart_dir = build_carts(build)
    labels = build / "generated" / "native"
    carts = []
    files: dict[str, bytes] = {}
    for path in sorted(cart_dir.glob("*.cart")):
        data = path.read_bytes()
        file_magic, file_abi = struct.unpack_from("<II", data)
        if file_magic not in magics:
            raise SystemExit(f"{path}: not a cart file")
        # left over from an earlier build against another firmware
        if file_abi != abi:
            print(f"skipping {path.name}: built for API {file_abi:08x}")
            continue
        files[f"{path.stem}.cart"] = data
        # the console shows the id without its source extension until the cart is installed and named by itself
        carts.append((path.stem.removesuffix("_p8").replace("_", " "), path.stem, data,
                      cover((labels / f"{path.stem}.label").read_bytes())))
    carts.sort(key=lambda c: c[0].lower())
    pages = [carts[i:i + PAGE_SIZE] for i in range(0, len(carts), PAGE_SIZE)] or [[]]
    letters: dict[str, str] = {}
    for n, page in enumerate(pages):
        body = b"PCP2" + link(page_name(n - 1) if n > 0 else None) + link(page_name(n + 1) if n + 1 < len(pages) else None)
        body += bytes([len(page)])
        for name, cart_id, data, image in page:
            letters.setdefault(name[:1].lower(), page_name(n))
            image_size = struct.unpack_from("<I", data, IMAGE_SIZE_OFFSET)[0]
            body += field(cart_id) + field(name) + struct.pack("<IIIH", len(data), image_size, zlib.crc32(data), len(image))
            body += image
        files[page_name(n)] = body
    index = b"PCI1" + struct.pack("<H", len(carts)) + link(page_name(0)) + bytes([len(letters)])
    for letter, page in letters.items():
        index += letter.encode()[:1] + link(page)
    files["index.bin"] = index
    return f"{abi:08x}", files, len(carts)


Catalogue = tuple[str, dict[str, bytes], int]


def export(catalogues: list[Catalogue], out: Path):
    for abi, files, count in catalogues:
        directory = out / abi
        directory.mkdir(parents=True, exist_ok=True)
        for name, data in files.items():
            (directory / name).write_bytes(data)
        print(f"{count} carts for API {abi} in {directory}")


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
        print(f"serving {count} carts for API {abi} on port {port}")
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
