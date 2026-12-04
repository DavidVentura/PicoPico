"""Drives the console's debug protocol (esp/debug_console.c) over its USB serial port, printing what it logs.

Each argument is a command sent as one line, except:
  sleep SECONDS     waits while showing the output
  shot FILE.png     asks for the screen and saves it
  profile SECONDS   samples the game's core for that long, then prints where the time went by function;
                    with --detail FUNCTION, also that function's hot source lines and instructions
  install FILE [GAME]
                    sends a cart file (scripts/cart_file.py) to the console's cart store, named after the file, as
                    a cart of the game GAME (by default its own; scripts/install_game.py installs a whole game)
"""
import argparse
import bisect
import re
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

import serial


def pump(port: serial.Serial, seconds: float, log: list[str]):
    end = time.time() + seconds
    while time.time() < end:
        data = port.read(4096)
        if data:
            text = data.decode("utf-8", "replace")
            log.append(text)
            sys.stdout.write(text)
            sys.stdout.flush()


class Symbols:
    """Function names by address, from an ELF's symbol table."""

    def __init__(self, elf: Path):
        out = subprocess.run(["nm", "-n", str(elf)], capture_output=True, text=True, check=True).stdout
        entries = [(int(a, 16), name) for a, kind, name in (line.split()[:3] for line in out.splitlines() if len(line.split()) >= 3)
                   if kind in "tTwWA"]
        self.addrs = [a for a, _ in entries]
        self.names = [n for _, n in entries]

    def name(self, addr: int) -> str:
        i = bisect.bisect_right(self.addrs, addr) - 1
        return self.names[i] if i >= 0 else "?"


# the windows esp/cart_layout.h maps carts and the firmware's vector page into
CART_VECTOR = (0x40380000, 0x40390000)
CART_TEXT = (0x40390000, 0x40400000)


def detail(function: str, samples: dict[int, int], symbols: "Symbols", elf: Path, total: int):
    """The function's sampled 16-byte blocks: share, source line and instructions."""
    blocks = sorted((a, c) for a, c in samples.items() if symbols.name(a) == function)
    if not blocks:
        print(f"\n{function}: no samples")
        return
    print(f"\n{function}: {100 * sum(c for _, c in blocks) / total:.1f}% of all samples")
    lines = subprocess.run(["addr2line", "-e", str(elf)] + [hex(a) for a, _ in blocks],
                           capture_output=True, text=True, check=True).stdout.split()
    # objdump for xtensa only comes with the ESP-IDF toolchain
    for (addr, count), line in sorted(zip(blocks, lines), key=lambda x: -x[0][1])[:12]:
        asm = subprocess.run(["docker", "run", "--rm", "-v", f"{elf.parent.resolve()}:/e", "espressif/idf:v5.5.1",
                              "xtensa-esp32-elf-objdump", "-d", f"--start-address={hex(addr)}",
                              f"--stop-address={hex(addr + 16)}", f"/e/{elf.name}"],
                             capture_output=True, text=True).stdout
        instructions = [l.split("\t", 2)[-1].strip() for l in asm.splitlines() if re.match(r"\s+[0-9a-f]+:\t", l)]
        print(f"{100 * count / total:6.2f}%  {hex(addr)}  {line.split('/')[-1]}  " + "; ".join(instructions))


def profile(port: serial.Serial, seconds: float, log: list[str], build: Path, details: list[str]):
    port.write(b"prof on\n")
    pump(port, seconds, log)
    port.write(b"prof off\n")
    samples: dict[int, int] = {}
    total = 0
    deadline = time.time() + 30
    while time.time() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        m = re.match(r"prof ([0-9a-f]{8}) (\d+)$", line)
        if m:
            samples[int(m.group(1), 16)] = int(m.group(2))
            continue
        if line.startswith("prof samples"):
            total = int(line.split()[2])
        if line == "prof end":
            break
    # the cart's ELF is linked at the start of its window, and the cart runs this far into it
    carts = re.findall(r"native_cart: cart (\w+): \d+ bytes mapped at (0x[0-9a-f]+)", "".join(log))
    firmware = Symbols(build / "my_project.elf")
    cart = Symbols(build / "esp-idf" / "esp" / f"{carts[-1][0]}.elf") if carts else None
    cart_shift = int(carts[-1][1], 16) if carts else 0
    by_function: dict[str, int] = {}
    for addr, count in samples.items():
        if CART_TEXT[0] <= addr < CART_TEXT[1]:
            name = f"cart:{cart.name(addr - cart_shift)}" if cart else "cart:?"
        elif CART_VECTOR[0] <= addr < CART_VECTOR[1]:
            name = "vector stubs"
        elif addr < 0x40070000:
            name = f"ROM:{firmware.name(addr)}"
        else:
            name = firmware.name(addr)
        by_function[name] = by_function.get(name, 0) + count
    counted = sum(by_function.values())
    print(f"\nprofile: {counted} samples of {total}" + (f", cart {carts[-1][0]}" if carts else ""))
    for name, count in sorted(by_function.items(), key=lambda kv: -kv[1])[:30]:
        print(f"{100 * count / counted:6.2f}%  {name}")
    for function in details:
        detail(function, samples, firmware, build / "my_project.elf", counted)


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


def set_baud(port: serial.Serial, rate: int, log: list[str]) -> bool:
    port.write(f"baud {rate}\n".encode())
    if wait_line(port, "baud:", 5, log) is None:
        print(f"baud: the console didn't switch to {rate}")
        return False
    port.baudrate = rate
    return True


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
    port.write(data)
    port.flush()
    # what the console says once it's placed the cart: sending takes about 1s per 90KB
    result = wait_line(port, "install:", 30, log)
    if result is None:
        print("install: no answer from the console")
        return False
    print(f"({len(data) >> 10}KB in {time.time() - start:.1f}s)")
    return result.startswith(f"install: {path.stem} installed")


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
    p.add_argument("--build", type=Path, default=Path("build"), help="the firmware build, for profile's symbols")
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
