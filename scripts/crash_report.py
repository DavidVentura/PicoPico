"""Decodes the crash record the console keeps across a panic's reboot (esp/crash_record.c), as its debug console's
`crash` command prints it, against the firmware build it ran: the backtrace's addresses become functions and source
lines, from the firmware's ELF or, for a cart's code, the cart's own ELF in that build.

  crash_report.py --build BUILD FILE     decodes a saved `crash` output (scripts/esp_console.py ... crash > FILE);
                                         scripts/esp_console.py decodes it itself when its commands include crash
"""
import argparse
import hashlib
import subprocess
import sys
from dataclasses import dataclass
from enum import Enum
from pathlib import Path

from profile_symbols import CART_TEXT, CART_VECTOR


class BacktraceEnd(Enum):
    COMPLETE = "complete"
    CORRUPTED = "corrupted"
    CONTINUES = "continues"


@dataclass(frozen=True)
class CrashFrame:
    pc: int
    sp: int


@dataclass(frozen=True)
class CrashCart:
    id: str
    page_offset: int
    ticks: int


@dataclass(frozen=True)
class CrashRecord:
    boots_since: int
    reason: str
    description: str
    task: str
    core: int
    elf_sha: str
    cart: CrashCart | None
    regs: dict[str, int]
    a: tuple[int, ...]
    backtrace: tuple[CrashFrame, ...]
    end: BacktraceEnd


class CrashParseError(ValueError):
    pass


def parse_crash(lines: list[str]) -> CrashRecord | None:
    """The record from the `crash` command's lines (other output already left out), None for "crash none"."""
    fields: dict[str, str] = {}
    for line in lines:
        if not line.startswith("crash "):
            raise CrashParseError(f"not a crash line: {line!r}")
        key, _, rest = line[len("crash "):].partition(" ")
        if key in fields:
            raise CrashParseError(f"crash {key} given twice")
        fields[key] = rest
    if "none" in fields:
        if len(fields) != 1:
            raise CrashParseError("crash none with a record")
        return None
    try:
        task, core_word, core = fields["task"].split(" ")
        if core_word != "core":
            raise CrashParseError(f"bad crash task line: {fields['task']!r}")
        cart = None
        if "cart" in fields:
            cart_id, offset, ticks_word, ticks = fields["cart"].split(" ")
            if ticks_word != "ticks":
                raise CrashParseError(f"bad crash cart line: {fields['cart']!r}")
            cart = CrashCart(cart_id, int(offset, 16), int(ticks))
        words = fields["regs"].split(" ")
        regs = {words[i]: int(words[i + 1], 16 if words[i] != "exccause" else 10) for i in range(0, len(words), 2)}
        a = tuple(int(v, 16) for v in fields["a"].split(" "))
        if len(a) != 16:
            raise CrashParseError(f"{len(a)} address registers, not 16")
        end_word, *frames = fields["backtrace"].split(" ")
        backtrace = tuple(CrashFrame(int(pc, 16), int(sp, 16)) for pc, sp in (f.split(":") for f in frames))
        return CrashRecord(boots_since=int(fields["boots-since"]), reason=fields["reason"],
                           description=fields["description"], task=task, core=int(core), elf_sha=fields["elf"],
                           cart=cart, regs=regs, a=a, backtrace=backtrace, end=BacktraceEnd(end_word))
    except KeyError as missing:
        raise CrashParseError(f"crash {missing.args[0]} is missing") from None


class ElfMismatch(Exception):
    pass


def check_elf(record: CrashRecord, elf: Path):
    """The record's addresses mean nothing in another firmware's ELF."""
    sha = hashlib.sha256(elf.read_bytes()).hexdigest()
    if not sha.startswith(record.elf_sha):
        raise ElfMismatch(f"the crash is from firmware {record.elf_sha}, {elf} is {sha[:len(record.elf_sha)]}")


@dataclass(frozen=True)
class Lookup:
    """Where to look a backtrace address up: an ELF and the address in it."""
    elf: Path
    addr: int


def lookup(pc: int, firmware: Path, cart: CrashCart | None, build: Path) -> Lookup | None:
    """None for the cart vector's stubs, which have no source, and for cart addresses with no cart recorded."""
    if CART_TEXT[0] <= pc < CART_TEXT[1]:
        if cart is None:
            return None
        # each cart's ELF is linked at the start of its window, and the cart ran this far into it
        return Lookup(build / "esp-idf" / "esp" / f"{cart.id}.elf", pc - cart.page_offset)
    if CART_VECTOR[0] <= pc < CART_VECTOR[1]:
        return None
    return Lookup(firmware, pc)


def addr2line(elf: Path, addrs: list[int]) -> dict[int, str]:
    out = subprocess.run(["addr2line", "-pfiC", "-e", str(elf)] + [hex(a) for a in addrs],
                         capture_output=True, text=True, check=True).stdout
    # -i adds "(inlined by)" lines after an address's own, so the answers are split where each address's starts
    answers: list[list[str]] = []
    for line in out.splitlines():
        if line.lstrip().startswith("(inlined by)") and answers:
            answers[-1].append(line.strip())
        else:
            answers.append([line.strip()])
    return {a: " <- ".join(answer) for a, answer in zip(addrs, answers)}


def report_lines(record: CrashRecord, build: Path) -> list[str]:
    firmware = build / "my_project.elf"
    check_elf(record, firmware)
    lookups = [lookup(f.pc, firmware, record.cart, build) for f in record.backtrace]
    names: dict[tuple[Path, int], str] = {}
    for elf in {l.elf for l in lookups if l is not None}:
        addrs = sorted({l.addr for l in lookups if l is not None and l.elf == elf})
        names.update({(elf, a): name for a, name in addr2line(elf, addrs).items()})
    out = [f"crash: {record.reason}" + (f" ({record.description})" if record.description else ""),
           f"  task {record.task} on core {record.core}, {record.boots_since} boot(s) ago"]
    if record.cart:
        out.append(f"  cart {record.cart.id}, {record.cart.ticks / 60:.2f}s into its time()")
    out.append(f"  pc {record.regs['pc']:08x} excvaddr {record.regs['excvaddr']:08x} exccause {record.regs['exccause']}")
    for frame, where in zip(record.backtrace, lookups):
        name = "cart vector stub" if where is None and CART_VECTOR[0] <= frame.pc < CART_VECTOR[1] else \
            "a cart, none recorded" if where is None else names[(where.elf, where.addr)]
        prefix = f"cart:{record.cart.id} " if where is not None and where.elf != firmware else ""
        out.append(f"  {frame.pc:08x}  {prefix}{name}")
    if record.end != BacktraceEnd.COMPLETE:
        out.append(f"  backtrace {record.end.value}")
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--build", type=Path, required=True, help="the firmware build the crash happened in")
    p.add_argument("file", type=Path, help="the crash command's output; other lines in it are left out")
    args = p.parse_args()
    lines = [l.strip() for l in args.file.read_text().splitlines() if l.strip().startswith("crash ")]
    lines = [l for l in lines if l != "crash end"]
    record = parse_crash(lines)
    if record is None:
        print("no crash recorded")
        return
    try:
        print("\n".join(report_lines(record, args.build)))
    except ElfMismatch as e:
        sys.exit(str(e))


if __name__ == "__main__":
    main()
