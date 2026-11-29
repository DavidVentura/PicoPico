"""Packs linked cart images into the carts partition: a directory, then each image on its own flash page.

The firmware maps images page by page at fixed addresses, so every image has to start on a page boundary.
"""
import argparse
import re
import struct
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent


def layout_constant(name: str) -> int:
    header = (PICOPICO / "esp" / "cart_layout.h").read_text()
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)


def pack(images: list[tuple[str, bytes]]) -> bytes:
    page = layout_constant("CART_PAGE_SIZE")
    id_len = layout_constant("CART_ID_LEN")
    directory = struct.pack("<II", layout_constant("CART_DIR_MAGIC"), len(images))
    body = b""
    offset = page
    for cart_id, image in images:
        encoded = cart_id.encode()
        assert len(encoded) < id_len, f"cart id {cart_id} is too long"
        directory += struct.pack(f"<{id_len}sI", encoded, offset)
        padded = image + b"\xff" * (-len(image) % page)
        body += padded
        offset += len(padded)
    assert len(directory) <= page, "too many carts for the directory page"
    return directory + b"\xff" * (page - len(directory)) + body


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("images", nargs="+", type=Path, help="linked cart images, named <cart id>.bin")
    args = p.parse_args()
    args.out.write_bytes(pack([(img.stem, img.read_bytes()) for img in args.images]))


if __name__ == "__main__":
    main()
