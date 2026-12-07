"""Fails if a cart's compiled object calls a 64-bit division helper (cart_vector.py's DIVISION_HELPERS).

  check_cart_object.py OBJECT...

For carts linked into a host's executable, where the host's libgcc would quietly supply the helper; carts for a
console are checked where they're linked or loaded.
"""
import argparse
from pathlib import Path

from elftools.elf.elffile import ELFFile

from cart_vector import DIVISION_HELPERS, division_helper_error


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("objects", type=Path, nargs="+")
    args = p.parse_args()
    for path in args.objects:
        with path.open("rb") as f:
            symtab = ELFFile(f).get_section_by_name(".symtab")
            called = {sym.name for sym in symtab.iter_symbols() if sym["st_shndx"] == "SHN_UNDEF"}
        for helper in DIVISION_HELPERS:
            if helper in called:
                raise SystemExit(f"{path}: {division_helper_error(helper)}")


if __name__ == "__main__":
    main()
