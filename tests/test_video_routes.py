from importlib import import_module
from io import BytesIO
from pathlib import Path
import sys
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
converter = import_module("convert-routes")


def declaration(name, fields):
    return f"class {name}(NamedTuple):\n" + "".join(f"    {field}: str\n" for field in fields.split())


class VideoRoutesTest(unittest.TestCase):
    def test_fields_read_by_position_must_keep_their_order(self):
        with ZipFile(BytesIO(), "w") as world:
            fields = "name level option idx addr group kind area logic hard easy insane misc souls"
            world.writestr("toystory2/logic_data.py", declaration("Loc", fields))
            with self.assertRaisesRegex(ValueError, f"logic_data.Loc has the fields {fields}"):
                converter.header(world)

    def header(self, rex_souls="Soul of Rex and Soul of Lock"):
        with ZipFile(BytesIO(), "w") as world:
            loc = declaration("Loc", "name level option idx addr group kind area logic easy hard insane misc souls")
            world.writestr("toystory2/logic_data.py", loc + '''ALL_LOCATIONS: list = [
    Loc("Prize", "Barn", "Base AP", 0, None, "", "", "", "Jump", "", "Grab", "", "", "Soul of Chick"),
    Loc("Prize alias", "Barn", "Base AP", 0, None, "", "", "", "", "", "", "", ""),
    Loc("Unmapped", "Barn", "Base AP", 0, None, "", "", "", "", "", "", "", ""),
]''')
            rex_spot = declaration("RexSpot", "n area logic easy hard insane souls")
            world.writestr("toystory2/rex_spots.py", rex_spot + f'''REX_SPOTS: dict = {{"Barn": [
    RexSpot(1, "Aisle", "Walk", "Push", "Jump", "Spin", "{rex_souls}"),
    RexSpot(2, "Aisle", "(always)", "", "", ""),
]}}''')
            race_spot = declaration("RaceSpot", "spot label logic easy hard insane souls")
            world.writestr("toystory2/race_spots.py", race_spot + '''RACE_SPOTS: dict = {"Barn": [
    RaceSpot("mt", "Hen's Spot", "Run", "", "Hop", "", "Soul of Rex"),
    RaceSpot("rex1", "Rex Hiding Spot 1 (Aisle)", "Run", "", "", ""),
]}''')
            world.writestr("toystory2/souls.py", '''SOUL_PREFIX = "Soul of "
GROUP_OPTION = {NPC: "npc_souls", TOY: "missing_toy_souls", LOCK: "lock_souls"}
SOULS: list = [Soul("Chick", TOY), Soul("Lock", LOCK), Soul("Rex", NPC)]''')
            world.writestr("toystory2/sheet_names.py", '''SHEET_NAME: dict = {
    "Prize": 'Shared "🚀"', "Prize alias": 'Shared "🚀"',
    "Barn - Talk to Rex - Hiding Spot 2": "Sheet override",
}''')
            world.writestr("toystory2/skip_videos.py", '''SHEET_CSV: dict = {
    "Hard": "https://s/h", "Easy": "https://s/e", "Insane": "https://s/i", "Base": "https://s/b",
}''')
            return converter.header(world)

    def test_an_npc_soul_comes_first(self):
        with self.assertRaisesRegex(ValueError, "Expected the soul of an NPC first in: Soul of Lock and Soul of Rex"):
            self.header("Soul of Lock and Soul of Rex")

    def test_lookup_names_and_tier_order(self):
        self.assertEqual(self.header().split("\n", 1)[1], r'''constexpr VideoRoute video_routes[] = {
    {"Prize", "Shared \"🚀\"", "Barn", "", {"Jump", "", "Grab", ""}, {{"Soul of Chick", "missing_toy_souls"}}},
    {"Prize alias", "Shared \"🚀\"", "Barn", "", {"", "", "", ""}, {}},
    {"Unmapped", "Unmapped", "Barn", "", {"", "", "", ""}, {}},
    {"Barn - Talk to Rex - Hiding Spot 1", "Talk to Rex - Barn - Hiding Spot 1", "Barn", "Aisle", {"Walk", "Push", "Jump", "Spin"}, {{"Soul of Rex", "npc_souls"}, {"Soul of Lock", "lock_souls"}}},
    {"Barn - Talk to Rex - Hiding Spot 2", "Sheet override", "Barn", "Aisle", {"(always)", "", "", ""}, {}},
    {"Barn - Race Token - mt", "Race Token - Barn - Hen's Spot", "Barn", "Hen's Spot", {"Run", "", "Hop", ""}, {{"Soul of Rex", "npc_souls"}}},
    {"Barn - Race Token - rex1", "Race Token - Barn - Rex Hiding Spot 1", "Barn", "Rex Hiding Spot 1", {"Run", "", "", ""}, {}},
};
constexpr const char* video_sheet_urls[] = {"https://s/b", "https://s/e", "https://s/h", "https://s/i"};
''')


if __name__ == "__main__":
    unittest.main()
