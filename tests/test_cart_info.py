"""scripts/compile_native_carts.py: what the console lists a game by, from what the BBS lists it by or else from the
two lines pico-8 0.2.7 draws on the cart's label when it saves a .p8.png."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from bbs_listing import BbsListing, Lid, listing_path, read_listing  # noqa: E402
from compile_native_carts import (Bbs, CodeComment, Labelled, Revision, Shown, Untitled,  # noqa: E402
                                  bbs_info, c_string, code_comment, shown)


class LabelLines(unittest.TestCase):
    def test_the_first_line_is_the_title_and_the_second_the_author(self):
        self.assertEqual(code_comment("-- baba is you demake\n-- by ooooggll\n"),
                         CodeComment(b"baba is you demake", b"by ooooggll"))
        self.assertEqual(code_comment("--crimson night\n--By Fictionity / v.1.5"),
                         CodeComment(b"crimson night", b"By Fictionity / v.1.5"))
        self.assertEqual(code_comment("-- title one\nx=1\n-- later"), CodeComment(b"title one", b""))

    def test_each_line_on_its_own_with_no_blank_lines_skipped(self):
        # slimeclimb's shape: pico-8 draws "Slimeclimb" where the author goes, and no title
        self.assertEqual(code_comment("\n-- Slimeclimb\n-- Version 1.2"), CodeComment(b"", b"Slimeclimb"))
        self.assertEqual(code_comment("   \n-- title one\n-- author one"), CodeComment(b"", b"title one"))
        self.assertEqual(code_comment("-- title one\n\n-- author one"), CodeComment(b"title one", b""))
        self.assertEqual(code_comment("--\n-- title one\n-- author one"), CodeComment(b"", b"title one"))
        # an indented comment draws nothing, as nano_villager's first line doesn't
        self.assertEqual(code_comment(" -- title one\n-- author one"), CodeComment(b"", b"author one"))
        # mot_taxi's shape
        self.assertEqual(code_comment("\n\nsdist=120\n"), Untitled())
        self.assertEqual(code_comment("\n\n\n-- title one\n-- author one"), Untitled())
        self.assertEqual(code_comment("x=1\n y=2"), Untitled())
        self.assertEqual(code_comment(""), Untitled())

    def test_without_the_dashes_and_one_space(self):
        # pico-8 drops one space; the rest indent the title, and the dashes past the first two are its own
        self.assertEqual(code_comment("--    four spaces"), CodeComment(b"   four spaces", b""))
        self.assertEqual(code_comment("---triple"), CodeComment(b"-triple", b""))
        self.assertEqual(code_comment("--[[ block ]]\nx=1"), CodeComment(b"[[ block ]]", b""))
        self.assertEqual(code_comment("--   \n-- author"), CodeComment(b"", b"author"))

    def test_p8scii_as_pico_8_prints_it(self):
        # uppercase is pico-8's small capitals, and its glyphs are one character each
        self.assertEqual(code_comment("-- pICO pLANES"), CodeComment(b"pICO pLANES", b""))
        self.assertEqual(code_comment("-- ♥ love ★\n-- ⬅️ go"), CodeComment(b"\x87 love \x92", b"\x8b go"))

    def test_cut_where_the_label_s_line_ends(self):
        self.assertEqual(code_comment("-- abcdefghijklmnopqrstuvwxyz0123456789abcdefghij"),
                         CodeComment(b"abcdefghijklmnopqrstuvwxyz01234", b""))

    def test_a_character_pico_8_has_no_code_for_is_an_error(self):
        with self.assertRaises(ValueError):
            code_comment("-- em—dash")


def listing(lid: str, thread: str, title: str, author: str) -> BbsListing:
    return BbsListing(Lid.parse(lid), thread, title, author)


class BbsInfo(unittest.TestCase):
    def test_the_post_s_title_and_the_version_the_cart_s_title_adds(self):
        slimeclimb = listing("uppercasserole_slimeclimb-2", "Slimeclimb", "Slimeclimb 1.2", "uppercasserole")
        self.assertEqual(bbs_info(slimeclimb), Bbs("Slimeclimb", "uppercasserole", Labelled("1.2")))
        baba = listing("baba_demake-9", "Baba Is You Demake", "Baba Is You Demake (v1.4.3)", "ooooggll")
        self.assertEqual(bbs_info(baba), Bbs("Baba Is You Demake", "ooooggll", Labelled("v1.4.3")))

    def test_the_revision_for_a_cart_titled_without_a_version(self):
        self.assertEqual(bbs_info(listing("mot_taxi-7", "Whiplash Taxi Co", "Whiplash Taxi Co", "Mot")),
                         Bbs("Whiplash Taxi Co", "Mot", Revision(7)))
        # a title other than the post's, or adding what's no version, adds none
        self.assertEqual(bbs_info(listing("mot_pool-23", "Mot's 8-Ball Pool", "Pool", "Mot")).version, Revision(23))
        self.assertEqual(bbs_info(listing("ghostwave-0", "Ghost Wave", "ghostwave", "Conor")).version, Revision(0))
        self.assertEqual(bbs_info(listing("celeste-1", "Celeste", "Celeste Classic", "noel")).version, Revision(1))

    def test_the_cart_s_own_title_for_a_post_titled_in_what_pico_8_can_t_draw(self):
        unh = listing("unh-3", "東方運命の星 (Touhou Unmei no Hoshi)", "Touhou ~ Unmei no Hoshi ~ 1.3", "Chronocide")
        self.assertEqual(bbs_info(unh), Bbs("Touhou ~ Unmei no Hoshi ~ 1.3", "Chronocide", Revision(3)))
        # kana pico-8 has
        self.assertEqual(bbs_info(listing("kana-1", "ねこ", "neko", "a")).name, "ねこ")


class Shows(unittest.TestCase):
    def test_bbs_text_reads_as_on_the_bbs(self):
        info = Bbs("Slimeclimb", "uppercasserole", Labelled("v1.2"))
        self.assertEqual(shown(info, "uppercasserole_slimeclimb"), Shown(b"sLIMECLIMB", b"UPPERCASSEROLE", b"V1.2"))
        self.assertEqual(shown(Bbs("Whiplash Taxi Co", "Mot", Revision(7)), "mot_taxi"),
                         Shown(b"wHIPLASH tAXI cO", b"mOT", b"#7"))

    def test_the_label_s_title_or_else_the_id(self):
        self.assertEqual(shown(CodeComment(b"~celeste~", b"matt"), "celeste"), Shown(b"~celeste~", b"matt", b""))
        self.assertEqual(shown(CodeComment(b"", b"Slimeclimb"), "slime"), Shown(b"slime", b"Slimeclimb", b""))
        self.assertEqual(shown(Untitled(), "mot_taxi"), Shown(b"mot_taxi", b"", b""))

    def test_cut_to_the_console_s_fields(self):
        info = Bbs("a" * 40, "b" * 40, Labelled("1" + ".2" * 20))
        cut = shown(info, "x")
        self.assertEqual((len(cut.name), len(cut.author), len(cut.version)), (31, 31, 15))


class Listings(unittest.TestCase):
    def test_kept_next_to_the_cart_and_read_back(self):
        with tempfile.TemporaryDirectory() as directory:
            cart = Path(directory) / "mot_taxi-7.p8"
            kept = listing("mot_taxi-7", "Whiplash Taxi Co", "Whiplash Taxi Co", "Mot")
            self.assertIsNone(read_listing(cart))
            listing_path(cart).write_text(kept.to_json())
            self.assertEqual(listing_path(cart).name, "mot_taxi-7.bbs.json")
            self.assertEqual(read_listing(cart), kept)

    def test_a_listing_that_doesn_t_read_as_one_is_an_error(self):
        with tempfile.TemporaryDirectory() as directory:
            cart = Path(directory) / "mot_taxi-7.p8"
            for text in ('{"lid": "mot_taxi-7", "thread": "t", "title": "t"}',
                         '{"lid": "mot_taxi", "thread": "t", "title": "t", "author": "a"}',
                         '{"lid": "mot_taxi-7", "thread": "t", "title": "t", "author": 3}',
                         '{"lid": "mot_taxi-7", "thread": "", "title": "t", "author": "a"}',
                         # another cart's
                         '{"lid": "mot_taxi-6", "thread": "t", "title": "t", "author": "a"}',
                         "not json"):
                listing_path(cart).write_text(text)
                with self.assertRaises(ValueError, msg=text):
                    read_listing(cart)


class CStrings(unittest.TestCase):
    def test_bytes_past_ascii_and_what_c_reads_specially_are_escaped(self):
        self.assertEqual(c_string(b"mot's 8-ball pool"), '"mot\'s 8-ball pool"')
        self.assertEqual(c_string(b'a"b\\c?\x87\t1'), '"a\\042b\\134c\\077\\207\\0111"')


if __name__ == "__main__":
    unittest.main()
