"""scripts/cart_windows.py and the chip in scripts/cart_vector.py's ABI: where each ESP chip runs its carts. Also
what tells apart a RAM-loading console's carts by whether they were built for the sanitizers."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from cart_vector import CartChecks, abi_hash, flash_machine, loaded_symbols, symbols  # noqa: E402
from cart_windows import cart_windows  # noqa: E402

# both buses of the ESP32-S3 see its MMU's 32MB space at these bases
S3_IBUS, S3_DBUS, S3_SPACE = 0x42000000, 0x3C000000, 0x2000000


class Windows(unittest.TestCase):
    def test_the_esp32_keeps_its_windows(self):
        windows = cart_windows("esp32")
        self.assertEqual((windows.vector, windows.text, windows.rodata), (0x40380000, 0x40390000, 0x3F780000))

    def test_the_esp32s3_reads_a_carts_bytes_through_the_same_pages_it_runs(self):
        windows = cart_windows("esp32s3")
        self.assertEqual(windows.text - S3_IBUS, windows.rodata - S3_DBUS)
        self.assertEqual(windows.text + windows.image_max, S3_IBUS + S3_SPACE)
        self.assertEqual(windows.rodata_max, windows.image_max)

    def test_every_call_from_a_cart_reaches_the_vector(self):
        for target in ("esp32", "esp32s3"):
            windows = cart_windows(target)
            self.assertEqual(windows.text, windows.vector + windows.page)
            # a call8 reaches 512KB back
            self.assertLessEqual(windows.text + windows.image_max - windows.vector, 512 * 1024)


class Abi(unittest.TestCase):
    def test_a_cart_for_one_chip_is_refused_by_the_other(self):
        syms = symbols()
        self.assertEqual(abi_hash(syms, flash_machine("esp32")), abi_hash(syms, None))
        self.assertNotEqual(abi_hash(syms, flash_machine("esp32s3")), abi_hash(syms, flash_machine("esp32")))

    def test_a_sanitized_console_and_a_plain_one_refuse_each_others_carts(self):
        machine = "EM_X86_64"
        plain = loaded_symbols(machine, CartChecks.PLAIN)
        checked = loaded_symbols(machine, CartChecks.SANITIZED)
        self.assertEqual(checked[:len(plain)], plain)
        self.assertNotEqual(abi_hash(checked, machine), abi_hash(plain, machine))


if __name__ == "__main__":
    unittest.main()
