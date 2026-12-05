"""scripts/profile_stacks.py: reading the profiler's dump and folding its call stacks."""
import sys
import unittest
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from profile_stacks import (  # noqa: E402
    CartPlacement,
    SampledStack,
    StackEnd,
    call_tree,
    inclusive_time,
    name_stacks,
    parse_dump,
    self_time,
    tree_lines,
)
from profile_symbols import MappedCart, Symbols  # noqa: E402

FIRMWARE = Symbols("""\
40080000 T main
40080100 T draw
40080200 T tline
40080300 T memset
""")
CART = MappedCart(Symbols("""\
00000000 T update
00000040 T recurse
"""), 0x40390000)


class ParseDump(unittest.TestCase):
    def test_each_stack_line_keeps_the_previous_lines_root_side_frames(self):
        dump = parse_dump([
            "prof samples 100 lost 0",
            "prof cart terranova 1000",
            "prof 40080104 7",
            "prof stacks 6 lost 2",
            "prof stack 3 c 0 40080010 40080110 40080204",
            "prof stack 2 c 2 40080300",
            "prof stack 1 t 1 40080120",
        ])
        self.assertEqual(dump.pcs, {0x40080104: 7})
        self.assertEqual(dump.cart, CartPlacement("terranova", 0x1000))
        self.assertEqual((dump.samples, dump.lost, dump.stack_samples, dump.stack_lost), (100, 0, 6, 2))
        self.assertEqual(dump.stacks, [
            SampledStack(3, StackEnd.COMPLETE, (0x40080010, 0x40080110, 0x40080204)),
            SampledStack(2, StackEnd.COMPLETE, (0x40080010, 0x40080110, 0x40080300)),
            SampledStack(1, StackEnd.TRUNCATED, (0x40080010, 0x40080120)),
        ])

    def test_stacks_differing_only_in_how_they_end_share_every_frame(self):
        dump = parse_dump(["prof samples 0 lost 0", "prof stacks 2 lost 0", "prof stack 1 c 0 40080010",
                           "prof stack 1 b 1"])
        self.assertEqual(dump.stacks[1], SampledStack(1, StackEnd.BROKEN, (0x40080010,)))

    def test_a_dump_that_doesnt_add_up_is_refused(self):
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0", "prof stacks 5 lost 0", "prof stack 1 c 0 40080010"])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0", "prof stacks 1 lost 0", "prof stack 1 c 2 40080010"])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0", "prof stacks 0 lost 0", "prof garbled"])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0"])


class Folding(unittest.TestCase):
    def setUp(self):
        stacks = [
            # main > cart update > draw > tline, the cart's frames named from where it's mapped
            SampledStack(5, StackEnd.COMPLETE, (0x40080010, 0x40390010, 0x40080110, 0x40080210)),
            SampledStack(3, StackEnd.COMPLETE, (0x40080010, 0x40390010, 0x40080110)),
            # recursion counts once towards inclusive time
            SampledStack(2, StackEnd.COMPLETE, (0x40080010, 0x40390044, 0x40390048, 0x40080300)),
            SampledStack(1, StackEnd.TRUNCATED, (0x40080110, 0x40080210)),
        ]
        self.chains = name_stacks(stacks, FIRMWARE, CART)

    def test_chains_are_named_root_first_and_a_cut_stack_doesnt_pass_for_a_root(self):
        self.assertEqual(self.chains, Counter({
            ("main", "cart:update", "draw", "tline"): 5,
            ("main", "cart:update", "draw"): 3,
            ("main", "cart:recurse", "cart:recurse", "memset"): 2,
            ("[deeper]", "draw", "tline"): 1,
        }))

    def test_self_time_is_the_running_function(self):
        self.assertEqual(self_time(self.chains), Counter({"tline": 6, "draw": 3, "memset": 2}))

    def test_inclusive_time_counts_every_function_on_the_stack_once(self):
        self.assertEqual(inclusive_time(self.chains), Counter({
            "main": 10, "cart:update": 8, "draw": 9, "tline": 6, "cart:recurse": 2, "memset": 2}))

    def test_the_tree_merges_chains_from_their_roots(self):
        tree = call_tree(self.chains)
        self.assertEqual(tree.count, 11)
        main = tree.children["main"]
        self.assertEqual(main.count, 10)
        self.assertEqual(main.children["cart:update"].children["draw"].count, 8)
        self.assertEqual(main.children["cart:update"].children["draw"].children["tline"].count, 5)

    def test_tree_lines_join_unbranching_paths_and_drop_small_nodes(self):
        self.assertEqual(tree_lines(call_tree(self.chains), 11, 0.15), [
            " 90.91%  main",
            " 72.73%    cart:update > draw",
            " 45.45%      tline",
            " 18.18%    cart:recurse > cart:recurse > memset",
        ])


if __name__ == "__main__":
    unittest.main()
