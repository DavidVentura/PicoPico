"""Names the functions that esp/debug_console.c's profiler sampled, from the firmware's and the cart's symbol tables."""
import bisect
import subprocess
from dataclasses import dataclass
from pathlib import Path

# the windows esp/cart_layout.h maps carts and the firmware's vector page into
CART_VECTOR = (0x40380000, 0x40390000)
CART_TEXT = (0x40390000, 0x40400000)
ROM_END = 0x40070000


class Symbols:
    """Function names by address, from an ELF's symbol table as `nm -n` lists it."""

    def __init__(self, nm_output: str):
        entries = [(int(a, 16), name) for a, kind, name in (line.split()[:3] for line in nm_output.splitlines() if len(line.split()) >= 3)
                   if kind in "tTwWA"]
        self.addrs = [a for a, _ in entries]
        self.names = [n for _, n in entries]

    @classmethod
    def read(cls, elf: Path) -> "Symbols":
        return cls(subprocess.run(["nm", "-n", str(elf)], capture_output=True, text=True, check=True).stdout)

    def name(self, addr: int) -> str:
        i = bisect.bisect_right(self.addrs, addr) - 1
        return self.names[i] if i >= 0 else "?"


@dataclass(frozen=True)
class MappedCart:
    symbols: Symbols
    base: int


def function_at(pc: int, firmware: Symbols, cart: MappedCart | None) -> str:
    if CART_TEXT[0] <= pc < CART_TEXT[1]:
        return f"cart:{cart.symbols.name(pc - cart.base)}" if cart else "cart:?"
    if CART_VECTOR[0] <= pc < CART_VECTOR[1]:
        return "vector stubs"
    if pc < ROM_END:
        return f"ROM:{firmware.name(pc)}"
    return firmware.name(pc)


# A sampled instruction and the generation of the cart mapped when it ran: load() maps another cart's code at the
# same addresses, so a cart address is named from the cart of its generation.
SampledPc = tuple[int, int]


def by_function(samples: dict[SampledPc, int], firmware: Symbols, carts: dict[int, MappedCart]) -> dict[str, int]:
    counts: dict[str, int] = {}
    for (pc, generation), count in samples.items():
        name = function_at(pc, firmware, carts.get(generation))
        counts[name] = counts.get(name, 0) + count
    return counts
