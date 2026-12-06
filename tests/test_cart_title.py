"""scripts/compile_native_carts.py: the title a cart's label has, as pico-8 0.2.7 draws it when it saves a .p8.png,
and the name the console lists a game by."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from compile_native_carts import Named, Untitled, c_string, cart_title, shown_name  # noqa: E402


class Titles(unittest.TestCase):
    def test_the_first_line_s_comment_without_its_dashes_and_one_space(self):
        self.assertEqual(cart_title("-- baba is you demake\n-- by ooooggll\n"), Named(b"baba is you demake"))
        self.assertEqual(cart_title("--crimson night\n--By Fictionity / v.1.5"), Named(b"crimson night"))
        # pico-8 drops one space; the rest indent the title, and the dashes past the first two are its own
        self.assertEqual(cart_title("--    four spaces"), Named(b"   four spaces"))
        self.assertEqual(cart_title("---triple"), Named(b"-triple"))
        self.assertEqual(cart_title("--[[ block ]]\nx=1"), Named(b"[[ block ]]"))

    def test_only_the_first_line_counts(self):
        # mot_taxi's and slimeclimb's shapes: pico-8 draws no title for either
        self.assertEqual(cart_title("\n\nsdist=120\n"), Untitled())
        self.assertEqual(cart_title("\n-- Slimeclimb\n-- Version 1.2"), Untitled())
        self.assertEqual(cart_title("x=1\n-- tee\n-- ay"), Untitled())
        # nor for an indented comment, as nano_villager's is
        self.assertEqual(cart_title(" -- villager\n -- by partnano"), Untitled())
        self.assertEqual(cart_title(""), Untitled())

    def test_a_comment_that_draws_nothing_is_no_title(self):
        self.assertEqual(cart_title("--\n-- empty first"), Untitled())
        self.assertEqual(cart_title("--   \nx=1"), Untitled())

    def test_p8scii_as_pico_8_prints_it(self):
        # uppercase is pico-8's small capitals, and its glyphs are one character each
        self.assertEqual(cart_title("-- pICO pLANES"), Named(b"pICO pLANES"))
        self.assertEqual(cart_title("-- ♥ love ★"), Named(b"\x87 love \x92"))
        self.assertEqual(cart_title("-- ⬅️ go"), Named(b"\x8b go"))

    def test_cut_where_the_label_s_line_ends(self):
        self.assertEqual(cart_title("-- abcdefghijklmnopqrstuvwxyz0123456789abcdefghij"),
                         Named(b"abcdefghijklmnopqrstuvwxyz01234"))

    def test_a_character_pico_8_has_no_code_for_is_an_error(self):
        with self.assertRaises(ValueError):
            cart_title("-- em—dash")


class ShownNames(unittest.TestCase):
    def test_the_title_or_else_the_id(self):
        self.assertEqual(shown_name(Named(b"~celeste~"), "celeste"), b"~celeste~")
        self.assertEqual(shown_name(Untitled(), "mot_taxi"), b"mot_taxi")


class CStrings(unittest.TestCase):
    def test_bytes_past_ascii_and_what_c_reads_specially_are_escaped(self):
        self.assertEqual(c_string(b"mot's 8-ball pool"), '"mot\'s 8-ball pool"')
        self.assertEqual(c_string(b'a"b\\c?\x87\t1'), '"a\\042b\\134c\\077\\207\\0111"')


if __name__ == "__main__":
    unittest.main()
