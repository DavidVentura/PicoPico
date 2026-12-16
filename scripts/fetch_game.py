# /// script
# dependencies = ["pillow"]
# ///
"""Fetches the parts of a game that its entry's directory lacks from the PICO-8 BBS, as .p8 files next to it, and
what the BBS lists the game by.

  uv run scripts/fetch_game.py CART

CART is the game's entry, a .p8 or a .p8.png (made a .p8 next to it). Its parts are found as scripts/games.py
manifest finds them, from the names the compiler finds its load() and reload() calls can be given, so a launcher's
load("#"..level) is followed too; the carts are compiled for that, as a build would (through LBW_CACHE when it's
set). Each "#id" or "#id-version" that finds no cart is downloaded and saved as id-version.p8, and the carts it
names are looked for in turn. A name of a file, such as "level.p8", can't be fetched and is reported, as is an id
the BBS doesn't have; either makes the exit status 1. A cart whose calls can be given names the compiler can't tell
is reported too, as the parts named so aren't fetched. Configure and build never fetch.

An entry named as the BBS names a cart, id-version.p8, gets its listing (its post's title, its own title and its
author) saved next to it as id-version.bbs.json (scripts/bbs_listing.py), unless it's there already; the console
lists the game by it. An entry so named that the BBS doesn't have is reported likewise.

The BBS serves an id's latest version without saying which it is, so the version is the highest one
carts.lexaloffle.com has, if its image is the same as the one served; otherwise the cart is saved as id.p8.
"""
import argparse
import enum
import functools
import html.parser
import io
import itertools
import re
import struct
import sys
import urllib.error
import urllib.request
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from bbs_listing import BbsListing, Lid, listing_path  # noqa: E402
from games import Loads, carts_by_stem  # noqa: E402
from to_c import cart_name_stem  # noqa: E402

# an URL's body, or None if the server has nothing there (404)
Get = Callable[[str], bytes | None]
# a .p8.png's bytes to the .p8's text
Convert = Callable[[bytes], str]
# the names a cart's load() and reload() calls can be given, as the compiler finds them
NamesOf = Callable[[Path], Loads]


class FetchError(Exception):
    pass


@dataclass(frozen=True)
class BbsName:
    cart_id: str
    version: int | None

    def __post_init__(self):
        if re.fullmatch(r"[a-z0-9_]+", self.cart_id) is None:
            raise ValueError(f"not a BBS cart id: {self.cart_id!r}")

    @staticmethod
    def parse(name: bytes) -> "BbsName | None":
        """The BBS cart a load() name like "#id" or "#id-3" refers to; None for any other name."""
        found = re.fullmatch(rb"#([a-z0-9_]+)(?:-([0-9]+))?", name)
        if found is None:
            return None
        version = found.group(2)
        return BbsName(found.group(1).decode(), None if version is None else int(version))


def latest_url(cart_id: str) -> str:
    return f"https://www.lexaloffle.com/bbs/get_cart.php?cat=7&lid={cart_id}"


def version_url(cart_id: str, version: int) -> str:
    return f"https://carts.lexaloffle.com/{cart_id}-{version}.p8.png"


def validate_cart_png(url: str, data: bytes) -> None:
    if len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n":
        raise FetchError(f"{url}: the response is not a PNG")
    length, chunk, width, height = struct.unpack(">I4sII", data[8:24])
    if length != 13 or chunk != b"IHDR" or (width, height) != (160, 205):
        raise FetchError(f"{url}: the response is not a 160x205 PICO-8 cart image")


def version_png(cart_id: str, version: int, get: Get) -> bytes | None:
    """The image of that version of the cart; None if carts.lexaloffle.com has no such version."""
    url = version_url(cart_id, version)
    data = get(url)
    if data is None:
        return None
    validate_cart_png(url, data)
    return data


def served_version(cart_id: str, latest: bytes, get: Get) -> int | None:
    """The version of the latest image, if carts.lexaloffle.com's highest version is that image."""
    highest: tuple[int, bytes] | None = None
    # versions count up from 0 or 1, one per edit of the BBS post
    for version in itertools.count():
        data = version_png(cart_id, version, get)
        if data is None and (highest is not None or version > 0):
            break
        if data is not None:
            highest = (version, data)
    if highest is None or highest[1] != latest:
        return None
    return highest[0]


@dataclass(frozen=True)
class Download:
    file_stem: str
    png: bytes


def download(name: BbsName, get: Get) -> Download | None:
    """The cart's image and the name to save it by; None if the BBS has no such cart."""
    if name.version is not None:
        png = version_png(name.cart_id, name.version, get)
        if png is None:
            return None
        return Download(f"{name.cart_id}-{name.version}", png)
    url = latest_url(name.cart_id)
    data = get(url)
    # get_cart.php answers an id it doesn't have with an empty page
    if not data:
        return None
    validate_cart_png(url, data)
    version = served_version(name.cart_id, data, get)
    return Download(name.cart_id if version is None else f"{name.cart_id}-{version}", data)


def info_url(lid: Lid) -> str:
    return f"https://www.lexaloffle.com/bbs/cpost_lister3.php?nfo=1&lid={lid}"


def thread_url(lid: Lid) -> str:
    return f"https://www.lexaloffle.com/bbs/?pid={lid}"


@dataclass(frozen=True)
class CartInfo:
    """The BBS's info on a cart, as splore asks for it: "key:value" lines."""
    lid: Lid
    title: str
    author: str

    @staticmethod
    def parse(url: str, body: bytes) -> "CartInfo | None":
        """None for a cart the BBS doesn't have, which it answers with empty fields."""
        fields = {}
        for line in body.decode("utf-8").splitlines():
            key, colon, value = line.partition(":")
            if not colon or key in fields:
                raise FetchError(f"{url}: {line!r} is not a field of a cart's info")
            fields[key] = value
        if not {"lid", "title", "author"} <= set(fields):
            raise FetchError(f"{url}: no lid, title and author in {sorted(fields)}")
        if fields["lid"] == "":
            return None
        lid = Lid.parse(fields["lid"])
        if lid is None:
            raise FetchError(f"{url}: {fields['lid']!r} is not a BBS lid")
        return CartInfo(lid, fields["title"], fields["author"])


class ThreadPage(html.parser.HTMLParser):
    """The title of the post a cart's page shows, and the carts it plays."""

    def __init__(self):
        super().__init__()
        self.title: str | None = None
        self.players: set[str] = set()

    def handle_starttag(self, tag, attrs):
        found = dict(attrs)
        if tag == "meta" and found.get("property") == "og:title":
            self.title = found.get("content")
        element = found.get("id") or ""
        if element.startswith("cart_player_"):
            self.players.add(element.removeprefix("cart_player_"))


def thread_title(url: str, body: bytes, lid: Lid) -> str:
    """The title of the post the cart is in. The BBS answers a cart it has no post for with its front page, whose
    players are other carts'; a post shows the cart's latest revision, which may not be this one."""
    page = ThreadPage()
    page.feed(body.decode("utf-8"))
    page.close()
    played = {found.cart_id for found in map(Lid.parse, page.players) if found is not None}
    if lid.cart_id not in played:
        # as the parts of a game the BBS has, like libryinth_3, are only played by its entry's post
        raise FetchError(f"{url}: no post with {lid.cart_id} in it; if it's a part of a game, fetch the game's entry")
    if page.title is None:
        raise FetchError(f"{url}: the post has no title")
    return page.title


def bbs_listing(lid: Lid, get: Get) -> BbsListing | None:
    """What the BBS lists the cart by; None if it has no such cart."""
    url = info_url(lid)
    body = get(url)
    if body is None:
        raise FetchError(f"{url}: not found")
    info = CartInfo.parse(url, body)
    if info is None:
        return None
    if info.lid != lid:
        raise FetchError(f"{url}: the BBS answered with {info.lid}")
    url = thread_url(lid)
    body = get(url)
    if body is None:
        raise FetchError(f"{url}: not found")
    return BbsListing(lid, thread_title(url, body, lid), info.title, info.author)


class Reason(enum.Enum):
    NOT_BBS_ID = "is no BBS id (#id), so it can't be fetched"
    NOT_ON_BBS = "is not on the BBS"


@dataclass(frozen=True)
class Missing:
    name: bytes
    reason: Reason


@dataclass(frozen=True)
class Fetched:
    saved: tuple[Path, ...]
    missing: tuple[Missing, ...]
    # the carts whose calls can be given names the compiler can't tell
    untold: tuple[Path, ...] = ()


def fetch_listing(entry: Path, get: Get) -> Fetched:
    """The entry's listing, saved next to it, for an entry the BBS names and that has none yet."""
    lid = Lid.parse(entry.stem)
    path = listing_path(entry)
    if lid is None or path.exists():
        return Fetched((), ())
    listing = bbs_listing(lid, get)
    if listing is None:
        return Fetched((), (Missing(f"#{lid}".encode(), Reason.NOT_ON_BBS),))
    path.write_text(listing.to_json(), encoding="utf-8")
    return Fetched((path,), ())


@dataclass(frozen=True)
class Reached:
    # the names that find no cart next to the entry
    unfound: frozenset[bytes]
    untold: tuple[Path, ...]


def reach(entry: Path, names_of: NamesOf) -> Reached:
    """What the names of the entry's game's carts don't find, following those that find one cart next to it."""
    stems = carts_by_stem(entry.parent)
    reached = [entry]
    seen = {entry.resolve()}
    unfound = set()
    for cart in reached:
        for name in sorted(names_of(cart).names):
            matches = stems.get(cart_name_stem(name), [])
            if not matches:
                unfound.add(name)
            if len(matches) == 1 and matches[0].resolve() not in seen:
                seen.add(matches[0].resolve())
                reached.append(matches[0])
    return Reached(frozenset(unfound), tuple(cart for cart in reached if names_of(cart).unknown))


def looks_like_cart_name(name: bytes) -> bool:
    return name.startswith(b"#") or name.endswith((b".p8", b".p8.png"))


def fetch_game(entry: Path, get: Get, convert: Convert, names_of: NamesOf) -> Fetched:
    saved = []
    tried: set[bytes] = set()
    while True:
        # by stem, so "#lab_2" and "#lab_2-3" fetch one cart, as either name finds it
        unfound = reach(entry, names_of).unfound
        names = [n for n in sorted(unfound) if BbsName.parse(n) and cart_name_stem(n) not in tried]
        if not names:
            break
        for name in names:
            if cart_name_stem(name) in tried:
                continue
            tried.add(cart_name_stem(name))
            got = download(BbsName.parse(name), get)
            if got is None:
                continue
            path = entry.parent / f"{got.file_stem}.p8"
            path.write_text(convert(got.png), encoding="utf-8")
            saved.append(path)
    reached = reach(entry, names_of)
    # the other strings a cart's own command interpreter can hand load() name no cart in any form pico-8 reads
    missing = tuple(Missing(name, Reason.NOT_ON_BBS if BbsName.parse(name) else Reason.NOT_BBS_ID)
                    for name in sorted(reached.unfound) if looks_like_cart_name(name))
    return Fetched(tuple(saved), missing, reached.untold)


def entry_p8(cart: Path, convert: Convert) -> Path:
    """The entry as a .p8, which games.py reads; a .p8.png is converted next to it."""
    if not cart.name.endswith(".p8.png"):
        return cart
    p8 = cart.with_name(cart.name.removesuffix(".png"))
    text = convert(cart.read_bytes())
    if p8.exists() and p8.read_text(encoding="utf-8") != text:
        raise FetchError(f"{p8} exists and is not {cart}; pass it instead, or remove it")
    p8.write_text(text, encoding="utf-8")
    return p8


def http_get(url: str) -> bytes | None:
    request = urllib.request.Request(url, headers={"User-Agent": "picopico-fetch-game"})
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            return response.read()
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return None
        raise FetchError(f"{url}: HTTP {error.code} {error.reason}") from error
    except (urllib.error.URLError, TimeoutError) as error:
        raise FetchError(f"{url}: {error}") from error


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("cart", type=Path, help="the game's entry, a .p8 or .p8.png")
    args = p.parse_args()
    # needs PIL, which only this script's own run has
    from PIL import Image
    from p8png_to_p8 import to_p8
    from compile_native_carts import Compiler
    from lbw.evaluate import evaluator_cache
    from lbw.kindchecks import KindChecks

    def convert(png: bytes) -> str:
        return to_p8(Image.open(io.BytesIO(png)))

    # as a build compiles them, so it finds the compiles in the cache
    compiler = Compiler(evaluator_cache(), KindChecks.TRUSTED)

    @functools.cache
    def names_of(cart: Path) -> Loads:
        names = compiler.compile(cart).cart_names
        return Loads(names.names, names.unknown)

    try:
        entry = entry_p8(args.cart, convert)
        listed = fetch_listing(entry, http_get)
        parts = fetch_game(entry, http_get, convert, names_of)
    except FetchError as error:
        sys.exit(f"fetch_game.py: {error}")
    fetched = Fetched(listed.saved + parts.saved, listed.missing + parts.missing, parts.untold)
    for path in fetched.saved:
        print(f"fetched {path}")
    for missing in fetched.missing:
        print(f"fetch_game.py: {missing.name.decode('latin-1')!r} {missing.reason.value}", file=sys.stderr)
    for cart in fetched.untold:
        print(f"fetch_game.py: {cart}'s load() or reload() can be given names the compiler can't tell, whose carts "
              "aren't fetched", file=sys.stderr)
    if fetched.missing:
        sys.exit(1)


if __name__ == "__main__":
    main()
