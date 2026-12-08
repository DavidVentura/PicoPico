# /// script
# dependencies = ["pyserial"]
# ///
"""Compares firmware builds on the console: for each build in turn it flashes it, installs the scenarios' games from
it over the serial port, plays each scenario and reads what the console reports, then prints the medians.

  uv run scripts/bench_board.py --variant NAME=DIR [--variant ...] [--scenario NAME ...] [--runs N]

DIR is a variant scripts/esp_build.py built. Each variant is flashed once and its games installed once, then played
for all its runs, as switching firmware is most of a benchmark's time. Scenarios: """
import argparse
import contextlib
import io
import re
import statistics
import subprocess
from dataclasses import dataclass
from pathlib import Path

from esp_build import IDF_IMAGE, build_directory
from serve_carts import layout_constant

# the v2 board's chip: the bench resets and talks to its console through the board's USB serial chip at
# /dev/ttyUSB0, which the v3 board doesn't have
TARGET = "esp32"


@dataclass(frozen=True)
class Wait:
    seconds: float


@dataclass(frozen=True)
class Press:
    buttons: str


@dataclass(frozen=True)
class FrameWindow:
    """Frame reports over the given time; at 30 fps the console prints one per 60 frames."""
    seconds: float


@dataclass(frozen=True)
class StartOf:
    """The console's start log for the cart, which a load() during the steps before brings up."""
    cart: str


Step = Wait | Press | FrameWindow | StartOf


@dataclass(frozen=True)
class Scenario:
    game: str
    steps: tuple[Step, ...]


# Each starts from a reset console running the game; the waits are what the game takes to get to the scene.
SCENARIOS = {
    "airpico-title": Scenario("mot_airpico", (Wait(10), FrameWindow(4.2))),
    "airpico-flight": Scenario("mot_airpico", (Wait(10), Press("d"), Wait(1), Press("x"), Wait(1.5), Press("x"),
                                               Wait(10), FrameWindow(4.2))),
    "airpico-load": Scenario("mot_airpico", (Wait(4), StartOf("mot_airpicogame-3"))),
    "libryinth-load": Scenario("libryinth", (Wait(8), Press("o"), Wait(10), StartOf("libryinth_3-2"))),
    "libryinth-tutorial": Scenario("libryinth", (Wait(8), Press("o"), Wait(14), FrameWindow(4.2))),
    "terranova-title": Scenario("terranova", (Wait(8), FrameWindow(4.2))),
}
__doc__ += ", ".join(SCENARIOS)


@dataclass(frozen=True)
class FrameReport:
    drawn_per_second: float
    skipped: int
    update_us: int
    draw_us: int


@dataclass(frozen=True)
class StartReport:
    total_ms: int
    stop_ms: int
    data_ms: int
    code_ms: int
    init_ms: int


FRAMES = re.compile(r"frames: \d+ in \d+ ms, ([\d.]+) drawn per second, target \d+, \d+ over budget, (\d+) draws skipped$")
CPU = re.compile(r"cpu: update (\d+) us, draw (\d+) us, flip \d+ us; ")
PARSING = re.compile(r"Parsing cart (\S+)$")
STARTED = re.compile(r"Starting took (\d+)ms: stopping the last cart (\d+), its data (\d+), code and top-level (\d+), "
                     r"_init (\d+)$")


def frame_reports(lines: list[str]) -> list[FrameReport]:
    """Each frames: line with the cpu: line after it."""
    reports = []
    for frames, cpu in zip(lines, lines[1:]):
        f, c = FRAMES.match(frames), CPU.match(cpu)
        if f and c:
            reports.append(FrameReport(float(f.group(1)), int(f.group(2)), int(c.group(1)), int(c.group(2))))
    return reports


def start_report(lines: list[str], cart: str) -> StartReport:
    """The start log after the console parsed the cart; carts started before it in the same lines are skipped."""
    parsing = None
    for line in lines:
        if m := PARSING.match(line):
            parsing = m.group(1)
        elif (m := STARTED.match(line)) and parsing == cart:
            return StartReport(*(int(g) for g in m.groups()))
    raise ValueError(f"no start log for {cart}")


@dataclass(frozen=True)
class Spread:
    median: float
    low: float
    high: float

    def text(self, unit: str) -> str:
        return f"{self.median:7.1f} {unit} ({self.low:.1f}-{self.high:.1f})"


def spread(values: list[float]) -> Spread:
    return Spread(statistics.median(values), min(values), max(values))


# ---- the console ----

def flash(variant: Path):
    result = subprocess.run(["docker", "run", "--rm", "--device=/dev/ttyUSB0", "-v", f"{variant / 'project'}:/project",
                             "-w", "/project", IDF_IMAGE, "esptool.py", "--chip", TARGET, "-p", "/dev/ttyUSB0", "-b",
                             "921600", "write_flash", "0x10000", str(build_directory(Path("/project"), TARGET) / "my_project.bin")],
                            capture_output=True, text=True)
    if "Hash of data verified" not in result.stdout:
        raise SystemExit(f"bench_board: flashing {variant} failed\n{result.stdout[-2000:]}{result.stderr[-2000:]}")


def wait_ready():
    """Until the console answers: after a flash it boots, opens its store and starts its console task."""
    from esp_console import open_port, wait_line
    port = open_port("/dev/ttyUSB0", reset=False)
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            for _ in range(20):
                port.write(b"tasks\n")
                if wait_line(port, "tasks end", 1, []):
                    return
    finally:
        port.close()
    raise SystemExit("bench_board: the console didn't answer after flashing")


def install(variant: Path, game: str):
    from install_game import game_carts, install_over_serial
    install_over_serial("/dev/ttyUSB0", game, game_carts(build_directory(variant / "project", TARGET), game,
                                                         layout_constant("CART_MAGIC")))


def play(scenario: Scenario) -> list[str]:
    """The console's lines while it plays the scenario from a reset."""
    from esp_console import open_port, pump
    port = open_port("/dev/ttyUSB0", reset=True)
    log: list[str] = []
    # pump echoes the console, which would bury the results
    with contextlib.redirect_stdout(io.StringIO()):
        _play_steps(port, scenario, log, pump)
    # the port's reads end anywhere, mid-line included
    return [line.strip() for line in "".join(log).splitlines()]


def _play_steps(port, scenario: Scenario, log: list[str], pump):
    try:
        pump(port, 4, log)
        port.write(f"run {scenario.game}\n".encode())
        for step in scenario.steps:
            if isinstance(step, Wait):
                pump(port, step.seconds, log)
            elif isinstance(step, Press):
                port.write(f"press {step.buttons}\n".encode())
                pump(port, 0.05, log)
            elif isinstance(step, FrameWindow):
                port.write(b"perf on\n")
                pump(port, step.seconds, log)
                port.write(b"perf off\n")
                pump(port, 0.5, log)
    finally:
        port.close()


def measure(scenario: Scenario, lines: list[str]) -> list[FrameReport] | StartReport:
    window = [s for s in scenario.steps if isinstance(s, (FrameWindow, StartOf))]
    if isinstance(window[0], StartOf):
        return start_report(lines, window[0].cart)
    reports = frame_reports(lines)
    if not reports:
        raise SystemExit(f"bench_board: no frame reports; does {scenario.game} run on this build?\n" + "\n".join(lines[-15:]))
    return reports


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--variant", action="append", required=True, help="NAME=DIR, a build scripts/esp_build.py made")
    p.add_argument("--scenario", action="append", choices=list(SCENARIOS), help="all of them by default")
    p.add_argument("--runs", type=int, default=2)
    args = p.parse_args()
    variants = {name: Path(path) for name, path in (v.split("=", 1) for v in args.variant)}
    scenarios = args.scenario or list(SCENARIOS)
    frames: dict[tuple[str, str], list[FrameReport]] = {}
    starts: dict[tuple[str, str], list[StartReport]] = {}
    for name, variant in variants.items():
        flash(variant)
        wait_ready()
        for game in dict.fromkeys(SCENARIOS[s].game for s in scenarios):
            install(variant, game)
        for run in range(args.runs):
            print(f"{name}: run {run + 1}", flush=True)
            for s in scenarios:
                result = measure(SCENARIOS[s], play(SCENARIOS[s]))
                if isinstance(result, StartReport):
                    starts.setdefault((s, name), []).append(result)
                else:
                    frames.setdefault((s, name), []).extend(result)
    for s in scenarios:
        print(f"\n{s}")
        for name in variants:
            if (s, name) in starts:
                got = starts[(s, name)]
                print(f"  {name:12} start {spread([r.total_ms for r in got]).text('ms')}  "
                      f"_init {spread([r.init_ms for r in got]).text('ms')}")
                continue
            got = frames[(s, name)]
            print(f"  {name:12} draw {spread([r.draw_us / 1000 for r in got]).text('ms')}  "
                  f"update {spread([r.update_us / 1000 for r in got]).text('ms')}  "
                  f"{spread([r.drawn_per_second for r in got]).text('fps')}  over {len(got)} windows")


if __name__ == "__main__":
    main()
