"""Decodes the crash record the console keeps across a panic's reboot (esp/crash_record.c), as its debug console's
`crash` command prints it, against the firmware build it ran: the backtrace's addresses become functions and source
lines, from the firmware's ELF or, for a cart's code, the cart's own ELF in that build.

  crash_report.py --build BUILD [--cart-elf ELF] FILE
        decodes a saved `crash` output (scripts/esp_console.py ... crash > FILE); scripts/esp_console.py decodes it
        itself when its commands include crash

A cart installed from another build than the firmware's has its ELF there: --cart-elf gives it. The addresses are
looked up with the Xtensa toolchain's addr2line, the installed one or else the one in the ESP-IDF image esp_build.py
builds with.
"""
import argparse
import hashlib
import shutil
import subprocess
import sys
from dataclasses import dataclass
from enum import Enum
from pathlib import Path

from esp_build import IDF_IMAGE
from cart_windows import CartWindows, build_target, cart_windows

XTENSA_ADDR2LINE = "xtensa-esp32-elf-addr2line"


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


class NotDecoded(Exception):
    pass


class ElfMismatch(NotDecoded):
    pass


class CartElfMissing(NotDecoded):
    pass


class Addr2lineFailed(NotDecoded):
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


@dataclass(frozen=True)
class CartSymbols:
    """The recorded cart and the ELF its addresses are looked up in."""
    cart: CrashCart
    elf: Path


def build_cart_elf(build: Path, cart: CrashCart) -> Path:
    """The cart's ELF in the firmware's own build, which is the one to use when the cart was installed from it."""
    return build / "esp-idf" / "esp" / f"{cart.id}.elf"


def lookup(pc: int, windows: CartWindows, firmware: Path, cart: CartSymbols | None) -> Lookup | None:
    """None for the cart vector's stubs, which have no source, and for cart addresses with no cart recorded."""
    if windows.in_text(pc):
        if cart is None:
            return None
        # each cart's ELF is linked at the start of its window, and the cart ran this far into it
        return Lookup(cart.elf, pc - cart.cart.page_offset)
    if windows.in_vector(pc):
        return None
    return Lookup(firmware, pc)


def addr2line_command(elf: Path, addrs: list[int]) -> list[str]:
    """The ELFs are Xtensa's, which only its own toolchain reads."""
    flags = ["-pfiC"] + [hex(a) for a in addrs]
    if shutil.which(XTENSA_ADDR2LINE):
        return [XTENSA_ADDR2LINE, "-e", str(elf)] + flags
    # the image's entry point sets the toolchain up with a banner on stdout, which would read as answers, so its setup
    # is run here with that kept aside, and shown only if it fails
    setup = '. "$IDF_PATH/export.sh" > /tmp/export.log 2>&1 || { cat /tmp/export.log >&2; exit 1; }; exec "$@"'
    return ["docker", "run", "--rm", "-v", f"{elf.parent.resolve()}:/elf:ro", "--entrypoint", "bash", IDF_IMAGE,
            "-c", setup, "setup", XTENSA_ADDR2LINE, "-e", f"/elf/{elf.name}"] + flags


def addr2line(elf: Path, addrs: list[int]) -> dict[int, str]:
    result = subprocess.run(addr2line_command(elf, addrs), capture_output=True, text=True)
    if result.returncode != 0:
        raise Addr2lineFailed(f"{XTENSA_ADDR2LINE} on {elf} failed: {result.stderr.strip()}")
    out = result.stdout
    # -i adds "(inlined by)" lines after an address's own, so the answers are split where each address's starts
    answers: list[list[str]] = []
    for line in out.splitlines():
        if line.lstrip().startswith("(inlined by)") and answers:
            answers[-1].append(line.strip())
        else:
            answers.append([line.strip()])
    return {a: " <- ".join(answer) for a, answer in zip(addrs, answers)}


def report_lines(record: CrashRecord, build: Path, cart_elf: Path | None) -> list[str]:
    """cart_elf is the recorded cart's ELF when it was installed from another build, None for the firmware build's."""
    firmware = build / "my_project.elf"
    check_elf(record, firmware)
    cart = None
    if record.cart is not None:
        cart = CartSymbols(record.cart, cart_elf if cart_elf is not None else build_cart_elf(build, record.cart))
        if not cart.elf.is_file():
            raise CartElfMissing(f"{cart.elf} doesn't exist, so the cart was installed from another build: give that "
                                 f"build's ELF for it with --cart-elf")
    windows = cart_windows(build_target(build))
    lookups = [lookup(f.pc, windows, firmware, cart) for f in record.backtrace]
    names: dict[tuple[Path, int], str] = {}
    for elf in {l.elf for l in lookups if l is not None}:
        addrs = sorted({l.addr for l in lookups if l is not None and l.elf == elf})
        names.update({(elf, a): name for a, name in addr2line(elf, addrs).items()})
    out = [f"crash: {record.reason}" + (f" ({record.description})" if record.description else ""),
           f"  task {record.task} on core {record.core}, {record.boots_since} boot(s) ago"]
    if cart is not None:
        out.append(f"  cart {cart.cart.id}, {cart.cart.ticks / 60:.2f}s into its time(), symbols from {cart.elf}")
    out.append(f"  pc {record.regs['pc']:08x} excvaddr {record.regs['excvaddr']:08x} exccause {record.regs['exccause']}")
    for frame, where in zip(record.backtrace, lookups):
        name = "cart vector stub" if where is None and windows.in_vector(frame.pc) else \
            "a cart, none recorded" if where is None else names[(where.elf, where.addr)]
        prefix = f"cart:{record.cart.id} " if where is not None and where.elf != firmware else ""
        out.append(f"  {frame.pc:08x}  {prefix}{name}")
    if record.end != BacktraceEnd.COMPLETE:
        out.append(f"  backtrace {record.end.value}")
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--build", type=Path, required=True, help="the firmware build the crash happened in")
    p.add_argument("--cart-elf", type=Path, help="the crashed cart's ELF, from the build that made the installed cart, "
                   "when that isn't --build")
    p.add_argument("file", type=Path, help="the crash command's output; other lines in it are left out")
    args = p.parse_args()
    lines = [l.strip() for l in args.file.read_text().splitlines() if l.strip().startswith("crash ")]
    lines = [l for l in lines if l != "crash end"]
    record = parse_crash(lines)
    if record is None:
        print("no crash recorded")
        return
    try:
        print("\n".join(report_lines(record, args.build, args.cart_elf)))
    except NotDecoded as e:
        sys.exit(str(e))


if __name__ == "__main__":
    main()
