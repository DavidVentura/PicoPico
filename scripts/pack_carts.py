"""Packs linked cart images into the carts partition: a directory, then the images back to back.

The firmware maps images by whole flash pages, so each image is linked for where in its first page it starts.
That takes two steps: `--offsets` works out every image's place from images linked at offset 0 and writes a
cart_offset.ld for each, and the images linked with those are then packed at the same places.
"""
import argparse
import re
import struct
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent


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


def layout(sizes: list[int]) -> list[int]:
    """Where in the partition each image of these sizes starts."""
    step = layout_constant("CART_IMAGE_ALIGN")
    offsets = []
    offset = layout_constant("CART_DIR_SIZE")
    for size in sizes:
        offsets.append(offset)
        offset = align(offset + size, step)
    return offsets


def pack(images: list[tuple[str, bytes]]) -> bytes:
    page = layout_constant("CART_PAGE_SIZE")
    id_len = layout_constant("CART_ID_LEN")
    dir_size = layout_constant("CART_DIR_SIZE")
    offsets = layout([len(image) for _, image in images])
    directory = struct.pack("<II", layout_constant("CART_DIR_MAGIC"), len(images))
    body = bytearray()
    for (cart_id, image), offset in zip(images, offsets):
        encoded = cart_id.encode()
        assert len(encoded) < id_len, f"cart id {cart_id} is too long"
        # the header's third word is the offset in its page the image was linked for
        linked_for = struct.unpack_from("<I", image, 8)[0]
        assert linked_for == offset % page, \
            f"{cart_id} was linked for 0x{linked_for:x} into its page but lands at 0x{offset % page:x}"
        directory += struct.pack(f"<{id_len}sI", encoded, offset)
        body += b"\xff" * (offset - dir_size - len(body))
        body += image
    assert len(directory) <= dir_size, "too many carts for the directory"
    return directory + b"\xff" * (dir_size - len(directory)) + bytes(body)


def write_offsets(probes: list[Path], out_dir: Path):
    """A cart_offset.ld per image, in out_dir/<cart id>/, from the images linked at offset 0."""
    page = layout_constant("CART_PAGE_SIZE")
    for probe, offset in zip(probes, layout([probe.stat().st_size for probe in probes])):
        script = out_dir / probe.stem / "cart_offset.ld"
        text = f"cart_offset = 0x{offset % page:x};\n"
        # left alone when unchanged, so carts whose place didn't move aren't linked again
        if script.exists() and script.read_text() == text:
            continue
        script.parent.mkdir(parents=True, exist_ok=True)
        script.write_text(text)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, help="the packed partition image")
    p.add_argument("--offsets", type=Path, help="instead, write each image's cart_offset.ld under this directory")
    p.add_argument("images", nargs="+", type=Path, help="linked cart images, named <cart id>.bin")
    args = p.parse_args()
    if args.offsets:
        write_offsets(args.images, args.offsets)
        return
    images = [(img.stem, img.read_bytes()) for img in args.images]
    packed = pack(images)
    capacity = partition_size("carts")
    if len(packed) > capacity:
        sizes = "\n".join(f"  {len(image) >> 10:5}KB {cart_id}" for cart_id, image in sorted(images, key=lambda kv: -len(kv[1])))
        raise SystemExit(f"the carts take {len(packed) >> 10}KB, but the carts partition holds {capacity >> 10}KB:\n{sizes}")
    args.out.write_bytes(packed)


if __name__ == "__main__":
    main()
