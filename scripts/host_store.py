"""Fills a PC or 3DS console's cart store (src/cart_store_host.c) with cart files, replacing what it held, for
tests that need carts installed: each cart of a game games.txt (scripts/games.py) lists goes in as <id>.cart,
named after its file, and carts.bin lists them with their game. A cart the scan built that no game loads, its guess at
a part, isn't installed.

    host_store.py --store DIR --games GAMES_TXT CART...
"""
import argparse
import os
import shutil
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

from cart_file import LISTING, LOADED_HEADER

INDEX = "carts.bin"
INDEX_MAGIC = 0x31534350  # "PCS1"
# src/cart_loaded.h's CartLoadedStored: the id and game NUL-padded, the size, the crc, the abi, then the cart's
# listing as its file has it
RECORD = struct.Struct(f"<32s32sIII{LISTING.size}s")


@dataclass(frozen=True)
class StoredCart:
    id: str
    game: str
    size: int
    crc: int
    abi: int
    listing: bytes

    @staticmethod
    def of_file(cart_id: str, game: str, data: bytes) -> "StoredCart":
        """A cart file as the console's store lists it once it's in."""
        abi = struct.unpack_from("<I", data, 4)[0]
        listing = data[LOADED_HEADER.size:LOADED_HEADER.size + LISTING.size]
        return StoredCart(cart_id, game, len(data), zlib.crc32(data), abi, listing)


def read_index(store: Path) -> list[StoredCart]:
    """carts.bin as the console reads it."""
    index = store / INDEX
    if not index.exists():
        return []
    data = index.read_bytes()
    magic, count = struct.unpack_from("<II", data)
    # the index is the store's own; one it didn't write is a bug or tampering
    if magic != INDEX_MAGIC or len(data) != 8 + count * RECORD.size:
        raise ValueError(f"{index}: not a store index")
    carts = []
    for cart_id, game, size, crc, abi, listing in RECORD.iter_unpack(data[8:]):
        carts.append(StoredCart(cart_id.rstrip(b"\0").decode(), game.rstrip(b"\0").decode(), size, crc, abi, listing))
    return carts


def write_index(store: Path, carts: list[StoredCart]):
    """Whole or not at all, as the console writes it: to a temporary name, then over the old one."""
    temporary = store / f"{INDEX}.new"
    records = b"".join(RECORD.pack(c.id.encode(), c.game.encode(), c.size, c.crc, c.abi, c.listing) for c in carts)
    temporary.write_bytes(struct.pack("<II", INDEX_MAGIC, len(carts)) + records)
    os.replace(temporary, store / INDEX)


def game_of(games_txt: Path) -> dict[str, str]:
    """Each cart's game, by their ids."""
    owner = {}
    for line in games_txt.read_text().splitlines():
        game, _entry, *parts = line.split()
        for cart_id in (game, *parts):
            owner[cart_id] = game
    return owner


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--store", type=Path, required=True)
    p.add_argument("--games", type=Path, required=True, help="the build's games.txt")
    p.add_argument("carts", type=Path, nargs="+")
    args = p.parse_args()
    owner = game_of(args.games)
    given = {cart.stem: cart for cart in args.carts}
    missing = sorted(set(owner) - set(given))
    if missing:
        raise SystemExit(f"{args.games} lists carts that weren't given: {', '.join(missing)}")
    if args.store.exists():
        shutil.rmtree(args.store)
    args.store.mkdir(parents=True)
    stored = []
    for cart in sorted(given[cart_id] for cart_id in owner):
        data = cart.read_bytes()
        (args.store / f"{cart.stem}.cart").write_bytes(data)
        stored.append(StoredCart.of_file(cart.stem, owner[cart.stem], data))
    write_index(args.store, stored)


if __name__ == "__main__":
    main()
