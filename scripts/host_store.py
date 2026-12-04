"""Fills a PC console's cart store (src/cart_store_host.c) with cart files, replacing what it held, for tests that
need carts installed: each goes in as <id>.cart, named after its file, and carts.txt lists them with the game
games.txt (scripts/games.py) says each is part of.

    host_store.py --store DIR --games GAMES_TXT CART...
"""
import argparse
import os
import shutil
import zlib
from dataclasses import dataclass
from pathlib import Path

INDEX = "carts.txt"


@dataclass(frozen=True)
class StoredCart:
    id: str
    game: str
    size: int
    crc: int


def read_index(store: Path) -> list[StoredCart]:
    """carts.txt as the console reads it: "id game size crc"."""
    index = store / INDEX
    if not index.exists():
        return []
    carts = []
    for line in index.read_text().splitlines():
        fields = line.split()
        # the index is the store's own; one it didn't write is a bug or tampering
        if len(fields) != 4:
            raise ValueError(f"{index}: not an \"id game size crc\" line: {line!r}")
        cart_id, game, size, crc = fields
        carts.append(StoredCart(cart_id, game, int(size), int(crc, 16)))
    return carts


def write_index(store: Path, carts: list[StoredCart]):
    """Whole or not at all, as the console writes it: to a temporary name, then over the old one."""
    temporary = store / f"{INDEX}.new"
    temporary.write_text("".join(f"{c.id} {c.game} {c.size} {c.crc:08x}\n" for c in carts))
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
    if args.store.exists():
        shutil.rmtree(args.store)
    args.store.mkdir(parents=True)
    stored = []
    for cart in sorted(args.carts):
        if cart.stem not in owner:
            raise SystemExit(f"{cart}: not a cart of any game in {args.games}")
        data = cart.read_bytes()
        (args.store / f"{cart.stem}.cart").write_bytes(data)
        stored.append(StoredCart(cart.stem, owner[cart.stem], len(data), zlib.crc32(data)))
    write_index(args.store, stored)


if __name__ == "__main__":
    main()
