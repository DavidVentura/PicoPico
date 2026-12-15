import unittest
from pathlib import Path

import pcbnew as pcb

from check_layout import analyze, pad_gaps, shortest_path


class CopperPaths(unittest.TestCase):
    def test_only_plated_crossings_connect_layers(self):
        self.assertEqual(shortest_path(bytes([1, 2, 1, 1, 2, 1]), 3, 0, {5}, 1600),
                         [0, 1, 4, 5])
        with self.assertRaises(ValueError):
            shortest_path(bytes([1] * 6), 3, 0, {5}, 1600)

    def test_no_row_wrap_or_corner_jump(self):
        for mask, start, end in [([0, 0, 1, 1, 0, 0], 2, 3), ([1, 0, 0, 0, 1, 0], 0, 4)]:
            with self.assertRaises(ValueError):
                shortest_path(bytes(mask * 2), 3, start, {end}, 1600)

    def test_nearest_reachable_ground_pad(self):
        self.assertEqual(shortest_path(bytes([1, 1, 0, 1] * 2), 4, 0, {1, 3}, 1600), [0, 1])

    def test_classic(self):
        board = pcb.LoadBoard(str(Path(__file__).with_name("classic.kicad_pcb")))
        gaps = pad_gaps(board, 3, {"U101", "J101"})
        self.assertTrue(gaps)
        self.assertTrue(all(0 <= entry[0] < 3 for entry in gaps.values()))
        board.BuildConnectivity()
        self.assertTrue(pcb.ZONE_FILLER(board).Fill(board.Zones()))
        rows = analyze(board, 20, {"C104", "C110"})
        self.assertEqual(rows["C104", False][0].target, "U101.42")
        self.assertEqual(rows["C110", False][0].target, "U101.43")
        self.assertEqual(len(rows), 4)
        self.assertTrue(all(length > 0 for _, length, _ in rows.values()))


if __name__ == "__main__":
    unittest.main()
