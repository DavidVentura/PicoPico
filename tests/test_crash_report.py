"""scripts/crash_report.py: reading the console's crash record and placing its backtrace's addresses."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from crash_report import (  # noqa: E402
    BacktraceEnd, CrashCart, CrashFrame, CrashParseError, Lookup, lookup, parse_crash)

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
        self.assertEqual(lookup(0x400d7ef8, firmware, record.cart, build), Lookup(firmware, 0x400d7ef8))
        self.assertEqual(lookup(0x4039bbc9, firmware, record.cart, build),
                         Lookup(build / "esp-idf" / "esp" / "ghostwave.elf", 0x40390bc9))
        self.assertIsNone(lookup(0x40380010, firmware, record.cart, build))
        self.assertIsNone(lookup(0x4039bbc9, firmware, None, build))
