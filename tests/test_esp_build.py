"""scripts/esp_build.py: a snapshot reused for another commit leaves the build what changed newer than its objects."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import esp_build  # noqa: E402

# well before any build, as git archive dates a file by its commit
COMMITTED = 1_000_000_000


def git(repo: Path, *args: str) -> str:
    environment = {**os.environ, "GIT_AUTHOR_DATE": f"@{COMMITTED}", "GIT_COMMITTER_DATE": f"@{COMMITTED}",
                   "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t",
                   "GIT_COMMITTER_EMAIL": "t@t"}
    return subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True, check=True,
                          env=environment).stdout.strip()


def commit(repo: Path, files: dict[str, str]) -> str:
    for name, content in files.items():
        (repo / name).write_text(content)
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", "c")
    return git(repo, "rev-parse", "HEAD")


class Snapshot(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        root = Path(self.directory.name)
        self.repo = root / "repo"
        lbw = self.repo / "lua-but-worse"
        lbw.mkdir(parents=True)
        git(lbw, "init", "-q")
        self.lbw_commits = [commit(lbw, {"rt.c": "rt 1"}), commit(lbw, {"rt.c": "rt 2"})]
        git(self.repo, "init", "-q")
        self.commits = []
        for lbw_commit, engine in zip(self.lbw_commits, ["engine 1", "engine 2"]):
            git(self.repo, "update-index", "--add", "--cacheinfo", f"160000,{lbw_commit},lua-but-worse")
            (self.repo / "engine.c").write_text(engine)
            (self.repo / "same.c").write_text("same")
            git(self.repo, "add", "engine.c", "same.c")
            git(self.repo, "commit", "-q", "-m", "c")
            self.commits.append(git(self.repo, "rev-parse", "HEAD"))
        self.project = root / "out" / "project"
        self.original_repo = esp_build.REPO
        esp_build.REPO = self.repo

    def tearDown(self):
        esp_build.REPO = self.original_repo
        self.directory.cleanup()

    def build(self) -> Path:
        """An object built now from the snapshot, as the build directory keeps it."""
        directory = self.project / "build" / "esp32"
        directory.mkdir(parents=True, exist_ok=True)
        built = directory / "built.o"
        built.write_text("")
        return built

    def test_files_another_commit_changes_are_newer_than_the_objects(self):
        esp_build.snapshot(self.project, self.commits[0], [], None)
        built = self.build()
        esp_build.snapshot(self.project, self.commits[1], [], None)
        self.assertEqual((self.project / "engine.c").read_text(), "engine 2")
        self.assertEqual((self.project / "lua-but-worse" / "rt.c").read_text(), "rt 2")
        for changed in ["engine.c", "lua-but-worse/rt.c"]:
            self.assertGreaterEqual((self.project / changed).stat().st_mtime, built.stat().st_mtime, changed)

    def test_files_another_commit_keeps_keep_their_time(self):
        esp_build.snapshot(self.project, self.commits[0], [], None)
        kept = self.project / "same.c"
        os.utime(kept, (COMMITTED, COMMITTED))
        built = self.build()
        esp_build.snapshot(self.project, self.commits[1], [], None)
        self.assertEqual(kept.stat().st_mtime, COMMITTED)
        self.assertTrue(built.exists())

    def test_a_patch_left_out_is_undone_and_newer_than_the_objects(self):
        patch = Path(self.directory.name) / "change.patch"
        patch.write_text("--- a/same.c\n+++ b/same.c\n@@ -1 +1 @@\n-same\n\\ No newline at end of file\n"
                         "+patched\n\\ No newline at end of file\n")
        esp_build.snapshot(self.project, self.commits[1], [], patch)
        self.assertEqual((self.project / "same.c").read_text(), "patched")
        built = self.build()
        esp_build.snapshot(self.project, self.commits[1], [], None)
        self.assertEqual((self.project / "same.c").read_text(), "same")
        self.assertGreaterEqual((self.project / "same.c").stat().st_mtime, built.stat().st_mtime)

    def test_files_no_longer_in_the_commit_go(self):
        esp_build.snapshot(self.project, self.commits[1], [], None)
        (self.project / "stray.c").write_text("")
        esp_build.snapshot(self.project, self.commits[1], [], None)
        self.assertFalse((self.project / "stray.c").exists())


class Games(unittest.TestCase):
    """The games built in, each its own directory's carts, as scripts/games.py finds a game's parts only there."""

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def game(self, path: str, *carts: str) -> Path:
        directory = self.root / path
        directory.mkdir(parents=True)
        for cart in carts:
            (directory / cart).write_text(cart)
        return directory / carts[0]

    def test_each_game_s_directory_goes_in_under_its_name(self):
        lab = self.game("games/lab", "lab-10.p8", "lab_2-7.p8", "lab-10.bbs.json", "notes.txt")
        solo = self.game("elsewhere/solo", "solo.p8")
        esp_build.check_games([lab, solo])
        extra = self.root / "extra"
        esp_build.copy_games(extra, [lab, solo])
        self.assertEqual(sorted(str(p.relative_to(extra)) for p in extra.rglob("*") if p.is_file()),
                         ["lab/lab-10.bbs.json", "lab/lab-10.p8", "lab/lab_2-7.p8", "solo/solo.p8"])
        self.assertEqual([esp_build.snapshot_entry(lab), esp_build.snapshot_entry(solo)], ["lab/lab-10.p8", "solo/solo.p8"])

    def test_two_games_directories_of_one_name_can_t_both_go_in(self):
        first = self.game("one/lab", "lab.p8")
        second = self.game("two/lab", "lab_2.p8")
        with self.assertRaisesRegex(SystemExit, "games' directories of one name"):
            esp_build.check_games([first, second])

    def test_an_entry_that_isn_t_there(self):
        with self.assertRaisesRegex(SystemExit, "doesn't exist"):
            esp_build.check_games([self.root / "lab" / "lab.p8"])


if __name__ == "__main__":
    unittest.main()
