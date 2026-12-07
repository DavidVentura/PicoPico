"""Makes a cart file: the cart's image, linked at the start of its windows, followed by its relocations.

A cart runs from wherever it lands in flash, mapped by whole 64KB pages, so it starts somewhere into its window.
Two kinds of code care where that is, and the relocations list both, so whoever places the image (the console
installing a cart) can adjust them for the image's offset into its page:
- 32-bit words holding addresses of the cart's own code and data (function pointers, pointers into rodata),
  which move with it: the offset is added.
- call8s into the firmware's vector, which stays put while the cart moves: being PC-relative, their
  displacement shrinks by the offset.
Calls and literal loads within the cart move with it and need nothing.

Layout, little-endian: the image (header first, cart_layout.h), padded to 4 bytes, then RELOC_MAGIC, the number
of address words and the number of call8s, then their image offsets in increasing order, each as the gap from
the one before in ULEB128 (the first from 0): the words' gaps counted in words, the calls' in bytes. The lists
are long and dense, so most gaps take a byte.

With --loaded, the cart is for a console that loads carts into RAM (any machine without the ESP's flash windows),
built as a position-independent shared object. Its loadable segments become the image, laid out from address 0,
and its dynamic relocations the two things a loader does to it wherever it lands: add the load address to the
cart's own pointers, and write the addresses of the console functions it imports, numbered as
scripts/cart_vector.py lists them. Each relocated word already holds its addend (the pointer's value for a load
address of 0), so the loader only adds. Layout, little-endian:

    LOADED_MAGIC  u32 abi  u32 0  u32 image_size  u32 memory_size  u32 entry  u32 assets  u32 words  u32 imports
    the image, padded to 4 bytes
    the relocated words' image offsets, as gaps counted in words like above
    the imports: for each, the gap to its word likewise, then the index of the function it takes

image_size sits where an ESP cart's does, so a catalogue reads both alike; memory_size adds what the image
doesn't carry (bss), zeroed at load. entry and assets are image offsets of cart_exports and cart_assets.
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


LOADED_MAGIC = 0x324C4350  # "PCL2"
# per machine: the word size, whether relocations carry their addend (RELA) or find it in place (REL), which types
# are the cart's own pointers, which take a symbol's address plus the addend, and which take the symbol's address
# alone: a GOT slot's, whose word in place is no addend but what lazy binding would jump to, such as ARM's PLT
LOADED_MACHINES = {
    "EM_X86_64": (8, True, {8}, {1}, {6, 7}),
    "EM_AARCH64": (8, True, {1027}, {257}, {1025, 1026}),
    "EM_ARM": (4, False, {23}, {2}, {21, 22}),
    "EM_386": (4, False, {8}, {1}, {6, 7}),
}


def loaded_cart(elf: ELFFile) -> bytes:
    from cart_vector import DIVISION_HELPERS, abi_hash, division_helper_error, loaded_symbols
    machine = elf["e_machine"]
    # the hash the console built for this machine has (cart_vector.py --machine)
    abi = abi_hash(loaded_symbols(machine), machine)
    if machine not in LOADED_MACHINES:
        raise SystemExit(f"carts can't be loaded on {machine} yet")
    word, rela, relative_types, absolute_types, slot_types = LOADED_MACHINES[machine]
    word_format = "<Q" if word == 8 else "<I"
    loads = [seg for seg in elf.iter_segments() if seg["p_type"] == "PT_LOAD"]
    image = bytearray(max(seg["p_vaddr"] + seg["p_filesz"] for seg in loads))
    memory_size = max(seg["p_vaddr"] + seg["p_memsz"] for seg in loads)
    for seg in loads:
        image[seg["p_vaddr"]:seg["p_vaddr"] + seg["p_filesz"]] = seg.data()
    imports = {name: i for i, name in enumerate(loaded_symbols(machine))}
    words, imported = [], []
    for section in elf.iter_sections():
        if not isinstance(section, RelocationSection) or section["sh_flags"] & 2 == 0:
            continue  # only the dynamic relocations, which are in the loaded image's segments
        table = elf.get_section(section["sh_link"])
        for reloc in section.iter_relocations():
            offset, kind = reloc["r_offset"], reloc["r_info_type"]
            if offset + word > len(image):
                raise SystemExit(f"a relocation at 0x{offset:x} is outside the image")
            addend = reloc["r_addend"] if rela else 0 if kind in slot_types else \
                struct.unpack_from(word_format, image, offset)[0]
            if kind in relative_types:
                struct.pack_into(word_format, image, offset, addend)
                words.append(offset)
                continue
            if kind not in absolute_types and kind not in slot_types:
                raise SystemExit(f"relocation type {kind} at 0x{offset:x} can't be loaded")
            symbol = table.get_symbol(reloc["r_info_sym"])
            if symbol["st_shndx"] != "SHN_UNDEF":
                struct.pack_into(word_format, image, offset, symbol["st_value"] + addend)
                words.append(offset)
                continue
            if symbol.name in DIVISION_HELPERS:
                raise SystemExit(division_helper_error(symbol.name))
            if symbol.name not in imports:
                raise SystemExit(f"the cart calls {symbol.name}, which the console doesn't give carts")
            struct.pack_into(word_format, image, offset, addend)
            imported.append((offset, imports[symbol.name]))
    own = {sym.name: sym["st_value"] for sym in elf.get_section_by_name(".symtab").iter_symbols()}
    words.sort()
    imported.sort()
    header = struct.pack("<9I", LOADED_MAGIC, abi, 0, len(image), memory_size, own["cart_exports"], own["cart_assets"],
                         len(words), len(imported))
    out = bytearray(header + image + b"\0" * (-len(image) % 4) + gaps(words, word))
    previous = 0
    for offset, index in imported:
        out += uleb128((offset - previous) // word) + uleb128(index)
        previous = offset
    return bytes(out)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--elf", type=Path, required=True, help="the cart linked with --emit-relocs, or the shared object")
    p.add_argument("--image", type=Path, help="its raw image, from objcopy -O binary (not for --loaded)")
    p.add_argument("--loaded", action="store_true", help="a cart for a console that loads carts into RAM")
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()
    if args.loaded:
        with args.elf.open("rb") as f:
            args.out.write_bytes(loaded_cart(ELFFile(f)))
        return
    image = args.image.read_bytes()
    with args.elf.open("rb") as f:
        offsets, calls = relocations(ELFFile(f), image)
    padded = image + b"\0" * (-len(image) % 4)
    args.out.write_bytes(padded + struct.pack("<III", RELOC_MAGIC, len(offsets), len(calls))
                         + gaps(offsets, 4) + gaps(calls, 1))


if __name__ == "__main__":
    main()
