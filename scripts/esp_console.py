"""Drives the console's debug protocol (esp/debug_console.c) over its USB serial port, printing what it logs.

Each argument is a command sent as one line, except `sleep SECONDS`, which waits while showing the output, and
`shot FILE.png`, which asks for the screen and saves it.
"""
import argparse
import struct
import sys
import time
import zlib

import serial


def pump(port: serial.Serial, seconds: float):
    end = time.time() + seconds
    while time.time() < end:
        data = port.read(4096)
        if data:
            sys.stdout.write(data.decode("utf-8", "replace"))
            sys.stdout.flush()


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


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", default="/dev/ttyUSB0")
    p.add_argument("--reset", action="store_true", help="reset the board first")
    p.add_argument("commands", nargs="*")
    args = p.parse_args()

    port = serial.Serial()
    port.port = args.port
    port.baudrate = 115200
    port.timeout = 0.1
    # the board's auto-reset circuit reads these lines: keep them released unless a reset is wanted
    port.dtr = False
    port.rts = False
    port.open()
    if args.reset:
        port.rts = True
        time.sleep(0.1)
        port.rts = False

    for command in args.commands:
        if command.startswith("sleep "):
            pump(port, float(command.split()[1]))
            continue
        if command.startswith("shot "):
            save_shot(port, command.split()[1])
            continue
        port.write(command.encode() + b"\n")
        pump(port, 0.05)
    pump(port, 0.5)


if __name__ == "__main__":
    main()
