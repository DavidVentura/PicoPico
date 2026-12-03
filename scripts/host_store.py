"""Fills a PC console's cart store (src/cart_store_host.c) with cart files, replacing what it held, as flashing
carts.bin does the ESP's: each goes in as <id>.cart, named after its file, and carts.txt lists them.

    host_store.py --store DIR CART...
"""
import argparse
import shutil
import zlib
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--store", type=Path, required=True)
    p.add_argument("carts", type=Path, nargs="+")
    args = p.parse_args()
    if args.store.exists():
        shutil.rmtree(args.store)
    args.store.mkdir(parents=True)
    lines = []
    for cart in sorted(args.carts):
        data = cart.read_bytes()
        (args.store / f"{cart.stem}.cart").write_bytes(data)
        lines.append(f"{cart.stem} {len(data)} {zlib.crc32(data):08x}\n")
    (args.store / "carts.txt").write_text("".join(lines))


if __name__ == "__main__":
    main()
