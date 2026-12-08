"""Names the functions that esp/debug_console.c's profiler sampled, from the firmware's and the cart's symbol tables."""
import bisect
import subprocess
from dataclasses import dataclass
from pathlib import Path

from cart_windows import CartWindows, build_target, cart_windows

# where each chip's mask ROM ends, as its soc.h has SOC_IROM_MASK_HIGH
ROM_END = {"esp32": 0x40070000, "esp32s3": 0x40060000}


@dataclass(frozen=True)
class AddressMap:
    """Where a chip runs what: its ROM up to rom_end, and the windows carts and the firmware's vector page are mapped
    into (esp/cart_windows.h)."""
    windows: CartWindows
    rom_end: int

    @classmethod
    def of_target(cls, target: str) -> "AddressMap":
        return cls(cart_windows(target), ROM_END[target])

    @classmethod
    def of_build(cls, build: Path) -> "AddressMap":
        return cls.of_target(build_target(build))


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


def function_at(pc: int, addresses: AddressMap, firmware: Symbols, cart: MappedCart | None) -> str:
    if addresses.windows.in_text(pc):
        return f"cart:{cart.symbols.name(pc - cart.base)}" if cart else "cart:?"
    if addresses.windows.in_vector(pc):
        return "vector stubs"
    if pc < addresses.rom_end:
        return f"ROM:{firmware.name(pc)}"
    return firmware.name(pc)


# A sampled instruction and the generation of the cart mapped when it ran: load() maps another cart's code at the
# same addresses, so a cart address is named from the cart of its generation.
SampledPc = tuple[int, int]


def by_function(samples: dict[SampledPc, int], addresses: AddressMap, firmware: Symbols,
                carts: dict[int, MappedCart]) -> dict[str, int]:
    counts: dict[str, int] = {}
    for (pc, generation), count in samples.items():
        name = function_at(pc, addresses, firmware, carts.get(generation))
        counts[name] = counts.get(name, 0) + count
    return counts
