"""Drives the console's debug protocol (esp/debug_console.c) over its USB serial port, printing what it logs.

Each argument is a command sent as one line, except:
  sleep SECONDS     waits while showing the output
  shot FILE.png     asks for the screen and saves it
  profile SECONDS   samples the game's core for that long, then prints where the time went by function, then
                    from the sampled call stacks, each function's time with and without its callees, the call tree
                    and the hottest call chains;
                    with --detail FUNCTION, also that function's hot source lines and instructions
  crash             prints the crash record the console kept from its last panic (esp/crash_record.c), decoded
                    against --build's ELFs (scripts/crash_report.py), or --cart-elf's for a cart installed from
                    another build
  install FILE [GAME]
                    sends a cart file (scripts/cart_file.py) to the console's cart store, named after the file, as
                    a cart of the game GAME (by default its own; scripts/install_game.py installs a whole game)
"""
import argparse
import re
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

import serial

from crash_report import NotDecoded, parse_crash, report_lines
from profile_stacks import (
    ProfileDump,
    StackEnd,
    call_tree,
    dump_seconds_left,
    inclusive_time,
    name_stacks,
    parse_dump,
    self_time,
    tree_lines,
)
from profile_symbols import AddressMap, MappedCart, SampledPc, Symbols, by_function


def pump(port: serial.Serial, seconds: float, log: list[str]):
    end = time.time() + seconds
    while time.time() < end:
        data = port.read(4096)
        if data:
            text = data.decode("utf-8", "replace")
            log.append(text)
            sys.stdout.write(text)
            sys.stdout.flush()


def detail(function: str, samples: dict[SampledPc, int], symbols: Symbols, elf: Path, total: int):
    """The firmware function's sampled instructions: share, source line and disassembly."""
    counts: dict[int, int] = {}
    for (pc, _), count in samples.items():
        counts[pc] = counts.get(pc, 0) + count
    pcs = sorted(((pc, count) for pc, count in counts.items() if symbols.name(pc) == function), key=lambda x: -x[1])
    if not pcs:
        print(f"\n{function}: no samples")
        return
    print(f"\n{function}: {100 * sum(c for _, c in pcs) / total:.1f}% of all samples")
    hot = pcs[:12]
    lines = subprocess.run(["addr2line", "-e", str(elf)] + [hex(pc) for pc, _ in hot],
                           capture_output=True, text=True, check=True).stdout.split()
    # objdump for xtensa only comes with the ESP-IDF toolchain
    for (pc, count), line in zip(hot, lines):
        asm = subprocess.run(["docker", "run", "--rm", "-v", f"{elf.parent.resolve()}:/e", "espressif/idf:v6.0.1",
                              "xtensa-esp32-elf-objdump", "-d", f"--start-address={hex(pc)}",
                              f"--stop-address={hex(pc + 1)}", f"/e/{elf.name}"],
                             capture_output=True, text=True).stdout
        instructions = [l.split("\t", 2)[-1].strip() for l in asm.splitlines() if re.match(r"\s+[0-9a-f]+:\t", l)]
        print(f"{100 * count / total:6.2f}%  {hex(pc)}  {line.split('/')[-1]}  " + "; ".join(instructions))


def profile(port: serial.Serial, seconds: float, log: list[str], build: Path, details: list[str]):
    port.write(b"prof on\n")
    pump(port, seconds, log)
    port.write(b"prof off\n")
    dump = parse_dump(read_dump(port))
    addresses = AddressMap.of_build(build)
    firmware = Symbols.read(build / "my_project.elf")
    # each cart's ELF is linked at the start of its window, and the cart runs this far into it
    carts = {generation: MappedCart(Symbols.read(build / "esp-idf" / "esp" / f"{c.id}.elf"), c.page_offset)
             for generation, c in dump.carts.items()}
    ran = ", ".join(c.id for _, c in sorted(dump.carts.items()))
    sampled = dump.pc_samples
    if sampled is None:
        print("\nprofile: this chip samples only the call stacks, so there's no per-instruction profile"
              + (f"; carts {ran}" if ran else ""))
        if details:
            print("profile: --detail needs sampled instructions, which this chip can't take")
        print_stacks(dump, addresses, firmware, carts)
        return
    functions = by_function(sampled.pcs, addresses, firmware, carts)
    counted = sum(functions.values())
    print(f"\nprofile: {counted} samples of {sampled.samples}" + (f", carts {ran}" if ran else ""))
    for name, count in sorted(functions.items(), key=lambda kv: -kv[1])[:30]:
        print(f"{100 * count / counted:6.2f}%  {name}")
    print_stacks(dump, addresses, firmware, carts)
    for function in details:
        detail(function, sampled.pcs, firmware, build / "my_project.elf", counted)


# what the console may go without printing a line of the dump, from prof off to "prof end"
DUMP_SILENCE_SECONDS = 5


def read_dump(port: serial.Serial) -> list[str]:
    """The dump's "prof ..." lines up to "prof end". Other tasks keep logging while it prints, so only its own lines
    show the console is getting on with it, and the counts it starts each part with bound how long it may take."""
    lines: list[str] = []
    silent_until = deadline = time.time() + DUMP_SILENCE_SECONDS
    while True:
        now = time.time()
        if now > silent_until:
            raise SystemExit(f"profile: the console printed none of its dump for {DUMP_SILENCE_SECONDS} s "
                             f"after {len(lines)} lines of it")
        if now > deadline:
            raise SystemExit(f"profile: the console didn't finish its dump in the time its counts allow, "
                             f"after {len(lines)} lines of it")
        line = port.readline().decode("utf-8", "replace").strip()
        if not line.startswith("prof "):
            continue
        if line == "prof end":
            return lines
        lines.append(line)
        silent_until = now + DUMP_SILENCE_SECONDS
        left = dump_seconds_left(line, port.baudrate)
        if left is not None:
            deadline = now + left


def print_stacks(dump: ProfileDump, addresses: AddressMap, firmware: Symbols, carts: dict[int, MappedCart]):
    total = dump.stack_samples
    if total == 0:
        print("\nstacks: no samples")
        return
    chains = name_stacks(dump.stacks, addresses, firmware, carts)
    ends = {end: sum(s.count for s in dump.stacks if s.end == end) for end in StackEnd}
    print(f"\nstacks: {total} samples, {dump.stack_lost} lost; {ends[StackEnd.TRUNCATED]} deeper than the walk, "
          f"{ends[StackEnd.BROKEN]} ending on an unreadable frame")
    inclusive = inclusive_time(chains)
    own = self_time(chains)
    print("  total    self")
    for name, count in inclusive.most_common(40):
        print(f"{100 * count / total:6.2f}%  {100 * own[name] / total:6.2f}%  {name}")
    print("\ncall tree, callers above callees (functions with at least 1%):")
    for line in tree_lines(call_tree(chains), total, 0.01):
        print(line)
    print("\nhottest call chains:")
    for chain, count in chains.most_common(15):
        print(f"{100 * count / total:6.2f}%  {' > '.join(chain)}")


def wait_line(port: serial.Serial, prefix: str, seconds: float, log: list[str]) -> str | None:
    """The first line starting with prefix, echoing everything until then."""
    deadline = time.time() + seconds
    while time.time() < deadline:
        line = port.readline().decode("utf-8", "replace")
        if not line:
            continue
        log.append(line)
        sys.stdout.write(line)
        if line.startswith(prefix):
            return line.strip()
    return None


# what cart transfers switch to; the console talks at 115200 otherwise
TRANSFER_BAUD = 921600
# what the console's install receives before it acknowledges (esp/debug_console.c)
INSTALL_CHUNK = 4096


def set_baud(port: serial.Serial, rate: int, log: list[str]) -> bool:
    port.write(f"baud {rate}\n".encode())
    if wait_line(port, f"baud: {rate}", 5, log) is None:
        print(f"baud: the console didn't switch to {rate}")
        return False
    port.baudrate = rate
    # The two ends switch at different moments, and the console drops what arrives in between, so a ping at the new
    # rate is repeated until it's answered; a newline first ends any garbage the console took for a command.
    for _ in range(20):
        port.write(b"\nping\n")
        if wait_line(port, "pong", 0.1, log):
            port.reset_input_buffer()
            return True
    print(f"baud: no answer from the console at {rate}")
    return False


def install(port: serial.Serial, carts: list[tuple[Path, str]], log: list[str]) -> bool:
    """Sends cart files, each with the game it's part of, in order; whether the console took them all. It stops at
    the first it doesn't."""
    if not set_baud(port, TRANSFER_BAUD, log):
        return False
    try:
        return all(send_cart(port, path, game, log) for path, game in carts)
    finally:
        set_baud(port, 115200, log)


def send_cart(port: serial.Serial, path: Path, game: str, log: list[str]) -> bool:
    data = path.read_bytes()
    port.write(f"install {path.stem} {game} {len(data)} {zlib.crc32(data):08x}\n".encode())
    if wait_line(port, "install:", 10, log) != "install: ready":
        print("install: the console didn't get ready")
        return False
    start = time.time()
    # a chunk at a time, as the console acknowledges them: there's no flow control on the wires
    for sent in range(0, len(data), INSTALL_CHUNK):
        chunk = data[sent:sent + INSTALL_CHUNK]
        port.write(chunk)
        have = f"install: have {sent + len(chunk)}"
        reply = wait_line(port, "install:", 5, log)
        if reply != have:
            print(f"install: {reply or 'no answer'} after sending {sent + len(chunk)} of {len(data)} bytes")
            return False
    # what the console says once it's placed the cart
    result = wait_line(port, "install:", 30, log)
    if result is None:
        print("install: no answer from the console")
        return False
    print(f"({len(data) >> 10}KB in {time.time() - start:.1f}s)")
    return result.startswith(f"install: {path.stem} installed")


def crash(port: serial.Serial, build: Path, cart_elf: Path | None):
    port.write(b"crash\n")
    lines: list[str] = []
    deadline = time.time() + 5
    while time.time() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        if line == "crash end":
            break
        # other tasks keep logging while the record prints
        if line.startswith("crash "):
            lines.append(line)
            print(line)
    else:
        raise SystemExit("crash: the console stopped before \"crash end\"")
    record = parse_crash(lines)
    if record is None:
        print("no crash recorded")
        return
    try:
        print("\n".join(report_lines(record, build, cart_elf)))
    except NotDecoded as e:
        print(f"crash: not decoded: {e}")


def write_png(path: str, width: int, height: int, raw: bytes):
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def save_shot(port: serial.Serial, path: str, scale: int = 4):
    port.write(b"shot\n")
    lines = []
    deadline = time.time() + 10
    while time.time() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        if line.startswith("shot:"):
            lines = [line]
        elif lines:
            if line == "shot end":
                break
            # other tasks keep logging while the screen is printed; only full rows of hex belong to it
            if len(line) == 128 and all(c in "0123456789abcdef" for c in line):
                lines.append(line)
    palette = [int(c, 16) for c in lines[0].split()[1:]]
    rgb = [bytes(((c >> 11) << 3, ((c >> 5) & 0x3F) << 2, (c & 0x1F) << 3)) for c in palette]
    rows = [bytes.fromhex(row) for row in lines[1:]]
    width = len(rows[0]) * 2 * scale
    raw = b""
    for row in rows:
        line = b"".join(rgb[px] * scale for b in row for px in (b & 0xF, b >> 4))
        raw += (b"\0" + line) * scale
    write_png(path, width, len(rows) * scale, raw)
    print(f"saved {path}")


def open_port(name: str, reset: bool) -> serial.Serial:
    port = serial.Serial()
    port.port = name
    port.baudrate = 115200
    port.timeout = 0.1
    # The board's auto-reset circuit pulls EN low while RTS is asserted without DTR. Linux asserts both when the
    # port opens, and releasing them one at a time passes through that state, so both stay asserted.
    port.dtr = True
    port.rts = True
    port.open()
    if reset:
        port.dtr = False
        time.sleep(0.1)
        port.dtr = True
    return port


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", default="/dev/ttyUSB0")
    p.add_argument("--reset", action="store_true", help="reset the board first")
    p.add_argument("--build", type=Path, default=Path("build"), help="the firmware build, for profile's and crash's symbols")
    p.add_argument("--cart-elf", type=Path, help="for crash: the crashed cart's ELF, from the build that made the "
                   "installed cart, when that isn't --build")
    p.add_argument("--detail", action="append", default=[], help="a firmware function to break down by line")
    p.add_argument("commands", nargs="*")
    args = p.parse_args()

    port = open_port(args.port, args.reset)
    log: list[str] = []
    for command in args.commands:
        if command.startswith("sleep "):
            pump(port, float(command.split()[1]), log)
            continue
        if command.startswith("profile "):
            profile(port, float(command.split()[1]), log, args.build, args.detail)
            continue
        if command == "crash":
            crash(port, args.build, args.cart_elf)
            continue
        if command.startswith("shot "):
            save_shot(port, command.split()[1])
            continue
        if command.startswith("install "):
            _, file, *game = command.split()
            path = Path(file)
            install(port, [(path, game[0] if game else path.stem)], log)
            continue
        port.write(command.encode() + b"\n")
        pump(port, 0.05, log)
    pump(port, 0.5, log)


if __name__ == "__main__":
    main()
