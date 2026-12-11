"""scripts/p8png_to_p8.py: the code of a cart image's memory, as PICO-8 loads it."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from p8png_to_p8 import code_text  # noqa: E402

FOOTER = b"if(_update60)_update=function()_update60()_update_buttons()_update60()end"
OLD_FOOTER = b"if(_update60)_update=function()_update60()_update60()end"


def old_format(code: bytes) -> bytes:
    """The old ":c:" format with every byte written as an escaped literal, its length counting all of them."""
    stream = b"".join(b"\0" + bytes([b]) for b in code)
    return b":c:\0" + len(code).to_bytes(2, "big") + b"\0\0" + stream


class CodeText(unittest.TestCase):
    def test_a_nul_inside_the_old_format_s_length_ends_the_code(self):
        self.assertEqual(code_text(old_format(b"x=1\n\0")), "x=1\n")
        self.assertEqual(code_text(old_format(b"x=1\0y=2")), "x=1")

    def test_old_format_is_read_to_its_length(self):
        self.assertEqual(code_text(old_format(b"x=1") + b"\x01\x01"), "x=1")

    def test_the_60fps_footer_pico_8_0_1_saved_is_dropped(self):
        for footer in (FOOTER, OLD_FOOTER):
            self.assertEqual(code_text(old_format(b"x=1\n" + footer + b"\0")), "x=1\n")
            self.assertEqual(code_text(old_format(b"x=1\n" + footer)), "x=1\n")
            self.assertEqual(code_text(b"x=1\n" + footer + b"\0\0\0"), "x=1\n")

    def test_a_footer_not_at_the_end_is_code(self):
        code = b"x=1\n" + FOOTER + b"\ny=2"
        self.assertEqual(code_text(old_format(code)), code.decode())

    def test_uncompressed_code_ends_at_a_nul(self):
        self.assertEqual(code_text(b"x=1\0\0garbage"), "x=1")


if __name__ == "__main__":
    unittest.main()
