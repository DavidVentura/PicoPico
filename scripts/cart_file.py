"""Makes a cart file: the cart's image, linked at the start of its windows, followed by its relocations.

A cart runs from wherever it lands in flash, mapped by whole 64KB pages, so it starts somewhere into its window.
Two kinds of code care where that is, and the relocations list both, so whoever places the image (the packer,
or the console installing a downloaded cart) can adjust them for the image's offset into its page:
- 32-bit words holding addresses of the cart's own code and data (function pointers, pointers into rodata),
  which move with it: the offset is added.
- call8s into the firmware's vector, which stays put while the cart moves: being PC-relative, their
  displacement shrinks by the offset.
Calls and literal loads within the cart move with it and need nothing.

Layout, little-endian: the image (header first, cart_layout.h), padded to 4 bytes, then RELOC_MAGIC, the number
of address words and the number of call8s, then their image offsets in increasing order, each as the gap from
the one before in ULEB128 (the first from 0): the words' gaps counted in words, the calls' in bytes. The lists
are long and dense, so most gaps take a byte.
"""
import argparse
import re
import struct
from pathlib import Path

from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection

PICOPICO = Path(__file__).resolve().parent.parent

R_XTENSA_32 = 1
R_XTENSA_SLOT0_OP = 20
RELOC_MAGIC = 0x324C4552  # "REL2"
# the header words the linker script fills with the cart's own addresses: the entry point and its assets
HEADER_ADDRESS_WORDS = (16, 20)


def layout_constant(name: str) -> int:
    header = (PICOPICO / "esp" / "cart_layout.h").read_text()
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)


def vector_address(value: int) -> bool:
    vector = layout_constant("CART_VECTOR_VADDR")
    return vector <= value < vector + layout_constant("CART_PAGE_SIZE")


def call8_target(image: bytes, offset: int) -> int | None:
    """Where the call8 at this image offset goes, if it is one."""
    insn = image[offset] | image[offset + 1] << 8 | image[offset + 2] << 16
    # CALLN: op0 5, n 2 is call8; an 18-bit signed word displacement from the next word after the call
    if insn & 0x3f != 0x25:
        return None
    displacement = insn >> 6
    if displacement & 0x20000:
        displacement -= 0x40000
    pc = layout_constant("CART_TEXT_VADDR") + offset
    return (pc & ~3) + (displacement << 2) + 4


def own_address(value: int) -> bool:
    """Whether an address is in the cart's own windows, which move with it."""
    text, rodata = layout_constant("CART_TEXT_VADDR"), layout_constant("CART_RODATA_VADDR")
    return text <= value < text + layout_constant("CART_TEXT_MAX") or \
        rodata <= value < rodata + layout_constant("CART_RODATA_MAX")


def image_offset(elf: ELFFile, vaddr: int) -> int:
    """Where in the image the byte at vaddr is: segments load at one address and run at another."""
    base = layout_constant("CART_TEXT_VADDR")
    for segment in elf.iter_segments(type="PT_LOAD"):
        if segment["p_vaddr"] <= vaddr < segment["p_vaddr"] + segment["p_filesz"]:
            return segment["p_paddr"] + (vaddr - segment["p_vaddr"]) - base
    raise ValueError(f"0x{vaddr:08x} isn't in the image")


def relocations(elf: ELFFile, image: bytes) -> tuple[list[int], list[int]]:
    """Image offsets of the address words, and of the call8s into the vector."""
    offsets = set(HEADER_ADDRESS_WORDS)
    calls = set()
    for section in elf.iter_sections():
        if not isinstance(section, RelocationSection):
            continue
        for reloc in section.iter_relocations():
            if reloc["r_info_type"] == R_XTENSA_SLOT0_OP:
                offset = image_offset(elf, reloc["r_offset"])
                target = call8_target(image, offset)
                if target is not None and vector_address(target):
                    calls.add(offset)
                continue
            if reloc["r_info_type"] != R_XTENSA_32:
                continue
            # The relocation says the word is an address; the word itself says whose. Its symbol and addend
            # can't: --emit-relocs keeps the addends of strings in merged sections, which the linker moved.
            offset = image_offset(elf, reloc["r_offset"])
            if own_address(struct.unpack_from("<I", image, offset)[0]):
                offsets.add(offset)
    for offset in HEADER_ADDRESS_WORDS:
        assert own_address(struct.unpack_from("<I", image, offset)[0]), "the header's addresses are the cart's own"
    return sorted(offsets), sorted(calls)


def uleb128(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7f
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def gaps(offsets: list[int], unit: int) -> bytes:
    out, previous = bytearray(), 0
    for offset in offsets:
        assert (offset - previous) % unit == 0
        out += uleb128((offset - previous) // unit)
        previous = offset
    return bytes(out)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--elf", type=Path, required=True, help="the cart linked with --emit-relocs")
    p.add_argument("--image", type=Path, required=True, help="its raw image, from objcopy -O binary")
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()
    image = args.image.read_bytes()
    with args.elf.open("rb") as f:
        offsets, calls = relocations(ELFFile(f), image)
    padded = image + b"\0" * (-len(image) % 4)
    args.out.write_bytes(padded + struct.pack("<III", RELOC_MAGIC, len(offsets), len(calls))
                         + gaps(offsets, 4) + gaps(calls, 1))


if __name__ == "__main__":
    main()
