"""Installs one of a build's games, every cart of it, without the catalogue's server or Wi-Fi; for development.

  install_game.py --build build GAME                  to the ESP, over its serial port (scripts/esp_console.py)
  install_game.py --build build-pc --store DIR GAME   into a PC's cart store (src/cart_store_host.c), such as
                                                      build-pc/store, the one pc_pico opens by default

GAME is the game's id, which is its entry's BBS id (libryinth), or its entry's .p8. The build's games.txt
(scripts/games.py) says which carts it has. The parts go in first and the entry last, as the console's store
installs them, and a cart the console doesn't take has the whole game removed again.
"""
import argparse
import struct
import zlib
from pathlib import Path

from host_store import StoredCart, read_index, write_index
from serve_carts import LOADED_MAGIC, build_carts, build_games, layout_constant
from to_c import cart_identifier


def game_carts(build: Path, game: str, magic: int) -> list[Path]:
    """The game's cart files in the order they install, checked to be built for this kind of console."""
    abi, cart_dir = build_carts(build)
    games = build_games(cart_dir)
    found = [carts for carts in games if carts[-1] == game]
    if not found:
        listed = ", ".join(sorted(carts[-1] for carts in games))
        raise SystemExit(f"{build} has no game {game}; it has {listed}")
    files = [cart_dir / f"{cart_id}.cart" for cart_id in found[0]]
    for file in files:
        file_magic, file_abi = struct.unpack_from("<II", file.read_bytes())
        if file_magic != magic:
            raise SystemExit(f"{file}: not a cart for this console; is {build} the right build?")
        if file_abi != abi:
            raise SystemExit(f"{file}: built for API {file_abi:08x}, the build's is {abi:08x}; is the build finished?")
    return files


def install_to_store(store: Path, game: str, files: list[Path]):
    """Writes the files, then carts.txt listing them in place of the game's carts before, which is when the game
    changes; the old carts' files no longer listed go last."""
    store.mkdir(parents=True, exist_ok=True)
    before = read_index(store)
    installed = []
    for file in files:
        data = file.read_bytes()
        temporary = store / f"{file.stem}.cart.new"
        temporary.write_bytes(data)
        temporary.replace(store / f"{file.stem}.cart")
        installed.append(StoredCart(file.stem, game, len(data), zlib.crc32(data)))
    ids = {cart.id for cart in installed}
    kept = [cart for cart in before if cart.game != game and cart.id not in ids]
    write_index(store, kept + installed)
    for cart in before:
        if cart.game == game and cart.id not in ids:
            (store / f"{cart.id}.cart").unlink(missing_ok=True)
    print(f"{game} installed in {store}: {' '.join(file.stem for file in files)}")


def install_over_serial(port_name: str, game: str, files: list[Path]):
    # pyserial, which a PC's store has no need of
    from esp_console import install, open_port, wait_line
    port = open_port(port_name, reset=False)
    log: list[str] = []
    if install(port, [(file, game) for file in files], log):
        print(f"{game} installed: {' '.join(file.stem for file in files)}")
        return
    port.write(f"remove {game}\n".encode())
    wait_line(port, "remove:", 10, log)
    raise SystemExit(f"{game}: not installed; what went in of it was removed again")


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--build", type=Path, required=True, help="the build whose games.txt and cart files to use")
    p.add_argument("game", help="the game's id, or its entry's .p8")
    target = p.add_mutually_exclusive_group()
    target.add_argument("--port", default="/dev/ttyUSB0", help="the ESP's serial port")
    target.add_argument("--store", type=Path, help="a PC's cart store directory")
    args = p.parse_args()
    game = cart_identifier(Path(args.game)) if args.game.endswith(".p8") else args.game
    if args.store:
        install_to_store(args.store, game, game_carts(args.build, game, LOADED_MAGIC))
    else:
        install_over_serial(args.port, game, game_carts(args.build, game, layout_constant("CART_MAGIC")))


if __name__ == "__main__":
    main()
