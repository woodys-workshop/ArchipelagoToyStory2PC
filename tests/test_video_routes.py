from importlib import import_module
from io import BytesIO
import os
from pathlib import Path
import sys
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from apworld import open_apworld
converter = import_module("convert-routes")


class VideoRoutesTest(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("TS2_TEST_APWORLD"), "requires --apworld")
    def test_toy_barn_checkout_base_routes(self):
        with open_apworld(os.environ["TS2_TEST_APWORLD"]) as (world, version):
            if version not in ("4.0.0", "4.0.1", "4.0.2"):
                self.skipTest("requires Toy Story 2 4.0.0, 4.0.1 or 4.0.2")
            rules = {key: tiers[0] for key, _, level, _, tiers, _ in converter.routes(world) if level == "Al's Toy Barn"}
        alternate = " or (Double Jump and Pole Vault and Rope Sliding)"
        if version == "4.0.0":
            alternate += " or (Ledge Grab and Pole Vault and Rope Sliding)"
        gumball = "(Stomp and Double Jump and Rocket Boots)" + alternate
        hay_bale = "(Stomp and Double Jump and Rocket Boots and Pole Vault)" + alternate
        self.assertEqual(rules["Al's Toy Barn - Battery - Gumball Machine"], gumball)
        for site, count, rule in (("SE Gumball Machines", 3, gumball), ("Hay Bale Ride", 5, hay_bale)):
            for i in range(1, count + 1):
                key = f"Al's Toy Barn - Coin - Checkout - {site} #{i}"
                self.assertEqual(rules[key], rule, key)

    def test_lookup_names_and_tier_order(self):
        with ZipFile(BytesIO(), "w") as world:
            world.writestr("toystory2/logic_data.py", '''ALL_LOCATIONS: list = [
    Loc("Prize", "Barn", "Base AP", 0, None, "", "", "", "Jump", "", "Grab", "", "", "Soul of Chick"),
    Loc("Prize alias", "Barn", "Base AP", 0, None, "", "", "", "", "", "", "", ""),
    Loc("Unmapped", "Barn", "Base AP", 0, None, "", "", "", "", "", "", "", ""),
]''')
            world.writestr("toystory2/rex_spots.py", '''REX_SPOTS: dict = {"Barn": [
    RexSpot(1, "Aisle", "Walk", "Push", "Jump", "Spin", "Soul of Rex and Soul of Lock"),
    RexSpot(2, "Aisle", "(always)", "", "", ""),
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
            text = converter.header(world)

        self.assertEqual(text.split("\n", 1)[1], r'''constexpr VideoRoute video_routes[] = {
    {"Prize", "Shared \"🚀\"", "Barn", "", {"Jump", "", "Grab", ""}, {{"Soul of Chick", "missing_toy_souls"}}},
    {"Prize alias", "Shared \"🚀\"", "Barn", "", {"", "", "", ""}, {}},
    {"Unmapped", "Unmapped", "Barn", "", {"", "", "", ""}, {}},
    {"Barn - Talk to Rex - Hiding Spot 1", "Talk to Rex - Barn - Hiding Spot 1", "Barn", "Aisle", {"Walk", "Push", "Jump", "Spin"}, {{"Soul of Rex", "npc_souls"}, {"Soul of Lock", "lock_souls"}}},
    {"Barn - Talk to Rex - Hiding Spot 2", "Sheet override", "Barn", "Aisle", {"(always)", "", "", ""}, {}},
};
constexpr const char* video_sheet_urls[] = {"https://s/b", "https://s/e", "https://s/h", "https://s/i"};
''')


if __name__ == "__main__":
    unittest.main()
