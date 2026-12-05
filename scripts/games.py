"""The games a build's listed carts make. A game is a listed cart, its entry, with the carts its load() and reload()
calls name, its parts, found next to it in the same directory, and the carts those name in turn. The console
installs, lists and removes a game as one, but runs its carts apart, as pico-8 does.

A name finds a cart as src/handoff.c's cart_name_stem has it: "#libryinth", "libryinth.p8" and "libryinth.p8.png"
all name libryinth-10.p8, a BBS version being no part of the name.

  games.py scan [--plan PLAN] CART...
      At configure time, before anything is compiled: every cart to build, the listed ones first, as a CMake list.
      The parts are the carts named by the string constants that look like cart names ("#name", "name.p8"), which
      the compiler's own names (below) are a few of. PLAN keeps the listed carts and those to build for manifest.

  games.py manifest --plan PLAN --loads DIR --out games.txt
      At build time: the games, from the names the compiler found each cart's calls can be given (<id>.loads in
      DIR, by scripts/compile_native_carts.py). Each line of games.txt is a game: its id, its entry's id (the same),
      then its parts' ids. A name that finds no cart, or finds one that wasn't built, a call given a name the
      compiler can't tell, and a cart that is part of two games are errors.
"""
import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path

PICOPICO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PICOPICO / "lua-but-worse"))
from lbw.lexer import Kind, tokenize  # noqa: E402
from to_c import LUA_HEADER, cart_identifier, cart_name_stem, cart_sections  # noqa: E402


def looks_like_cart_name(text: bytes) -> bool:
    return text.startswith(b"#") or text.endswith((b".p8", b".p8.png"))


def cart_name_constants(cart: Path) -> set[bytes]:
    """The cart's string constants that look like the name of a cart."""
    lua = b"\n".join(cart_sections(cart.read_bytes())[LUA_HEADER]).decode("utf-8")
    return {token.value for token in tokenize(lua) if token.kind == Kind.STRING and looks_like_cart_name(token.value)}


def carts_by_stem(directory: Path) -> dict[bytes, list[Path]]:
    found: dict[bytes, list[Path]] = {}
    for cart in sorted(directory.glob("*.p8")):
        found.setdefault(cart_name_stem(cart.name.encode()), []).append(cart)
    return found


@dataclass(frozen=True)
class Game:
    entry: Path
    parts: tuple[Path, ...]


@dataclass(frozen=True)
class Reached:
    parts: tuple[Path, ...]
    # the names that find no cart next to the entry, which scripts/fetch_game.py fetches from the BBS
    unfound: frozenset[bytes]


def reach(entry: Path) -> Reached:
    """The carts the entry's string constants name, and those they name in turn. A name that finds several carts
    adds none."""
    stems = carts_by_stem(entry.parent)
    reached = [entry]
    seen = {entry.resolve()}
    unfound = set()
    for cart in reached:
        for name in sorted(cart_name_constants(cart)):
            matches = stems.get(cart_name_stem(name), [])
            if not matches:
                unfound.add(name)
            if len(matches) == 1 and matches[0].resolve() not in seen:
                seen.add(matches[0].resolve())
                reached.append(matches[0])
    return Reached(tuple(reached[1:]), frozenset(unfound))


def scan(entries: list[Path]) -> list[Game]:
    """Each listed cart's game as far as its string constants tell: a superset of its parts, as not every such
    constant is given to load(). A name that finds no cart, or several, adds none; the manifest tells which of them
    the compiler found."""
    return [Game(entry, reach(entry).parts) for entry in entries]


class GamesError(Exception):
    pass


def select_games(entries: list[Path], games: str) -> list[Path]:
    """The entries of the games named, by id separated by commas, or every entry for "all"."""
    if games == "all":
        return entries
    wanted = games.split(",")
    by_id = {cart_identifier(entry): entry for entry in entries}
    missing = [game for game in wanted if game not in by_id]
    if missing:
        raise GamesError(f"no entry for {', '.join(missing)}; the entries are {', '.join(sorted(by_id))}")
    return [by_id[game] for game in wanted]


def carts_to_build(entries: list[Path], games: list[Game]) -> list[Path]:
    """The listed carts, then each part once."""
    out = list(entries)
    seen = {cart.resolve() for cart in entries}
    for game in games:
        for part in game.parts:
            if part.resolve() not in seen:
                seen.add(part.resolve())
                out.append(part)
    # a cart's id is its BBS id, so two versions of one cart, or two carts named alike in different places, collide
    by_id: dict[str, list[Path]] = {}
    for cart in out:
        by_id.setdefault(cart_identifier(cart), []).append(cart)
    clashes = [f"{cart_id}: {', '.join(map(str, carts))}" for cart_id, carts in by_id.items() if len(carts) > 1]
    if clashes:
        raise GamesError("carts that would share an id:\n  " + "\n  ".join(clashes))
    return out


@dataclass(frozen=True)
class Loads:
    """The cart names a cart's load() and reload() calls can be given, as the compiler found them."""
    names: frozenset[bytes]
    # some call can be given a name that isn't one of the cart's constant strings
    unknown: bool


def read_loads(path: Path) -> Loads:
    data = json.loads(path.read_text())
    return Loads(frozenset(name.encode("latin-1") for name in data["names"]), data["unknown"])


def loads_json(names: frozenset[bytes], unknown: bool) -> str:
    # names are bytes, which latin-1 keeps one for one
    return json.dumps({"names": sorted(name.decode("latin-1") for name in names), "unknown": unknown}, indent=1) + "\n"


def manifest(entries: list[Path], built: list[Path], loads_of) -> list[Game]:
    """The games, each cart in one, from the names the compiler found; every problem at once in a GamesError."""
    built_paths = {cart.resolve() for cart in built}
    problems = []
    games = []
    for entry in entries:
        stems = carts_by_stem(entry.parent)
        reached = [entry]
        seen = {entry.resolve()}
        for cart in reached:
            loads: Loads = loads_of(cart)
            if loads.unknown:
                problems.append(f"{cart}: load() or reload() is given a cart name that isn't one of the cart's "
                                "constant strings, so which carts its game needs can't be told")
            for name in sorted(loads.names):
                shown = name.decode("latin-1")
                matches = stems.get(cart_name_stem(name), [])
                if not matches:
                    problems.append(f"{cart}: loads {shown!r}, but {entry.parent} has no cart by that name")
                    continue
                if len(matches) > 1:
                    problems.append(f"{cart}: loads {shown!r}, which names several carts in {entry.parent}: "
                                    + ", ".join(m.name for m in matches))
                    continue
                part = matches[0]
                if part.resolve() not in built_paths:
                    problems.append(f"{cart}: loads {shown!r}, which is {part}, but the build doesn't have it; "
                                    "configure again")
                    continue
                if part.resolve() not in seen:
                    seen.add(part.resolve())
                    reached.append(part)
        games.append(Game(entry, tuple(reached[1:])))
    owner: dict[Path, Path] = {}
    for game in games:
        for cart in (game.entry, *game.parts):
            first = owner.setdefault(cart.resolve(), game.entry)
            if first == game.entry:
                continue
            if cart.resolve() in (game.entry.resolve(), first.resolve()):
                loader = first if cart.resolve() == game.entry.resolve() else game.entry
                problems.append(f"{cart} is listed as a game, but {loader}'s game loads it too; "
                                "list only the cart each game starts from")
            else:
                problems.append(f"{cart} is a part of both {first}'s game and {game.entry}'s; "
                                "a cart can only be part of one game")
    if problems:
        raise GamesError("\n".join(problems))
    return games


def games_txt(games: list[Game]) -> str:
    lines = []
    for game in games:
        entry = cart_identifier(game.entry)
        lines.append(" ".join([entry, entry, *(cart_identifier(part) for part in game.parts)]) + "\n")
    return "".join(lines)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = p.add_subparsers(dest="command", required=True)
    scanning = commands.add_parser("scan")
    scanning.add_argument("--plan", type=Path)
    # required, as leaving it out would build every game: all says so
    scanning.add_argument("--games", required=True, help="all, or the ids of the games to build, separated by commas")
    scanning.add_argument("carts", nargs="*", type=Path)
    manifesting = commands.add_parser("manifest")
    manifesting.add_argument("--plan", type=Path, required=True)
    manifesting.add_argument("--loads", type=Path, required=True, help="where compile_native_carts.py wrote <id>.loads")
    manifesting.add_argument("--out", type=Path, required=True)
    args = p.parse_args()

    if args.command == "scan":
        try:
            entries = select_games(args.carts, args.games)
            carts = carts_to_build(entries, scan(entries))
        except GamesError as problems:
            sys.exit(f"games.py: {problems}")
        if args.plan:
            args.plan.write_text(json.dumps({"entries": [str(c) for c in entries], "carts": [str(c) for c in carts]},
                                            indent=1) + "\n")
        print(";".join(str(c) for c in carts), end="")
        return

    plan = json.loads(args.plan.read_text())
    try:
        games = manifest([Path(c) for c in plan["entries"]], [Path(c) for c in plan["carts"]],
                         lambda cart: read_loads(args.loads / f"{cart_identifier(cart)}.loads"))
    except GamesError as problems:
        sys.exit(f"games.py: the listed carts don't make games:\n{problems}")
    text = games_txt(games)
    # left as it was, it keeps its time, so what depends on it isn't made again
    if not args.out.exists() or args.out.read_text() != text:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text)


if __name__ == "__main__":
    main()
