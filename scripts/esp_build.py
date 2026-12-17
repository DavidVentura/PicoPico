"""Builds the ESP firmware from a snapshot of the working tree, kept on disk, optionally with a patch applied: one
variant of the firmware for scripts/bench_board.py to compare.

  esp_build.py --out DIR [--target TARGET] [--ref COMMIT] [--patch FILE] --entry CART.p8... --games GAMES
               --ccache CACHE

DIR/project is the snapshot and DIR/project/build/TARGET the build, for the chip TARGET (esp32, the default, for the
v2 board; esp32s3 for the v3 board): the working tree as it is, lua-but-worse's included, or with --ref the
repository at COMMIT and lua-but-worse at the commit it records there. Later runs with the same DIR rebuild
incrementally, each target in its own build directory, so one DIR can hold both. FILE is a patch against the
repository, as git diff writes it, applied to the snapshot only.
Each --entry is a cart that starts a game, in a directory of the game's own as scripts/fetch_game.py lays one out;
that directory's carts are copied in with their BBS listings and built in, the entry's game with the parts it loads
(EXTRA_CARTS). GAMES is all, or the ids of the games to build carts for
separated by commas (ESP_GAMES); CACHE is the compiler's cache, kept on disk across builds and variants. Both are
required, as leaving either out makes a build slow. It prints the build's CART_ABI. With LBW_CACHE set, the build
shares lbw's compiles with every other build on the machine (lua-but-worse/lbw/compile_cache.py).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from bbs_listing import LISTING_SUFFIX

REPO = Path(__file__).resolve().parent.parent
IDF_IMAGE = "espressif/idf:v6.0.1"
# the machine's own limits, so a build can't take it over
DOCKER_LIMITS = ["--memory=4g", "--cpus=4"]
# what a snapshot leaves out: other builds, version control, the user's board files, and the sdkconfig a build in
# the working tree generated, which the snapshot's build makes afresh (configure)
EXCLUDES = ["build-test", "build-pc", "/build", ".git", "board", ".claude", "__pycache__", ".worktrees", ".venv",
            "/sdkconfig", "/sdkconfig.old"]
TARGETS = ("esp32", "esp32s3")


def build_directory(project: Path, target: str) -> Path:
    return project / "build" / target


def docker(project: Path, ccache: Path, options: list[str], *command: str) -> subprocess.CompletedProcess:
    # every variant's snapshot is /project in the container, so the compiler's cache hits across variants
    return subprocess.run(["docker", "run", "--rm", *DOCKER_LIMITS, "-e", "PYTHONDONTWRITEBYTECODE=1", "-e", "IDF_CCACHE_ENABLE=1",
                           "-e", "CCACHE_DIR=/ccache", "-v", f"{ccache}:/ccache", "-v", f"{project}:/project", *options,
                           "-w", "/project", IDF_IMAGE, *command], capture_output=True, text=True)


def lbw_cache_options() -> list[str]:
    """The docker options that give a build in a container the compile cache LBW_CACHE names on this machine
    (lua-but-worse/lbw/compile_cache.py), so it compiles no cart the host's builds have compiled, nor they its."""
    setting = os.environ.get("LBW_CACHE")
    if setting is None:
        return []
    directory = Path(setting)
    if not directory.is_absolute():
        raise SystemExit(f"LBW_CACHE must be an absolute directory, not {setting!r}")
    directory.mkdir(parents=True, exist_ok=True)
    return ["-e", "LBW_CACHE=/lbw-cache", "-v", f"{directory}:/lbw-cache"]


def export(stage: Path, ref: str):
    """The repository at ref, and lua-but-worse at the commit ref records, into the empty directory stage."""
    archive = subprocess.run(["git", "-C", str(REPO), "archive", ref], capture_output=True, check=True).stdout
    subprocess.run(["tar", "-x", "-C", str(stage)], input=archive, check=True)
    submodule = subprocess.run(["git", "-C", str(REPO), "rev-parse", f"{ref}:lua-but-worse"], capture_output=True,
                               text=True, check=True).stdout.strip()
    lbw = stage / "lua-but-worse"
    lbw.mkdir(exist_ok=True)
    archive = subprocess.run(["git", "-C", str(REPO / "lua-but-worse"), "archive", submodule], capture_output=True,
                             check=True).stdout
    subprocess.run(["tar", "-x", "-C", str(lbw)], input=archive, check=True)


def settle(stage: Path, project: Path):
    """Makes project's files stage's, leaving its build directory. A file whose content changes is written anew, so
    its time is now and the build recompiles what depends on it; a file whose content stays keeps its time, so the
    build stays incremental. The times stage's files came with can't be trusted: git archive gives them their
    commit's, older than objects built from another commit, and a working tree's file can be older than the patched
    copy built before it."""
    project.mkdir(parents=True, exist_ok=True)
    subprocess.run(["rsync", "-rlpc", "--delete", "--exclude=/build", f"{stage}/", f"{project}/"], check=True)


def snapshot_entry(entry: Path) -> str:
    """Where the entry is in the snapshot's extra directory: under its game's directory's name."""
    return f"{entry.parent.name}/{entry.name}"


def check_games(entries: list[Path]):
    """That every entry is there and the snapshot can hold each game's directory under its own name."""
    by_name: dict[str, set[Path]] = {}
    for entry in entries:
        if not entry.is_file():
            raise SystemExit(f"{entry} doesn't exist")
        by_name.setdefault(entry.parent.name, set()).add(entry.parent.resolve())
    shared = [f"{name}: {', '.join(sorted(map(str, directories)))}" for name, directories in by_name.items()
              if len(directories) > 1]
    if shared:
        raise SystemExit("games' directories of one name:\n  " + "\n  ".join(shared))


def copy_games(extra: Path, entries: list[Path]):
    """The entries' games' directories into extra, each under its name, as scripts/games.py builds every cart of a
    game's directory and finds its parts only there."""
    for directory in sorted({entry.parent for entry in entries}):
        into = extra / directory.name
        into.mkdir(parents=True, exist_ok=True)
        # with what the BBS lists them by, which names their games (scripts/bbs_listing.py)
        for cart in [*directory.glob("*.p8"), *directory.glob(f"*{LISTING_SUFFIX}")]:
            (into / cart.name).write_bytes(cart.read_bytes())


def snapshot(project: Path, ref: str | None, entries: list[Path], patch: Path | None):
    stage = project.parent / "stage"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    if ref:
        export(stage, ref)
    else:
        subprocess.run(["rsync", "-a", *(f"--exclude={e}" for e in EXCLUDES), f"{REPO}/", f"{stage}/"], check=True)
    copy_games(stage / "extra", entries)
    if patch:
        subprocess.run(["patch", "-p1", "--forward", "-d", str(stage), "-i", str(patch.resolve())], check=True)
    settle(stage, project)
    shutil.rmtree(stage)


def configure(project: Path, target: str):
    """Leaves the build the sdkconfig its snapshot asks for. ESP-IDF only adds to an sdkconfig that exists what it
    lacks, so a variant's sdkconfig.defaults would be lost on the one built before it: the build makes it afresh
    every time. Commits from before sdkconfig.defaults committed the whole sdkconfig, which is the build's as it is."""
    directory = build_directory(project, target)
    directory.mkdir(parents=True, exist_ok=True)
    committed = project / "sdkconfig"
    if committed.exists():
        shutil.copyfile(committed, directory / "sdkconfig")
        return
    (directory / "sdkconfig").unlink(missing_ok=True)


def build(project: Path, target: str, entries: list[Path], games: str, ccache: Path) -> str:
    configure(project, target)
    directory = build_directory(project, target)
    inside = Path("/project") / directory.relative_to(project)
    extra = ";".join(f"/project/extra/{snapshot_entry(entry)}" for entry in entries)
    result = docker(project, ccache, lbw_cache_options(), "idf.py", "-B", str(inside), f"-DIDF_TARGET={target}",
                    f"-DSDKCONFIG={inside / 'sdkconfig'}", "-DBACKEND=ESP32", f"-DEXTRA_CARTS={extra}",
                    f"-DESP_GAMES={games}", "build")
    # the container builds as root; the snapshot and the cache stay the user's
    docker(project, ccache, [], "chown", "-R", f"{_uid()}", "/project", "/ccache")
    if result.returncode != 0:
        errors = [line for line in result.stdout.splitlines() if re.search(r"error|FAILED|undefined", line)]
        raise SystemExit("esp_build: the build failed\n" + "\n".join(errors[:20]))
    found = re.search(r"CART_ABI = (0x[0-9a-f]+);", (directory / "esp-idf/esp/cart_vector.ld").read_text())
    return found.group(1)


def _uid() -> str:
    return subprocess.run(["id", "-u"], capture_output=True, text=True, check=True).stdout.strip() + ":" + \
        subprocess.run(["id", "-g"], capture_output=True, text=True, check=True).stdout.strip()


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--out", type=Path, required=True, help="the variant's directory, on disk rather than in /tmp")
    p.add_argument("--target", choices=TARGETS, default="esp32", help="the chip: esp32 (v2 board) or esp32s3 (v3)")
    p.add_argument("--ref", help="a commit to build instead of the working tree")
    p.add_argument("--patch", type=Path, help="a patch to apply to the snapshot")
    p.add_argument("--entry", action="append", required=True, type=Path,
                   help="a cart that starts a game, in a directory of the game's own")
    p.add_argument("--games", required=True, help="all, or the ids of the games to build carts for, comma-separated")
    p.add_argument("--ccache", type=Path, required=True, help="the compiler's cache directory, on disk")
    args = p.parse_args()
    check_games(args.entry)
    project = args.out.resolve() / "project"
    snapshot(project, args.ref, args.entry, args.patch)
    args.ccache.mkdir(parents=True, exist_ok=True)
    abi = build(project, args.target, args.entry, args.games, args.ccache.resolve())
    print(f"{args.out} ({args.target}): CART_ABI {abi}")


if __name__ == "__main__":
    sys.exit(main())
