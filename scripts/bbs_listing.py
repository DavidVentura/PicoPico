"""What the PICO-8 BBS lists a cart by, kept next to the cart as <stem>.bbs.json: scripts/fetch_game.py writes it
when it fetches the cart's listing, and scripts/compile_native_carts.py names the cart's game by it. Builds never
fetch, so a cart without one is named by its own code.

    {"lid": "mot_taxi-7", "thread": "Whiplash Taxi Co", "title": "Whiplash Taxi Co", "author": "Mot"}

lid is the cart's BBS id with the revision the BBS numbers each upload of it by, thread the title of the post the
cart is in (what the BBS heads the cart's page with), title the cart's own title (what splore lists it by, which
often adds a version to the post's) and author the poster's name.
"""
import json
import re
from dataclasses import dataclass
from pathlib import Path

LISTING_SUFFIX = ".bbs.json"


@dataclass(frozen=True)
class Lid:
    cart_id: str
    revision: int

    def __post_init__(self):
        if re.fullmatch(r"[a-z0-9_]+", self.cart_id) is None:
            raise ValueError(f"not a BBS cart id: {self.cart_id!r}")
        if self.revision < 0:
            raise ValueError(f"not a BBS cart revision: {self.revision}")

    @staticmethod
    def parse(text: str) -> "Lid | None":
        """The lid "id-3" names; None for text that isn't one, such as an id without its revision."""
        found = re.fullmatch(r"([a-z0-9_]+)-([0-9]+)", text)
        if found is None:
            return None
        return Lid(found.group(1), int(found.group(2)))

    def __str__(self) -> str:
        return f"{self.cart_id}-{self.revision}"


@dataclass(frozen=True)
class BbsListing:
    lid: Lid
    thread: str
    title: str
    author: str

    def __post_init__(self):
        for field in ("thread", "title", "author"):
            if not getattr(self, field).strip():
                raise ValueError(f"{self.lid}: the BBS listing's {field} is empty")

    @staticmethod
    def from_json(text: str) -> "BbsListing":
        raw = json.loads(text)
        if not isinstance(raw, dict) or set(raw) != {"lid", "thread", "title", "author"}:
            raise ValueError(f"a BBS listing has exactly lid, thread, title and author: {raw!r}")
        if not all(isinstance(value, str) for value in raw.values()):
            raise ValueError(f"a BBS listing's fields are strings: {raw!r}")
        lid = Lid.parse(raw["lid"])
        if lid is None:
            raise ValueError(f"not a BBS lid with its revision: {raw['lid']!r}")
        return BbsListing(lid, raw["thread"], raw["title"], raw["author"])

    def to_json(self) -> str:
        fields = {"lid": str(self.lid), "thread": self.thread, "title": self.title, "author": self.author}
        return json.dumps(fields, ensure_ascii=False) + "\n"


def listing_path(cart: Path) -> Path:
    """Where a .p8's listing is kept."""
    if cart.suffix != ".p8":
        raise ValueError(f"{cart}: not a .p8")
    return cart.with_name(cart.stem + LISTING_SUFFIX)


def read_listing(cart: Path) -> BbsListing | None:
    """The cart's listing, if it was fetched; one that doesn't read as one is an error."""
    path = listing_path(cart)
    if not path.exists():
        return None
    try:
        listing = BbsListing.from_json(path.read_text(encoding="utf-8"))
    except ValueError as error:
        raise ValueError(f"{path}: {error}") from error
    if str(listing.lid) != cart.stem:
        raise ValueError(f"{path}: lists {listing.lid}, not {cart.stem}")
    return listing
