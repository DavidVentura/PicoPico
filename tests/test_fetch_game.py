"""scripts/fetch_game.py: fetching the parts a game's directory lacks from the BBS, against a BBS faked in memory."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import fetch_game  # noqa: E402
from fetch_game import BbsName, FetchError, Missing, Reason, latest_url, version_url  # noqa: E402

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


class FetchGame(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.dir = Path(self.temporary.name)

    def tearDown(self):
        self.temporary.cleanup()

    def fetch(self, entry: Path, bbs: FakeBbs) -> fetch_game.Fetched:
        return fetch_game.fetch_game(entry, bbs.get, fake_convert)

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

    def test_network_errors_stop_it(self):
        entry = write_cart(self.dir, "lab.p8", 'load("#lab_2")')

        def failing(url: str) -> bytes | None:
            raise FetchError(f"{url}: HTTP 503")

        with self.assertRaises(FetchError):
            fetch_game.fetch_game(entry, failing, fake_convert)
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


if __name__ == "__main__":
    unittest.main()
