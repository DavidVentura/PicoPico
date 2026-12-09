"""scripts/games.py: finding a game's parts next to its entry, and the games the compiler's names make, with the
ways a build's carts fail to make games. Also scripts/serve_carts.py listing those games as a catalogue."""
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import games  # noqa: E402
import serve_carts  # noqa: E402
from cart_file import LISTING  # noqa: E402
from to_c import cart_identifier  # noqa: E402
from games import Game, GamesError, Loads, cart_name_stem, select_games  # noqa: E402


def write_cart(directory: Path, name: str, lua: str) -> Path:
    path = directory / name
    path.write_text(f"pico-8 cartridge // http://www.pico-8.com\nversion 41\n__lua__\n{lua}\n")
    return path


def loads(*names: str, unknown: bool = False) -> Loads:
    return Loads(frozenset(name.encode() for name in names), unknown)


class Stems(unittest.TestCase):
    def test_as_handoff_c_has_them(self):
        for name in (b"#libryinth", b"libryinth.p8", b"libryinth.p8.png", b"libryinth-10.p8", b"#libryinth-10"):
            self.assertEqual(cart_name_stem(name), b"libryinth")
        self.assertEqual(cart_name_stem(b"libryinth_2-7.p8"), b"libryinth_2")
        self.assertEqual(cart_name_stem(b"a-1-2.p8"), b"a-1")
        # a version needs digits after its dash, and a name before it
        self.assertEqual(cart_name_stem(b"loop-.p8"), b"loop-")
        self.assertEqual(cart_name_stem(b"42.p8"), b"42")


class Identifiers(unittest.TestCase):
    def test_a_cart_is_known_by_its_bbs_id_wherever_its_file_is(self):
        self.assertEqual(cart_identifier(Path("/somewhere/libryinth-10.p8")), "libryinth")
        self.assertEqual(cart_identifier(Path("carts/libryinth_2-7.p8.png")), "libryinth_2")
        self.assertEqual(cart_identifier(Path("carts/hello-world.p8")), "hello_world")
        with self.assertRaises(ValueError):
            cart_identifier(Path("carts/a_name_longer_than_thirty_one_chars.p8"))


class Selection(unittest.TestCase):
    ENTRIES = [Path("carts/celeste.p8"), Path("extra/libryinth-10.p8"), Path("extra/mot_airpico-1.p8")]

    def test_all_keeps_every_entry(self):
        self.assertEqual(select_games(self.ENTRIES, "all"), self.ENTRIES)

    def test_games_are_named_by_their_ids(self):
        self.assertEqual(select_games(self.ENTRIES, "mot_airpico,libryinth"),
                         [Path("extra/mot_airpico-1.p8"), Path("extra/libryinth-10.p8")])

    def test_a_game_with_no_entry_is_an_error(self):
        with self.assertRaises(GamesError):
            select_games(self.ENTRIES, "celeste,terranova")


class Scan(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.dir = Path(self.temporary.name)

    def tearDown(self):
        self.temporary.cleanup()

    def test_parts_found_transitively_and_cycles_end(self):
        # libryinth's shape: the entry loads two carts, each loads the entry back, and the third loads the second
        entry = write_cart(self.dir, "lab-10.p8", 'a="#lab_2" b="#lab_3" load(a) load(b)')
        second = write_cart(self.dir, "lab_2-7.p8", 'load("#lab")')
        third = write_cart(self.dir, "lab_3-2.p8", 'load("#lab") x="lab_2.p8"')
        write_cart(self.dir, "unrelated.p8", "")
        [game] = games.scan([entry])
        self.assertEqual(game.entry, entry)
        self.assertEqual(set(game.parts), {second, third})

    def test_only_names_that_look_like_carts(self):
        # "lab_2" names a cart file, but carts write their names as "#lab_2" or "lab_2.p8"; comments aren't code
        entry = write_cart(self.dir, "lab.p8", 'print("lab_2") -- load("#lab_3")')
        write_cart(self.dir, "lab_2.p8", "")
        write_cart(self.dir, "lab_3.p8", "")
        self.assertEqual(games.scan([entry]), [Game(entry, ())])

    def test_names_finding_nothing_or_several_add_nothing(self):
        entry = write_cart(self.dir, "lab.p8", 'load("#missing") load("#twice")')
        write_cart(self.dir, "twice-1.p8", "")
        write_cart(self.dir, "twice-2.p8", "")
        self.assertEqual(games.scan([entry]), [Game(entry, ())])

    def test_two_versions_of_a_cart_clash(self):
        entry = write_cart(self.dir, "lab-10.p8", "")
        other = self.dir / "other"
        other.mkdir()
        older = write_cart(other, "lab-9.p8", "")
        with self.assertRaises(GamesError):
            games.carts_to_build([entry, older], games.scan([entry, older]))

    def test_each_cart_built_once(self):
        first = write_cart(self.dir, "one.p8", 'load("#shared")')
        second = write_cart(self.dir, "two.p8", 'load("#shared") load("one.p8")')
        shared = write_cart(self.dir, "shared.p8", "")
        self.assertEqual(games.carts_to_build([first, second], games.scan([first, second])), [first, second, shared])


class Manifest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        # a directory named carts gives ids without it, as the repository's carts/ does
        self.dir = Path(self.temporary.name) / "carts"
        self.dir.mkdir()

    def tearDown(self):
        self.temporary.cleanup()

    def manifest(self, entries: list[Path], found: dict[Path, Loads], built: list[Path] | None = None) -> list[Game]:
        return games.manifest(entries, built if built is not None else list(found), lambda cart: found[cart])

    def test_cycle(self):
        entry = write_cart(self.dir, "lab-10.p8", "")
        second = write_cart(self.dir, "lab_2-7.p8", "")
        third = write_cart(self.dir, "lab_3-2.p8", "")
        found = {entry: loads("#lab", "#lab_2", "#lab_3"), second: loads("#lab"), third: loads("#lab", "#lab_2")}
        [game] = self.manifest([entry], found)
        self.assertEqual(game, Game(entry, (second, third)))
        self.assertEqual(games.games_txt([game]), "lab lab lab_2 lab_3\n")

    def test_single_cart_game(self):
        entry = write_cart(self.dir, "solo.p8", "")
        self.assertEqual(games.games_txt(self.manifest([entry], {entry: loads()})), "solo solo\n")

    def test_built_but_not_loaded_is_left_out(self):
        # the scan's guess, a string that was never given to load()
        entry = write_cart(self.dir, "lab.p8", "")
        guessed = write_cart(self.dir, "lab_2.p8", "")
        self.assertEqual(self.manifest([entry], {entry: loads(), guessed: loads()}), [Game(entry, ())])

    def test_missing_part(self):
        entry = write_cart(self.dir, "lab.p8", "")
        with self.assertRaisesRegex(GamesError, "loads '#lab_2', but .* has no cart by that name"):
            self.manifest([entry], {entry: loads("#lab_2")})

    def test_part_not_built(self):
        entry = write_cart(self.dir, "lab.p8", "")
        write_cart(self.dir, "lab_2.p8", "")
        with self.assertRaisesRegex(GamesError, "the build doesn't have it; configure again"):
            self.manifest([entry], {entry: loads("lab_2")}, built=[entry])

    def test_ambiguous_name(self):
        entry = write_cart(self.dir, "lab.p8", "")
        write_cart(self.dir, "lab_2-1.p8", "")
        write_cart(self.dir, "lab_2-2.p8", "")
        with self.assertRaisesRegex(GamesError, "names several carts .*: lab_2-1.p8, lab_2-2.p8"):
            self.manifest([entry], {entry: loads("#lab_2")})

    def test_unknown_names(self):
        entry = write_cart(self.dir, "lab.p8", "")
        part = write_cart(self.dir, "lab_2.p8", "")
        with self.assertRaisesRegex(GamesError, "lab_2.p8: load\\(\\) or reload\\(\\) is given a cart name that isn't"):
            self.manifest([entry], {entry: loads("#lab_2"), part: loads(unknown=True)})

    def test_part_of_two_games(self):
        first = write_cart(self.dir, "one.p8", "")
        second = write_cart(self.dir, "two.p8", "")
        shared = write_cart(self.dir, "shared.p8", "")
        found = {first: loads("#shared"), second: loads("#shared"), shared: loads()}
        with self.assertRaisesRegex(GamesError, "shared.p8 is a part of both .*one.p8's game and .*two.p8's"):
            self.manifest([first, second], found)

    def test_entry_loaded_by_another(self):
        menu = write_cart(self.dir, "menu.p8", "")
        duel = write_cart(self.dir, "duel.p8", "")
        with self.assertRaisesRegex(GamesError, "duel.p8 is listed as a game, but .*menu.p8's game loads it too"):
            self.manifest([menu, duel], {menu: loads("#duel"), duel: loads()})

    def test_every_problem_at_once(self):
        entry = write_cart(self.dir, "lab.p8", "")
        with self.assertRaises(GamesError) as raised:
            self.manifest([entry], {entry: loads("#a", "#b", unknown=True)})
        self.assertEqual(len(str(raised.exception).splitlines()), 3)

    def test_loads_files_round_trip(self):
        names = frozenset({b"#lab", b"odd\xff.p8"})
        path = self.dir / "lab.loads"
        path.write_text(games.loads_json(names, True))
        self.assertEqual(games.read_loads(path), Loads(names, True))


class Catalogue(unittest.TestCase):
    """serve_carts.py's pages: a game, its size, and its carts in the order they install."""

    def test_game_entry(self):
        part = struct.pack("<8I", serve_carts.LOADED_MAGIC, 1, 0, 40, 40, 0, 0, 0) + bytes(LISTING.size + 40)
        entry = struct.pack("<8I", serve_carts.LOADED_MAGIC, 1, 0, 20, 20, 0, 0, 0) + bytes(LISTING.size + 20)
        files = {"lab_2_p8.cart": part, "lab_p8.cart": entry}
        shown = serve_carts.Listed(b"lab", b"mOT", b"1.2")
        listed = serve_carts.game_entry(shown, ["lab_2_p8", "lab_p8"], files, b"")
        game_id, name, author, version, size, cover_len, count = struct.unpack_from("<32s32s32s32sIHB", listed)
        self.assertEqual((game_id.rstrip(b"\0"), name.rstrip(b"\0"), author.rstrip(b"\0"), version.rstrip(b"\0"), size,
                          cover_len, count), (b"lab_p8", b"lab", b"mOT", b"1.2", len(part) + len(entry), 0, 2))
        at = struct.calcsize("<32s32s32s32sIHB")
        carts = [struct.unpack_from("<32sIII", listed, at + i * 44) for i in range(count)]
        self.assertEqual([(c[0].rstrip(b"\0"), c[1], c[2], c[3]) for c in carts],
                         [(b"lab_2_p8", len(part), 40, zlib.crc32(part)), (b"lab_p8", len(entry), 20, zlib.crc32(entry))])
        self.assertEqual(len(listed), at + 2 * 44)

    def test_build_games_put_the_entry_last(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "games.txt").write_text("lab_p8 lab_p8 lab_2_p8 lab_3_p8\nsolo_p8 solo_p8\n")
            self.assertEqual(serve_carts.build_games(directory), [["lab_2_p8", "lab_3_p8", "lab_p8"], ["solo_p8"]])


if __name__ == "__main__":
    unittest.main()
