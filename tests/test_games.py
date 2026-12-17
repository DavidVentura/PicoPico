"""scripts/games.py: the carts a game's directory gives a build, and the games the compiler's names make, with the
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
        self.assertEqual(cart_identifier(Path("carts/libryinth/libryinth_2-7.p8.png")), "libryinth_2")
        self.assertEqual(cart_identifier(Path("carts/hello-world/hello-world.p8")), "hello_world")
        with self.assertRaises(ValueError):
            cart_identifier(Path("carts/a_name_longer_than_thirty_one_chars.p8"))


class Selection(unittest.TestCase):
    ENTRIES = [Path("carts/celeste/celeste.p8"), Path("extra/libryinth-10.p8"), Path("extra/mot_airpico-1.p8")]

    def test_all_keeps_every_entry(self):
        self.assertEqual(select_games(self.ENTRIES, "all"), self.ENTRIES)

    def test_games_are_named_by_their_ids(self):
        self.assertEqual(select_games(self.ENTRIES, "mot_airpico,libryinth"),
                         [Path("extra/mot_airpico-1.p8"), Path("extra/libryinth-10.p8")])

    def test_a_game_with_no_entry_is_an_error(self):
        with self.assertRaises(GamesError):
            select_games(self.ENTRIES, "celeste,terranova")


class Plan(unittest.TestCase):
    """What configure builds, before the compiler has found any cart's names."""

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.dir = Path(self.temporary.name)

    def tearDown(self):
        self.temporary.cleanup()

    def game_dir(self, name: str) -> Path:
        directory = self.dir / name
        directory.mkdir()
        return directory

    def test_every_cart_of_the_game_s_directory_whatever_its_code_says(self):
        # pico_backrooms' shape: a launcher puts its levels' names together, which no string in it spells out, and
        # it's the compiler that finds them; the plan can't depend on what a cart's code says, or configuring again
        # after the compile could give another plan
        rooms = self.game_dir("rooms")
        entry = write_cart(rooms, "rooms.p8", 'load("#"..chr(112).."ool")')
        pool = write_cart(rooms, "pool-1.p8", "")
        notes = write_cart(rooms, "notes.p8", "")
        (rooms / "rooms.bbs.json").write_text("{}")
        self.assertEqual(games.carts_to_build([entry]), [entry, notes, pool])

    def test_other_directories_carts_are_left_out(self):
        # exterra's shape: its part's names can be any global's, such as map, but the corpus's map.p8 is no part
        entry = write_cart(self.game_dir("exterra"), "exterra-1.p8", 'load("map")')
        write_cart(self.dir, "map.p8", "")
        self.assertEqual(games.carts_to_build([entry]), [entry])

    def test_the_listed_carts_first_and_each_cart_once(self):
        lab = self.game_dir("lab")
        second = write_cart(lab, "lab_2-7.p8", "")
        entry = write_cart(lab, "lab-10.p8", "")
        solo = write_cart(self.game_dir("solo"), "solo.p8", "")
        self.assertEqual(games.carts_to_build([solo, entry, second]), [solo, entry, second])

    def test_two_versions_of_a_cart_clash(self):
        entry = write_cart(self.game_dir("lab"), "lab-10.p8", "")
        older = write_cart(self.game_dir("other"), "lab-9.p8", "")
        with self.assertRaisesRegex(GamesError, "carts that would share an id"):
            games.carts_to_build([entry, older])

    def test_two_versions_in_one_game_s_directory_clash(self):
        lab = self.game_dir("lab")
        entry = write_cart(lab, "lab-10.p8", "")
        write_cart(lab, "lab_2-6.p8", "")
        write_cart(lab, "lab_2-7.p8", "")
        with self.assertRaisesRegex(GamesError, "lab_2: .*lab_2-6.p8, .*lab_2-7.p8"):
            games.carts_to_build([entry])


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
        # a cart of the game's directory that no call can load
        entry = write_cart(self.dir, "lab.p8", "")
        guessed = write_cart(self.dir, "lab_2.p8", "")
        self.assertEqual(self.manifest([entry], {entry: loads(), guessed: loads()}), [Game(entry, ())])

    def test_names_finding_no_cart_add_nothing(self):
        # poolrooms' shape: of the names it tries one after another only one finds the cart, as load() of a file
        # that isn't there gives false and the cart goes on to the next
        entry = write_cart(self.dir, "pool.p8", "")
        journal = write_cart(self.dir, "journal-1.p8", "")
        found = {entry: loads("journal.p8", "journal.png", "#journal", "level.p8"), journal: loads()}
        self.assertEqual(self.manifest([entry], found), [Game(entry, (journal,))])

    def test_one_configure_builds_every_part_the_compiler_finds(self):
        # exterra's shape: its part's load(cartname) can be given any global's name, map and cartdata among them,
        # which find no cart in the game's directory, while the corpus's flat directory holds carts of those names
        game = self.dir / "exterra"
        game.mkdir()
        entry = write_cart(game, "exterra-1.p8", "")
        stage = write_cart(game, "exterra_stage-1.p8", "")
        write_cart(self.dir, "map.p8", "")
        write_cart(self.dir, "cartdata.p8", "")
        found = {entry: loads("#exterra_stage"), stage: loads("map", "cartdata", "exterra", "#exterra_stage")}
        built = games.carts_to_build([entry])
        self.assertEqual(self.manifest([entry], found, built), [Game(entry, (stage,))])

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

    def test_names_the_compiler_can_t_tell_add_nothing(self):
        # crowded_dungeon_crawler's shape: a command interpreter calls reload with what its strings give
        entry = write_cart(self.dir, "lab.p8", "")
        part = write_cart(self.dir, "lab_2.p8", "")
        found = {entry: loads("#lab_2"), part: loads("f", "|", unknown=True)}
        self.assertEqual(self.manifest([entry], found), [Game(entry, (part,))])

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
        write_cart(self.dir, "a-1.p8", "")
        write_cart(self.dir, "a-2.p8", "")
        write_cart(self.dir, "b.p8", "")
        write_cart(self.dir, "c.p8", "")
        with self.assertRaises(GamesError) as raised:
            self.manifest([entry], {entry: loads("#a", "#b", "#c")}, built=[entry])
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
