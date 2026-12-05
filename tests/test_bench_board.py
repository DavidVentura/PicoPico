"""scripts/bench_board.py: reading the console's frame reports and start logs."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from bench_board import FrameReport, StartReport, frame_reports, spread, start_report  # noqa: E402

CONSOLE = [
    "Parsing cart libryinth-10",
    "Starting took 39ms: stopping the last cart 0, its data 8, code and top-level 19, _init 12",
    "frames: 60 in 1979 ms, 30.3 drawn per second, target 30, 0 over budget, 0 draws skipped",
    "cpu: update 406 us, draw 20917 us, flip 207 us; waiting: update 0 us, draw 6 us, flip 11336 us",
    "frame: work 12099 us, blocked on display 1 us, pacing sleep 3832 us, other waiting -27 us",
    "frames: 60 in 1941 ms, 17.5 drawn per second, target 30, 34 over budget, 26 draws skipped",
    "cpu: update 1734 us, draw 48943 us, flip 222 us; waiting: update 248 us, draw 443 us, flip 1269 us",
    "Parsing cart libryinth_3-2",
    "Starting took 859ms: stopping the last cart 53, its data 6, code and top-level 18, _init 782",
]


class Reading(unittest.TestCase):
    def test_each_frames_line_goes_with_the_cpu_line_after_it(self):
        self.assertEqual(frame_reports(CONSOLE), [FrameReport(30.3, 0, 406, 20917), FrameReport(17.5, 26, 1734, 48943)])

    def test_the_draw_time_is_the_cpus_not_the_waitings(self):
        self.assertEqual(frame_reports(CONSOLE[4:7])[0].draw_us, 48943)

    def test_a_start_is_the_one_logged_after_its_cart_was_parsed(self):
        self.assertEqual(start_report(CONSOLE, "libryinth_3-2"), StartReport(859, 53, 6, 18, 782))
        self.assertEqual(start_report(CONSOLE, "libryinth-10").init_ms, 12)

    def test_a_cart_that_never_started_is_an_error(self):
        with self.assertRaises(ValueError):
            start_report(CONSOLE, "terranova")

    def test_spread_is_median_and_range(self):
        s = spread([3.0, 1.0, 2.0, 10.0])
        self.assertEqual((s.median, s.low, s.high), (2.5, 1.0, 10.0))


if __name__ == "__main__":
    unittest.main()
