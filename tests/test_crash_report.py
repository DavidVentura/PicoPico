"""scripts/crash_report.py: reading the console's crash record and placing its backtrace's addresses."""
import dataclasses
import hashlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import crash_report  # noqa: E402
from cart_windows import cart_windows  # noqa: E402
from crash_report import (  # noqa: E402
    BacktraceEnd, CartElfMissing, CartSymbols, CrashCart, CrashFrame, CrashParseError, Lookup, addr2line_command, build_cart_elf,
    lookup, parse_crash, report_lines)

# the display's SPI interrupt on the game's core, interrupting a cart's table_new
RECORD = """\
crash boots-since 1
crash reason LoadProhibited
crash description Exception was unhandled.
crash task main core 1
crash elf 210364e7a992fd29
crash cart ghostwave b000 ticks 3540
crash regs pc 400d7efb ps 00060631 exccause 28 excvaddr 00000000 sar 0000000f lbeg 4000c2e0 lend 4000c2f6 lcount ffffffff
crash a 800f7328 3ffb4480 00000000 00000000 3ffb44b4 00000001 3ffcecf8 3ffceddc 3ffcecf8 00000000 00100401 3ffb44b4 00100400 3ffceea0 00000000 00060623
crash backtrace complete 400d7ef8:3ffb4480 400f7325:3ffb44b0 4008cae8:3ffd7e90 4039bbc9:3ffd7f40 40380010:3ffd7fa0""".splitlines()


class ParseCrash(unittest.TestCase):
    def test_a_record(self):
        record = parse_crash(RECORD)
        self.assertEqual(record.reason, "LoadProhibited")
        self.assertEqual(record.description, "Exception was unhandled.")
        self.assertEqual((record.task, record.core, record.boots_since), ("main", 1, 1))
        self.assertEqual(record.cart, CrashCart("ghostwave", 0xb000, 3540))
        self.assertEqual(record.regs["exccause"], 28)
        self.assertEqual(record.regs["pc"], 0x400d7efb)
        self.assertEqual(record.a[1], 0x3ffb4480)
        self.assertEqual(record.backtrace[0], CrashFrame(0x400d7ef8, 0x3ffb4480))
        self.assertEqual(len(record.backtrace), 5)
        self.assertEqual(record.end, BacktraceEnd.COMPLETE)

    def test_no_cart_loaded(self):
        record = parse_crash([l for l in RECORD if not l.startswith("crash cart ")])
        self.assertIsNone(record.cart)

    def test_none(self):
        self.assertIsNone(parse_crash(["crash none"]))

    def test_a_missing_line_fails_the_record(self):
        with self.assertRaises(CrashParseError):
            parse_crash([l for l in RECORD if not l.startswith("crash regs ")])

    def test_a_short_register_line_fails_the_record(self):
        with self.assertRaises(CrashParseError):
            parse_crash([l if not l.startswith("crash a ") else "crash a 00000000" for l in RECORD])


class Lookups(unittest.TestCase):
    def test_firmware_cart_and_vector_addresses(self):
        record = parse_crash(RECORD)
        build = Path("build")
        firmware = build / "my_project.elf"
        cart_elf = build_cart_elf(build, record.cart)
        self.assertEqual(cart_elf, build / "esp-idf" / "esp" / "ghostwave.elf")
        cart = CartSymbols(record.cart, cart_elf)
        windows = cart_windows("esp32")
        self.assertEqual(lookup(0x400d7ef8, windows, firmware, cart), Lookup(firmware, 0x400d7ef8))
        self.assertEqual(lookup(0x4039bbc9, windows, firmware, cart), Lookup(cart_elf, 0x40390bc9))
        self.assertIsNone(lookup(0x40380010, windows, firmware, cart))
        self.assertIsNone(lookup(0x4039bbc9, windows, firmware, None))

    def test_the_esp32s3_windows(self):
        record = parse_crash(RECORD)
        firmware = Path("build") / "my_project.elf"
        cart = CartSymbols(record.cart, Path("ghostwave.elf"))
        windows = cart_windows("esp32s3")
        self.assertEqual(lookup(0x43f9bbc9, windows, firmware, cart), Lookup(cart.elf, 0x43f90bc9))
        self.assertIsNone(lookup(0x43f80010, windows, firmware, cart))
        self.assertEqual(lookup(0x4039bbc9, windows, firmware, cart), Lookup(firmware, 0x4039bbc9))

    def test_a_cart_installed_from_another_build(self):
        with tempfile.TemporaryDirectory() as d:
            build = Path(d) / "build"
            (build / "config").mkdir(parents=True)
            (build / "config" / "sdkconfig.h").write_text('#define CONFIG_IDF_TARGET "esp32"\n')
            firmware = build / "my_project.elf"
            firmware.write_bytes(b"firmware")
            record = dataclasses.replace(parse_crash(RECORD), elf_sha=hashlib.sha256(b"firmware").hexdigest()[:16])
            # the firmware's build has no ELF for the cart, so it isn't looked up there
            with self.assertRaises(CartElfMissing):
                report_lines(record, build, None)
            elsewhere = Path(d) / "ghostwave.elf"
            elsewhere.write_bytes(b"cart")
            looked_up = []

            def answers(elf, addrs):
                looked_up.append(elf)
                return {a: f"f{a:x}" for a in addrs}
            with mock.patch.object(crash_report, "addr2line", answers):
                lines = report_lines(record, build, elsewhere)
            self.assertEqual(set(looked_up), {firmware, elsewhere})
            self.assertIn("  4039bbc9  cart:ghostwave f40390bc9", lines)


class Addr2line(unittest.TestCase):
    def test_the_xtensa_toolchain(self):
        elf = Path("/b/build/my_project.elf")
        with mock.patch("shutil.which", return_value="/opt/x/xtensa-esp32-elf-addr2line"):
            self.assertEqual(addr2line_command(elf, [0x400d7ef8]),
                             ["xtensa-esp32-elf-addr2line", "-e", str(elf), "-pfiC", "0x400d7ef8"])
        # without it installed, the one in the ESP-IDF image reads the ELF from a mount of its directory
        with mock.patch("shutil.which", return_value=None):
            command = addr2line_command(elf, [0x400d7ef8])
        self.assertEqual(command[:2], ["docker", "run"])
        self.assertIn("/b/build:/elf:ro", command)
        self.assertEqual(command[-5:], ["xtensa-esp32-elf-addr2line", "-e", "/elf/my_project.elf", "-pfiC", "0x400d7ef8"])
