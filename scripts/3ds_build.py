"""Builds the Nintendo 3DS console (BACKEND=THREEDS) and its carts in devkitPro's docker image, from a snapshot of
the working tree kept on disk, and lays out an SD card with them.

  3ds_build.py --out DIR [--ref COMMIT] [--patch FILE] [--carts CARTS --entry CART.p8...] [--sd SD [--games GAMES]
               [--catalogue URL]]

DIR/project is the snapshot and DIR/project/build the build, as scripts/esp_build.py makes them: the working tree as
it is, lua-but-worse's included, or with --ref the repository at COMMIT; FILE is a patch applied to the snapshot.
CARTS is a directory of .p8 carts, each --entry one that starts a game, built beside the repository's (EXTRA_CARTS).
The build gives DIR/project/build/picopico.3dsx, and a cart file for every cart in DIR/project/build/carts.

SD is a directory to copy onto the 3DS's SD card as it is: 3ds/picopico.3dsx for the Homebrew Launcher, and the
console's store in 3ds/picopico/carts holding GAMES (all, or the ids of the games separated by commas, as
scripts/install_game.py names them). URL, such as http://192.168.1.10:8008, is the catalogue the console downloads
games from (scripts/serve_carts.py --build DIR/project/build serves this build's), which the console can also be told
on its own keyboard.
"""
import argparse
import hashlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

from bbs_listing import LISTING_SUFFIX
from esp_build import EXCLUDES, _uid, export, lbw_cache_options
from install_game import game_carts, install_to_store
from serve_carts import LOADED_MAGIC, build_carts, build_games

REPO = Path(__file__).resolve().parent.parent
# devkitARM with libctru, and what the build's scripts read ELF files with
DOCKERFILE = """FROM devkitpro/devkitarm:20260610
RUN apt-get update && apt-get install -y --no-install-recommends python3-pyelftools && rm -rf /var/lib/apt/lists/*
"""
# the machine's own limits, so a build can't take it over
DOCKER_LIMITS = ["--memory=4g", "--cpus=4"]


def image() -> str:
    tag = "picopico-3ds:" + hashlib.sha256(DOCKERFILE.encode()).hexdigest()[:12]
    present = subprocess.run(["docker", "image", "inspect", tag], capture_output=True).returncode == 0
    if not present:
        subprocess.run(["docker", "build", "-t", tag, "-"], input=DOCKERFILE, text=True, check=True,
                       capture_output=True)
    return tag


def snapshot(project: Path, ref: str | None, carts: Path | None, patch: Path | None):
    project.mkdir(parents=True, exist_ok=True)
    if ref:
        export(project, ref)
    else:
        subprocess.run(["rsync", "-a", "--delete", *(f"--exclude={e}" for e in EXCLUDES), f"{REPO}/", f"{project}/"],
                       check=True)
    extra = project / "extra"
    extra.mkdir(exist_ok=True)
    # with what the BBS lists them by, which names their games (scripts/bbs_listing.py)
    for cart in [*carts.glob("*.p8"), *carts.glob(f"*{LISTING_SUFFIX}")] if carts else []:
        (extra / cart.name).write_bytes(cart.read_bytes())
    if patch:
        subprocess.run(["patch", "-p1", "--forward", "-d", str(project), "-i", str(patch.resolve())], check=True)


def build(project: Path, entries: list[str]) -> Path:
    extra = ";".join(f"/project/extra/{entry}" for entry in entries)
    script = ("cmake -S /project -B /project/build -DBACKEND=THREEDS -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/3DS.cmake"
              f" '-DEXTRA_CARTS={extra}' && make -C /project/build -j4 picopico_3dsx threeds_carts")
    result = subprocess.run(["docker", "run", "--rm", *DOCKER_LIMITS, "-u", _uid(), "-e", "HOME=/tmp",
                             "-e", "PYTHONDONTWRITEBYTECODE=1", "-v", f"{project}:/project", *lbw_cache_options(),
                             "-w", "/project", image(),
                             "bash", "-c", script], capture_output=True, text=True)
    if result.returncode != 0:
        # make's progress lines say nothing about what went wrong, and the scripts' own errors match no pattern
        lines = [line for line in (result.stdout + result.stderr).splitlines() if not re.match(r"\[ *\d+%\]|make", line)]
        raise SystemExit("3ds_build: the build failed\n" + "\n".join(lines[-30:]))
    return project / "build"


def lay_out_sd(sd: Path, build_dir: Path, games: str, catalogue: str | None):
    console = sd / "3ds" / "picopico"
    console.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(build_dir / "picopico.3dsx", sd / "3ds" / "picopico.3dsx")
    _, cart_dir = build_carts(build_dir)
    wanted = [carts[-1] for carts in build_games(cart_dir)] if games == "all" else games.split(",")
    for game in wanted:
        install_to_store(console / "carts", game, game_carts(build_dir, game, LOADED_MAGIC))
    if catalogue:
        (console / "catalogue.txt").write_text(catalogue.rstrip("/") + "\n")


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--out", type=Path, required=True, help="the build's directory, on disk rather than in /tmp")
    p.add_argument("--ref", help="a commit to build instead of the working tree")
    p.add_argument("--patch", type=Path, help="a patch to apply to the snapshot")
    p.add_argument("--carts", type=Path, help="a directory of .p8 carts to build too")
    p.add_argument("--entry", action="append", default=[], help="a cart in --carts that starts a game")
    p.add_argument("--sd", type=Path, help="a directory to lay out as the SD card")
    p.add_argument("--games", default="all", help="the games to put on the SD card: all, or ids separated by commas")
    p.add_argument("--catalogue", help="the catalogue's URL for the SD card, such as http://192.168.1.10:8008")
    args = p.parse_args()
    if args.entry and not args.carts:
        p.error("--entry needs --carts")
    for entry in args.entry:
        if not (args.carts / entry).is_file():
            raise SystemExit(f"3ds_build: {args.carts / entry} doesn't exist")
    project = args.out.resolve() / "project"
    snapshot(project, args.ref, args.carts, args.patch)
    build_dir = build(project, args.entry)
    print(f"{build_dir / 'picopico.3dsx'}: CART_ABI {(build_dir / 'carts' / 'abi').read_text().strip()}")
    if args.sd:
        lay_out_sd(args.sd, build_dir, args.games, args.catalogue)
        print(f"{args.sd}: copy its contents onto the SD card")


if __name__ == "__main__":
    sys.exit(main())
