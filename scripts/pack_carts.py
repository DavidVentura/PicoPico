"""Packs cart files (scripts/cart_file.py) into the carts partition: a directory, then the files back to back.

Each file is placed on a CART_IMAGE_ALIGN boundary and its own addresses adjusted for where in its flash page
it lands, as the console does when it installs a cart. The relocations stay with the image, so a cart can be
moved again later.
"""
import argparse
import re
import struct
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent
RELOC_MAGIC = 0x434C4552
# cart_image_header: the word holding the offset into its page the image was adjusted for, and its size
LINK_OFFSET_WORD = 8
IMAGE_SIZE_WORD = 12


def layout_constant(name: str) -> int:
    header = (PICOPICO / "esp" / "cart_layout.h").read_text()
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)


def partition_size(name: str) -> int:
    """The size of a partition in partitions.csv."""
    for line in (PICOPICO / "partitions.csv").read_text().splitlines():
        fields = [f.strip() for f in line.split("#", 1)[0].split(",")]
        if fields[0] == name:
            return int(fields[4], 0)
    raise ValueError(f"partitions.csv has no {name} partition")


def align(value: int, to: int) -> int:
    return value + (-value % to)


def relocations(cart: bytes) -> tuple[list[int], list[int]]:
    """Image offsets of the cart's address words and of its call8s into the vector (scripts/cart_file.py)."""
    image_size = struct.unpack_from("<I", cart, IMAGE_SIZE_WORD)[0]
    at = align(image_size, 4)
    magic, count = struct.unpack_from("<II", cart, at)
    assert magic == RELOC_MAGIC, "no relocations after the image; is it a cart file?"
    words = list(struct.unpack_from(f"<{count}I", cart, at + 8))
    at += 8 + 4 * count
    (count,) = struct.unpack_from("<I", cart, at)
    return words, list(struct.unpack_from(f"<{count}I", cart, at + 4))


def place(cart: bytes, in_page: int) -> bytes:
    """The cart file adjusted for an image starting in_page into its page: its own addresses move by in_page,
    and its calls into the vector, which doesn't move, reach back that much further."""
    placed = bytearray(cart)
    assert struct.unpack_from("<I", placed, LINK_OFFSET_WORD)[0] == 0, "already placed"
    words, calls = relocations(cart)
    for offset in words:
        struct.pack_into("<I", placed, offset, struct.unpack_from("<I", placed, offset)[0] + in_page)
    for offset in calls:
        insn = placed[offset] | placed[offset + 1] << 8 | placed[offset + 2] << 16
        displacement = insn >> 6
        displacement = (displacement - 0x40000 if displacement & 0x20000 else displacement) - in_page // 4
        assert -0x20000 <= displacement < 0x20000, "a call into the vector out of call8's reach"
        insn = (insn & 0x3f) | (displacement & 0x3ffff) << 6
        placed[offset:offset + 3] = bytes((insn & 0xff, insn >> 8 & 0xff, insn >> 16))
    struct.pack_into("<I", placed, LINK_OFFSET_WORD, in_page)
    return bytes(placed)


def pack(carts: list[tuple[str, bytes]]) -> bytes:
    page = layout_constant("CART_PAGE_SIZE")
    id_len = layout_constant("CART_ID_LEN")
    dir_size = layout_constant("CART_DIR_SIZE")
    step = layout_constant("CART_IMAGE_ALIGN")
    directory = struct.pack("<II", layout_constant("CART_DIR_MAGIC"), len(carts))
    body = bytearray()
    for cart_id, cart in carts:
        encoded = cart_id.encode()
        assert len(encoded) < id_len, f"cart id {cart_id} is too long"
        offset = align(dir_size + len(body), step)
        body += b"\xff" * (offset - dir_size - len(body))
        directory += struct.pack(f"<{id_len}sI", encoded, offset)
        # the partition starts on a page, so the offset in it is the offset in the page
        body += place(cart, offset % page)
    assert len(directory) <= dir_size, "too many carts for the directory"
    return directory + b"\xff" * (dir_size - len(directory)) + bytes(body)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("carts", nargs="+", type=Path, help="cart files, named <cart id>.cart")
    args = p.parse_args()
    carts = [(c.stem, c.read_bytes()) for c in args.carts]
    packed = pack(carts)
    capacity = partition_size("carts")
    if len(packed) > capacity:
        sizes = "\n".join(f"  {len(cart) >> 10:5}KB {cart_id}" for cart_id, cart in sorted(carts, key=lambda kv: -len(kv[1])))
        raise SystemExit(f"the carts take {len(packed) >> 10}KB, but the carts partition holds {capacity >> 10}KB:\n{sizes}")
    args.out.write_bytes(packed)


if __name__ == "__main__":
    main()
