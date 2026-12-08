"""Reads what esp/debug_console.c's profiler prints on `prof off`, and folds its sampled call stacks into time per
function and per call chain."""
import re
from collections import Counter
from dataclasses import dataclass, field
from enum import Enum

from profile_symbols import AddressMap, MappedCart, SampledPc, Symbols, function_at


class StackEnd(Enum):
    COMPLETE = "c"
    TRUNCATED = "t"
    BROKEN = "b"


@dataclass(frozen=True)
class SampledStack:
    count: int
    end: StackEnd
    # root first; the last is the interrupted instruction, every other one a call instruction
    frames: tuple[int, ...]
    # the generation of the cart mapped when it was sampled, which names its cart addresses
    cart: int


@dataclass(frozen=True)
class CartPlacement:
    id: str
    page_offset: int


@dataclass(frozen=True)
class PcSamples:
    """The game core's program counters, which only the ESP32's trace registers let the console sample."""
    pcs: dict[SampledPc, int]
    samples: int
    lost: int


@dataclass(frozen=True)
class ProfileDump:
    # None on a chip that only samples the call stacks
    pc_samples: PcSamples | None
    # by generation, modulo 256 as the console counts them
    carts: dict[int, CartPlacement]
    stacks: list[SampledStack]
    stack_samples: int
    stack_lost: int


SAMPLES = re.compile(r"prof samples (\d+) lost (\d+)$")
NO_SAMPLES = "prof samples none"
CART = re.compile(r"prof cart (\d+) (\w+) ([0-9a-f]+)$")
PC = re.compile(r"prof ([0-9a-f]{8}) (\d+) (\d+)$")
STACKS = re.compile(r"prof stacks (\d+) lost (\d+)$")
STACK = re.compile(r"prof stack (\d+) ([ctb]) (\d+) (\d+)((?: [0-9a-f]{8})*)$")

# the longest line of each kind the console prints, from esp/debug_console.c's formats and limits: CART_ID_LEN,
# PROF_CARTS and PROF_STACK_DEPTH
_CART_LINE_BYTES = len("prof cart 255  ffffffff\n") + 32
_PC_LINE_BYTES = len("prof ffffffff 4294967295 255\n")
_STACK_LINE_BYTES = len("prof stack 4294967295 c 32 255\n") + 9 * 32
_CARTS = 16
# beyond sending its lines, what the console may spend between them: sorting the stacks before it prints them
_DUMP_WORK_SECONDS = 5


def dump_seconds_left(line: str, baud: int) -> float | None:
    """After one of the dump's count lines, the longest the rest of the dump can take to arrive at that baud rate:
    every sampled instruction, cart and stack it can still print at its longest line. None for any other line."""
    bytes_per_second = baud / 10
    if m := SAMPLES.match(line):
        # no more sampled instructions than samples, then the carts, and the stacks' count line
        rest = int(m.group(1)) * _PC_LINE_BYTES + _CARTS * _CART_LINE_BYTES + _STACK_LINE_BYTES
        return rest / bytes_per_second + _DUMP_WORK_SECONDS
    if line == NO_SAMPLES:
        return (_CARTS * _CART_LINE_BYTES + _STACK_LINE_BYTES) / bytes_per_second + _DUMP_WORK_SECONDS
    if m := STACKS.match(line):
        return int(m.group(1)) * _STACK_LINE_BYTES / bytes_per_second + _DUMP_WORK_SECONDS
    return None


def parse_dump(lines: list[str]) -> ProfileDump:
    """The dump's "prof ..." lines, up to but not including "prof end"."""
    pcs: dict[SampledPc, int] = {}
    samples = lost = stack_samples = stack_lost = None
    sampled_pcs: bool | None = None
    carts: dict[int, CartPlacement] = {}
    stacks: list[SampledStack] = []
    previous: tuple[int, ...] = ()
    for line in lines:
        if m := PC.match(line):
            pcs[(int(m.group(1), 16), int(m.group(3)))] = int(m.group(2))
        elif m := STACK.match(line):
            keep = int(m.group(3))
            if keep > len(previous):
                raise ValueError(f"'{line}' keeps more frames than the stack before it has")
            frames = previous[:keep] + tuple(int(a, 16) for a in m.group(5).split())
            if not frames:
                raise ValueError(f"'{line}' has no frames")
            stacks.append(SampledStack(int(m.group(1)), StackEnd(m.group(2)), frames, int(m.group(4))))
            previous = frames
        elif m := SAMPLES.match(line):
            samples, lost = int(m.group(1)), int(m.group(2))
            sampled_pcs = True
        elif line == NO_SAMPLES:
            sampled_pcs = False
        elif m := STACKS.match(line):
            stack_samples, stack_lost = int(m.group(1)), int(m.group(2))
        elif m := CART.match(line):
            carts[int(m.group(1))] = CartPlacement(m.group(2), int(m.group(3), 16))
        else:
            raise ValueError(f"not a profiler line: '{line}'")
    if sampled_pcs is None or stack_samples is None:
        raise ValueError("the dump lacks its sample counts")
    if not sampled_pcs and pcs:
        raise ValueError("the dump has sampled instructions though it says it sampled none")
    if sum(s.count for s in stacks) != stack_samples:
        raise ValueError(f"the stacks add up to {sum(s.count for s in stacks)} samples, not {stack_samples}")
    pc_samples = PcSamples(pcs, samples, lost) if sampled_pcs else None
    return ProfileDump(pc_samples, carts, stacks, stack_samples, stack_lost)


# stands in for the callers a stack doesn't reach, so that it doesn't pass for one that starts where it stops
END_MARKERS = {StackEnd.TRUNCATED: "[deeper]", StackEnd.BROKEN: "[unreadable frame]"}

Chain = tuple[str, ...]


def name_stacks(stacks: list[SampledStack], addresses: AddressMap, firmware: Symbols,
                carts: dict[int, MappedCart]) -> Counter[Chain]:
    """Samples per call chain of function names, root first."""
    chains: Counter[Chain] = Counter()
    for stack in stacks:
        names = tuple(function_at(pc, addresses, firmware, carts.get(stack.cart)) for pc in stack.frames)
        marker = END_MARKERS.get(stack.end)
        chains[(marker,) + names if marker else names] += stack.count
    return chains


def self_time(chains: Counter[Chain]) -> Counter[str]:
    """Samples per function that was running when sampled."""
    leaves: Counter[str] = Counter()
    for chain, count in chains.items():
        leaves[chain[-1]] += count
    return leaves


def inclusive_time(chains: Counter[Chain]) -> Counter[str]:
    """Samples with each function anywhere on the stack; a recursive function counts once per sample."""
    totals: Counter[str] = Counter()
    for chain, count in chains.items():
        for name in set(chain) - set(END_MARKERS.values()):
            totals[name] += count
    return totals


@dataclass
class CallTree:
    count: int = 0
    children: dict[str, "CallTree"] = field(default_factory=dict)


def call_tree(chains: Counter[Chain]) -> CallTree:
    """The chains merged from their roots: each node's count is the samples that passed through it."""
    root = CallTree()
    for chain, count in chains.items():
        root.count += count
        node = root
        for name in chain:
            node = node.children.setdefault(name, CallTree())
            node.count += count
    return root


def tree_lines(tree: CallTree, total: int, threshold: float) -> list[str]:
    """The tree's nodes holding at least threshold of all samples, indented under their callers. A chain of nodes
    that each have one such child stays on one line, so a deep but unbranching path doesn't run off the screen."""
    lines: list[str] = []

    def visit(name: str, node: CallTree, depth: int):
        path = [name]
        while True:
            kept = [(n, c) for n, c in node.children.items() if c.count >= threshold * total]
            if len(kept) != 1 or kept[0][1].count != node.count:
                break
            name, node = kept[0]
            path.append(name)
        lines.append(f"{100 * node.count / total:6.2f}%  {'  ' * depth}{' > '.join(path)}")
        for child_name, child in sorted(kept, key=lambda kv: -kv[1].count):
            visit(child_name, child, depth + 1)

    for name, node in sorted(tree.children.items(), key=lambda kv: -kv[1].count):
        if node.count >= threshold * total:
            visit(name, node, 0)
    return lines
