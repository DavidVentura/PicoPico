"""scripts/fetch_game.py: fetching the parts a game's directory lacks from the BBS, against a BBS faked in memory."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import fetch_game  # noqa: E402
import games  # noqa: E402
from to_c import LUA_HEADER, cart_sections  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "lua-but-worse"))
from lbw.lexer import Kind, tokenize  # noqa: E402
from bbs_listing import BbsListing, Lid, read_listing  # noqa: E402
from fetch_game import BbsName, FetchError, Missing, Reason, info_url, latest_url, thread_url, version_url  # noqa: E402

CART_TEXT = "pico-8 cartridge // http://www.pico-8.com\nversion 41\n__lua__\n{lua}\n"


def fake_png(lua: str) -> bytes:
    """A cart image as far as fetch_game.py checks one, carrying its Lua for fake_convert."""
    ihdr = struct.pack(">I4sII", 13, b"IHDR", 160, 205) + bytes(9)
    return b"\x89PNG\r\n\x1a\n" + ihdr + lua.encode()


def fake_convert(png: bytes) -> str:
    return CART_TEXT.format(lua=png[33:].decode())


def write_cart(directory: Path, name: str, lua: str) -> Path:
    path = directory / name
    path.write_text(CART_TEXT.format(lua=lua))
    return path


def constant_names(cart: Path) -> games.Loads:
    """The compiler's names as far as these carts need: every string constant."""
    lua = b"\n".join(cart_sections(cart.read_bytes())[LUA_HEADER]).decode("utf-8")
    return games.Loads(frozenset(token.value for token in tokenize(lua) if token.kind == Kind.STRING), False)


class FakeBbs:
    """Versions of carts as carts.lexaloffle.com has them, get_cart.php serving each one's last."""

    def __init__(self, carts: dict[str, dict[int, bytes]]):
        self.carts = carts
        self.requests: list[str] = []

    def get(self, url: str) -> bytes | None:
        self.requests.append(url)
        for cart_id, versions in self.carts.items():
            if url == latest_url(cart_id):
                return versions[max(versions)]
            for version, png in versions.items():
                if url == version_url(cart_id, version):
                    return png
        if url.startswith("https://www.lexaloffle.com/bbs/get_cart.php"):
            return b""
        return None


class Names(unittest.TestCase):
    def test_bbs_ids_with_and_without_a_version(self):
        self.assertEqual(BbsName.parse(b"#libryinth_2"), BbsName("libryinth_2", None))
        self.assertEqual(BbsName.parse(b"#libryinth_2-7"), BbsName("libryinth_2", 7))

    def test_other_names_are_no_bbs_ids(self):
        for name in (b"level.p8", b"#level.p8", b"#Caps", b"#", b"#a b"):
            self.assertIsNone(BbsName.parse(name))


class Download(unittest.TestCase):
    def test_version_is_the_highest_when_it_is_what_was_served(self):
        bbs = FakeBbs({"lab_2": {1: fake_png("a"), 2: fake_png("b"), 3: fake_png("c")}})
        got = fetch_game.download(BbsName("lab_2", None), bbs.get)
        self.assertEqual(got, fetch_game.Download("lab_2-3", fake_png("c")))

    def test_versions_may_start_at_zero(self):
        bbs = FakeBbs({"lab": {0: fake_png("a")}})
        self.assertEqual(fetch_game.download(BbsName("lab", None), bbs.get).file_stem, "lab-0")

    def test_unknown_version_saves_by_id(self):
        # a gap in the versions, so the highest found isn't the one served
        bbs = FakeBbs({"lab": {1: fake_png("a"), 3: fake_png("c")}})
        self.assertEqual(fetch_game.download(BbsName("lab", None), bbs.get).file_stem, "lab")
        # carts.lexaloffle.com not having the version served yet
        served = {latest_url("lab"): fake_png("new"), version_url("lab", 1): fake_png("old")}
        self.assertEqual(fetch_game.download(BbsName("lab", None), served.get).file_stem, "lab")

    def test_a_given_version(self):
        bbs = FakeBbs({"lab": {1: fake_png("a"), 2: fake_png("b")}})
        self.assertEqual(fetch_game.download(BbsName("lab", 1), bbs.get), fetch_game.Download("lab-1", fake_png("a")))
        self.assertEqual(bbs.requests, [version_url("lab", 1)])
        self.assertIsNone(fetch_game.download(BbsName("lab", 9), bbs.get))

    def test_not_on_the_bbs(self):
        self.assertIsNone(fetch_game.download(BbsName("nothing", None), FakeBbs({}).get))

    def test_invalid_responses(self):
        for body in (b"<html>busy</html>", b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII", 13, b"IHDR", 128, 128) + bytes(9)):
            with self.assertRaises(FetchError):
                fetch_game.download(BbsName("lab", None), lambda url, body=body: body)

    def test_a_version_answered_with_no_image_stops_it(self):
        # carts.lexaloffle.com answered "hi from /hi" with a 200 for a version, rather than a 404
        served = {latest_url("lab"): fake_png("a"), version_url("lab", 1): fake_png("a")}

        def get(url: str) -> bytes | None:
            return served.get(url, b"hi from /hi")
        with self.assertRaises(FetchError):
            fetch_game.download(BbsName("lab", None), get)
        with self.assertRaises(FetchError):
            fetch_game.download(BbsName("lab", 2), get)


class FetchGame(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.dir = Path(self.temporary.name)

    def tearDown(self):
        self.temporary.cleanup()

    def fetch(self, entry: Path, bbs: FakeBbs, names_of=constant_names) -> fetch_game.Fetched:
        return fetch_game.fetch_game(entry, bbs.get, fake_convert, names_of)

    def test_parts_fetched_transitively(self):
        # libryinth's shape: the entry loads two parts, each loads it back, and the third loads the second
        entry = write_cart(self.dir, "lab-10.p8", 'load("#lab_3")')
        bbs = FakeBbs({
            "lab_3": {1: fake_png('load("#lab") load("#lab_2")'), 2: fake_png('load("#lab_2") load("#lab")')},
            "lab_2": {1: fake_png(""), 2: fake_png('load("#lab")')},
        })
        fetched = self.fetch(entry, bbs)
        self.assertEqual(fetched, fetch_game.Fetched((self.dir / "lab_3-2.p8", self.dir / "lab_2-2.p8"), ()))
        self.assertEqual((self.dir / "lab_3-2.p8").read_text(), fake_convert(fake_png('load("#lab_2") load("#lab")')))
        # what's there is found, so nothing more is fetched
        again = FakeBbs({})
        self.assertEqual(self.fetch(entry, again), fetch_game.Fetched((), ()))
        self.assertEqual(again.requests, [])

    def test_parts_present_are_not_fetched(self):
        entry = write_cart(self.dir, "lab.p8", 'load("#lab_2") load("#lab_3")')
        write_cart(self.dir, "lab_2-1.p8", "")
        bbs = FakeBbs({"lab_3": {1: fake_png("")}})
        self.assertEqual(self.fetch(entry, bbs).saved, (self.dir / "lab_3-1.p8",))
        self.assertTrue(all("lab_2" not in url for url in bbs.requests))

    def test_one_cart_for_names_alike(self):
        entry = write_cart(self.dir, "lab.p8", 'load("#lab_2") load("#lab_2-1") x="lab_2.p8"')
        bbs = FakeBbs({"lab_2": {1: fake_png(""), 2: fake_png("")}})
        self.assertEqual(self.fetch(entry, bbs), fetch_game.Fetched((self.dir / "lab_2-2.p8",), ()))

    def test_missing_names(self):
        entry = write_cart(self.dir, "lab.p8", 'load("level.p8") load("#gone")')
        bbs = FakeBbs({"part": {1: fake_png('load("#gone") load("other.p8.png")')}})
        fetched = self.fetch(entry, bbs)
        self.assertEqual(fetched.saved, ())
        self.assertEqual(fetched.missing, (Missing(b"#gone", Reason.NOT_ON_BBS), Missing(b"level.p8", Reason.NOT_BBS_ID)))
        entry.write_text(CART_TEXT.format(lua='load("#part")'))
        fetched = self.fetch(entry, bbs)
        self.assertEqual(fetched.saved, (self.dir / "part-1.p8",))
        self.assertEqual(fetched.missing, (Missing(b"#gone", Reason.NOT_ON_BBS),
                                           Missing(b"other.p8.png", Reason.NOT_BBS_ID)))

    def test_names_put_together_at_run_time(self):
        # pico_backrooms' shape: load("#"..level) for each level its table names, which the compiler tells
        entry = write_cart(self.dir, "rooms.p8", 'levels={"pool"} load("#"..levels[1])')
        bbs = FakeBbs({"pool": {1: fake_png('load("#journal")')}, "journal": {1: fake_png("")}})

        def names_of(cart: Path) -> games.Loads:
            return games.Loads(frozenset({b"#pool"}), False) if cart == entry else constant_names(cart)

        fetched = self.fetch(entry, bbs, names_of)
        self.assertEqual(fetched, fetch_game.Fetched((self.dir / "pool-1.p8", self.dir / "journal-1.p8"), ()))

    def test_strings_naming_no_cart_in_any_form_aren_t_reported(self):
        # crowded_dungeon_crawler's shape: its command interpreter can hand reload any of its strings
        entry = write_cart(self.dir, "lab.p8", 'cmds="reload,f,|"')
        self.assertEqual(self.fetch(entry, FakeBbs({})), fetch_game.Fetched((), ()))

    def test_names_the_compiler_can_t_tell_are_reported(self):
        entry = write_cart(self.dir, "lab.p8", "")
        fetched = self.fetch(entry, FakeBbs({}), lambda cart: games.Loads(frozenset(), True))
        self.assertEqual(fetched, fetch_game.Fetched((), (), (entry,)))

    def test_network_errors_stop_it(self):
        entry = write_cart(self.dir, "lab.p8", 'load("#lab_2")')

        def failing(url: str) -> bytes | None:
            raise FetchError(f"{url}: HTTP 503")

        with self.assertRaises(FetchError):
            fetch_game.fetch_game(entry, failing, fake_convert, constant_names)
        self.assertEqual(list(self.dir.iterdir()), [entry])

    def test_png_entry_made_a_p8(self):
        png = self.dir / "lab-10.p8.png"
        png.write_bytes(fake_png('load("#lab_2")'))
        entry = fetch_game.entry_p8(png, fake_convert)
        self.assertEqual(entry, self.dir / "lab-10.p8")
        self.assertEqual(fetch_game.entry_p8(png, fake_convert), entry)
        entry.write_text("edited")
        with self.assertRaises(FetchError):
            fetch_game.entry_p8(png, fake_convert)


def info(lid: str, title: str, author: str) -> bytes:
    """The BBS's info on a cart, shaped as it answers."""
    fields = {"lid": lid, "mid": lid.rpartition("-")[0], "title": title, "author": author, "ts": "2026-11-23 14:04:47",
              "catsub": "1794"}
    return "".join(f"{key}:{value}\n" for key, value in fields.items()).encode()


# the BBS's info on a cart it doesn't have
NO_INFO = b"lid:\nmid:gone\ntitle:\nauthor:\nts:\ncatsub:0\n"


def thread(title: str, *players: str) -> bytes:
    """A post's page, as far as its title and the carts it plays."""
    divs = "".join(f'<div id="cart_player_{lid}" style="overflow:hidden;"></div>' for lid in players)
    return (f'<html><head><title>{title}</title><meta charset="utf-8"/>\n<meta property="og:title"\n'
            f'          content="{title}"/></head><body>{divs}</body></html>').encode()


class Listing(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.dir = Path(self.temporary.name)

    def tearDown(self):
        self.temporary.cleanup()

    def test_the_post_s_title_and_the_cart_s_info(self):
        lid = Lid("uppercasserole_slimeclimb", 2)
        bbs = {info_url(lid): info("uppercasserole_slimeclimb-2", "Slimeclimb 1.2", "uppercasserole"),
               thread_url(lid): thread("Slimeclimb", "uppercasserole_slimeclimb-2")}
        self.assertEqual(fetch_game.bbs_listing(lid, bbs.get),
                         BbsListing(lid, "Slimeclimb", "Slimeclimb 1.2", "uppercasserole"))

    def test_html_in_the_title_is_read_as_the_page_shows_it(self):
        lid = Lid("mot_pool", 23)
        bbs = {info_url(lid): info("mot_pool-23", "Pool", "Mot"),
               thread_url(lid): thread("Mot&#039;s 8-Ball Pool", "mot_pool-23")}
        self.assertEqual(fetch_game.bbs_listing(lid, bbs.get).thread, "Mot's 8-Ball Pool")

    def test_an_older_revision_is_in_the_post_of_the_latest(self):
        lid = Lid("mot_taxi", 5)
        bbs = {info_url(lid): info("mot_taxi-5", "Whiplash Taxi Co", "Mot"),
               thread_url(lid): thread("Whiplash Taxi Co", "mot_taxi-7")}
        self.assertEqual(fetch_game.bbs_listing(lid, bbs.get).lid, lid)

    def test_a_cart_the_bbs_doesn_t_have(self):
        lid = Lid("gone", 3)
        self.assertIsNone(fetch_game.bbs_listing(lid, {info_url(lid): NO_INFO}.get))

    def test_pages_that_aren_t_the_cart_s(self):
        lid = Lid("mot_airpicogame", 3)
        answer = info("mot_airpicogame-3", "mot_airpicogame", "Mot")
        # a cart in no post gets the front page, playing others
        for page in (thread("Lexaloffle BBS", "intoruins-7"), thread("Lexaloffle BBS")):
            with self.assertRaises(FetchError):
                fetch_game.bbs_listing(lid, {info_url(lid): answer, thread_url(lid): page}.get)
        # info on another revision than asked, or not shaped as info
        for body in (info("mot_airpicogame-4", "t", "a"), b"<html>busy</html>", b"lid:x-1\ntitle:t\n"):
            with self.assertRaises(FetchError):
                fetch_game.bbs_listing(lid, {info_url(lid): body}.get)

    def test_saved_next_to_an_entry_the_bbs_names_once(self):
        entry = write_cart(self.dir, "mot_taxi-7.p8", "")
        lid = Lid("mot_taxi", 7)
        pages = {info_url(lid): info("mot_taxi-7", "Whiplash Taxi Co", "Mot"),
                 thread_url(lid): thread("Whiplash Taxi Co", "mot_taxi-7")}
        fetched = fetch_game.fetch_listing(entry, pages.get)
        self.assertEqual(fetched, fetch_game.Fetched((self.dir / "mot_taxi-7.bbs.json",), ()))
        self.assertEqual(read_listing(entry), BbsListing(lid, "Whiplash Taxi Co", "Whiplash Taxi Co", "Mot"))
        # kept, so not fetched again
        asked = []
        self.assertEqual(fetch_game.fetch_listing(entry, lambda url: asked.append(url)), fetch_game.Fetched((), ()))
        self.assertEqual(asked, [])

    def test_entries_the_bbs_doesn_t_name_or_have(self):
        asked = []
        local = write_cart(self.dir, "celeste.p8", "")
        self.assertEqual(fetch_game.fetch_listing(local, lambda url: asked.append(url)), fetch_game.Fetched((), ()))
        self.assertEqual(asked, [])
        gone = write_cart(self.dir, "gone-3.p8", "")
        fetched = fetch_game.fetch_listing(gone, {info_url(Lid("gone", 3)): NO_INFO}.get)
        self.assertEqual(fetched, fetch_game.Fetched((), (Missing(b"#gone-3", Reason.NOT_ON_BBS),)))
        self.assertIsNone(read_listing(gone))


if __name__ == "__main__":
    unittest.main()
