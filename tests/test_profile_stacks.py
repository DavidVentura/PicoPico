"""scripts/profile_stacks.py: reading the profiler's dump and folding its call stacks."""
import sys
import unittest
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from profile_stacks import (  # noqa: E402
    CartPlacement,
    PcSamples,
    SampledStack,
    StackEnd,
    call_tree,
    dump_seconds_left,
    inclusive_time,
    name_stacks,
    parse_dump,
    self_time,
    tree_lines,
)
from profile_symbols import AddressMap, MappedCart, Symbols  # noqa: E402

ESP32 = AddressMap.of_target("esp32")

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
            "prof cart 1 terranova 1000",
            "prof 40080104 7 1",
            "prof stacks 6 lost 2",
            "prof stack 3 c 0 1 40080010 40080110 40080204",
            "prof stack 2 c 2 1 40080300",
            "prof stack 1 t 1 1 40080120",
        ])
        self.assertEqual(dump.pc_samples, PcSamples({(0x40080104, 1): 7}, 100, 0))
        self.assertEqual(dump.carts, {1: CartPlacement("terranova", 0x1000)})
        self.assertEqual((dump.stack_samples, dump.stack_lost), (6, 2))
        self.assertEqual(dump.stacks, [
            SampledStack(3, StackEnd.COMPLETE, (0x40080010, 0x40080110, 0x40080204), 1),
            SampledStack(2, StackEnd.COMPLETE, (0x40080010, 0x40080110, 0x40080300), 1),
            SampledStack(1, StackEnd.TRUNCATED, (0x40080010, 0x40080120), 1),
        ])

    def test_a_profile_across_a_load_lists_each_cart_by_its_generation(self):
        dump = parse_dump(["prof samples 2 lost 0", "prof cart 4 title 10", "prof cart 5 game 2a0",
                           "prof 40390044 1 4", "prof 40390044 1 5", "prof stacks 2 lost 0",
                           "prof stack 1 c 0 4 40390044", "prof stack 1 c 0 5 40390044"])
        self.assertEqual(dump.carts, {4: CartPlacement("title", 0x10), 5: CartPlacement("game", 0x2a0)})
        self.assertEqual(dump.pc_samples.pcs, {(0x40390044, 4): 1, (0x40390044, 5): 1})
        self.assertEqual([s.cart for s in dump.stacks], [4, 5])

    def test_stacks_differing_only_in_how_they_end_share_every_frame(self):
        dump = parse_dump(["prof samples 0 lost 0", "prof stacks 2 lost 0", "prof stack 1 c 0 1 40080010",
                           "prof stack 1 b 1 1"])
        self.assertEqual(dump.stacks[1], SampledStack(1, StackEnd.BROKEN, (0x40080010,), 1))

    def test_a_chip_without_trace_registers_samples_only_the_stacks(self):
        dump = parse_dump(["prof samples none", "prof cart 1 terranova 1000", "prof stacks 1 lost 0",
                           "prof stack 1 c 0 1 43f90044"])
        self.assertIsNone(dump.pc_samples)
        self.assertEqual(dump.stacks, [SampledStack(1, StackEnd.COMPLETE, (0x43f90044,), 1)])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples none", "prof 43f90044 1 1", "prof stacks 0 lost 0"])

    def test_a_dump_that_doesnt_add_up_is_refused(self):
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0", "prof stacks 5 lost 0", "prof stack 1 c 0 1 40080010"])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0", "prof stacks 1 lost 0", "prof stack 1 c 2 1 40080010"])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0", "prof stacks 0 lost 0", "prof garbled"])
        with self.assertRaises(ValueError):
            parse_dump(["prof samples 0 lost 0"])


class DumpTime(unittest.TestCase):
    def test_only_the_count_lines_bound_the_rest_of_the_dump(self):
        self.assertIsNone(dump_seconds_left("prof 400d0010 7 0", 115200))
        self.assertIsNone(dump_seconds_left("prof stack 1 c 0 0 40080000", 115200))

    def test_the_bound_grows_with_the_count_and_shrinks_with_the_baud_rate(self):
        few = dump_seconds_left("prof samples 100 lost 0", 115200)
        many = dump_seconds_left("prof samples 100000 lost 0", 115200)
        self.assertLess(few, many)
        self.assertGreater(many, 100000 * len("prof 400d0010 7 0\n") / 11520)
        self.assertLess(dump_seconds_left("prof stacks 8000 lost 0", 921600),
                        dump_seconds_left("prof stacks 8000 lost 0", 115200))

    def test_a_deep_stack_line_arrives_within_the_bound(self):
        deepest = "prof stack 4294967295 t 0 255" + " 400d0000" * 32 + "\n"
        self.assertGreaterEqual(dump_seconds_left("prof stacks 1 lost 0", 115200) - 5, len(deepest) / 11520)


class Folding(unittest.TestCase):
    def setUp(self):
        stacks = [
            # main > cart update > draw > tline, the cart's frames named from where it's mapped
            SampledStack(5, StackEnd.COMPLETE, (0x40080010, 0x40390010, 0x40080110, 0x40080210), 1),
            SampledStack(3, StackEnd.COMPLETE, (0x40080010, 0x40390010, 0x40080110), 1),
            # recursion counts once towards inclusive time
            SampledStack(2, StackEnd.COMPLETE, (0x40080010, 0x40390044, 0x40390048, 0x40080300), 1),
            SampledStack(1, StackEnd.TRUNCATED, (0x40080110, 0x40080210), 1),
        ]
        self.chains = name_stacks(stacks, ESP32, FIRMWARE, {1: CART})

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
