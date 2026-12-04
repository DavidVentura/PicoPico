# /// script
# dependencies = ["pillow"]
# ///
"""Fetches the parts of a game that its entry's directory lacks from the PICO-8 BBS, as .p8 files next to it.

  uv run scripts/fetch_game.py CART

CART is the game's entry, a .p8 or a .p8.png (made a .p8 next to it). Its parts are found as scripts/games.py
scan finds them; each "#id" or "#id-version" that finds no cart is downloaded and saved as id-version.p8, and the
carts it names are looked for in turn. A name of a file, such as "level.p8", can't be fetched and is reported, as
is an id the BBS doesn't have; either makes the exit status 1. Configure and build never fetch.

The BBS serves an id's latest version without saying which it is, so the version is the highest one
carts.lexaloffle.com has, if its image is the same as the one served; otherwise the cart is saved as id.p8.
"""
import argparse
import enum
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
from games import reach  # noqa: E402
from to_c import cart_name_stem  # noqa: E402

# an URL's body, or None if the server has nothing there (404)
Get = Callable[[str], bytes | None]
# a .p8.png's bytes to the .p8's text
Convert = Callable[[bytes], str]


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


def served_version(cart_id: str, latest: bytes, get: Get) -> int | None:
    """The version of the latest image, if carts.lexaloffle.com's highest version is that image."""
    highest: tuple[int, bytes] | None = None
    # versions count up from 0 or 1, one per edit of the BBS post
    for version in itertools.count():
        data = get(version_url(cart_id, version))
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
        url = version_url(name.cart_id, name.version)
        data = get(url)
        if data is None:
            return None
        validate_cart_png(url, data)
        return Download(f"{name.cart_id}-{name.version}", data)
    url = latest_url(name.cart_id)
    data = get(url)
    # get_cart.php answers an id it doesn't have with an empty page
    if not data:
        return None
    validate_cart_png(url, data)
    version = served_version(name.cart_id, data, get)
    return Download(name.cart_id if version is None else f"{name.cart_id}-{version}", data)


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


def fetch_game(entry: Path, get: Get, convert: Convert) -> Fetched:
    saved = []
    tried: set[bytes] = set()
    while True:
        # by stem, so "#lab_2" and "#lab_2-3" fetch one cart, as either name finds it
        names = [n for n in sorted(reach(entry).unfound) if BbsName.parse(n) and cart_name_stem(n) not in tried]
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
    missing = tuple(Missing(name, Reason.NOT_ON_BBS if BbsName.parse(name) else Reason.NOT_BBS_ID)
                    for name in sorted(reach(entry).unfound))
    return Fetched(tuple(saved), missing)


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

    def convert(png: bytes) -> str:
        return to_p8(Image.open(io.BytesIO(png)))

    try:
        fetched = fetch_game(entry_p8(args.cart, convert), http_get, convert)
    except FetchError as error:
        sys.exit(f"fetch_game.py: {error}")
    for path in fetched.saved:
        print(f"fetched {path}")
    for missing in fetched.missing:
        print(f"fetch_game.py: {missing.name.decode('latin-1')!r} {missing.reason.value}", file=sys.stderr)
    if fetched.missing:
        sys.exit(1)


if __name__ == "__main__":
    main()
