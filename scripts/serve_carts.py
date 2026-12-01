"""Serves a build's compiled carts as a catalogue the console downloads from, or exports it for a static host.

A catalogue is a directory per console API, named by the ABI hash the carts were linked against (as 8 hex
digits), since a cart only loads on firmware with the same one:

    <abi>/index.json   {"abi": "<abi>", "carts": [{"id", "name", "size", "crc32", "label"}, ...]}
    <abi>/<id>.cart    the cart file, as scripts/cart_file.py makes it
    <abi>/<id>.label   its label, zlib-compressed with two pixels to a byte, for carts whose "label" is true

  serve_carts.py --build build                  serve on the local network
  serve_carts.py --build build --export DIR     write the same files under DIR
"""
import argparse
import http.server
import json
import re
import struct
import zlib
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent


def layout_constant(name: str) -> int:
    header = (PICOPICO / "esp" / "cart_layout.h").read_text()
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)


# the firmware this build made, whose ABI its vector script records
def firmware_abi(build: Path) -> int:
    script = (build / "esp-idf" / "esp" / "cart_vector.ld").read_text()
    return int(re.search(r"CART_ABI = (0x[0-9a-fA-F]+);", script).group(1), 16)


def catalogue(build: Path) -> tuple[str, dict, dict[str, bytes]]:
    labels = build / "generated" / "native"
    magic = layout_constant("CART_MAGIC")
    abi = firmware_abi(build)
    files: dict[str, bytes] = {}
    for path in sorted((build / "esp-idf" / "esp" / "carts").glob("*.cart")):
        data = path.read_bytes()
        file_magic, file_abi = struct.unpack_from("<II", data)
        if file_magic != magic:
            raise SystemExit(f"{path}: not a cart file")
        # left over from an earlier build against another firmware
        if file_abi != abi:
            print(f"skipping {path.name}: built for API {file_abi:08x}")
            continue
        files[path.stem] = data
        label = (labels / f"{path.stem}.label").read_bytes()
        if label:
            files[f"{path.stem}.label"] = label
    index = {"abi": f"{abi:08x}", "carts": [
        # the console shows the id without its source extension until the cart is installed and named by itself
        {"id": cart_id, "name": cart_id.removesuffix("_p8").replace("_", " "), "size": len(data),
         "crc32": zlib.crc32(data), "label": f"{cart_id}.label" in files}
        for cart_id, data in files.items() if not cart_id.endswith(".label")]}
    return f"{abi:08x}", index, files


def export(abi: str, index: dict, files: dict[str, bytes], out: Path):
    directory = out / abi
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "index.json").write_text(json.dumps(index))
    for name, data in files.items():
        (directory / (name if name.endswith(".label") else f"{name}.cart")).write_bytes(data)
    print(f"{len(index['carts'])} carts for API {abi} in {directory}")


def serve(abi: str, index: dict, files: dict[str, bytes], port: int):
    paths = {f"/{abi}/index.json": json.dumps(index).encode()}
    paths.update({f"/{abi}/{name if name.endswith('.label') else name + '.cart'}": data for name, data in files.items()})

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
    print(f"serving {len(index['carts'])} carts for API {abi} on port {port}")
    server.serve_forever()


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--build", type=Path, default=PICOPICO / "build", help="the ESP build directory")
    p.add_argument("--export", type=Path, help="write the catalogue here instead of serving it")
    p.add_argument("--port", type=int, default=8008)
    args = p.parse_args()
    abi, index, files = catalogue(args.build)
    if args.export:
        export(abi, index, files, args.export)
    else:
        serve(abi, index, files, args.port)


if __name__ == "__main__":
    main()
