import ast
import json
import os
import unittest

from contract import (HERE, REQUIRED, assignments, check_options, check_packets, check_slot_data, read_modules, read_options,
                      read_registry)


class RegistryTest(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("TS2_TEST_APWORLD"), "requires --apworld")
    def test_location_base_changes_package_checksum(self):
        modules, world, _ = read_modules(os.environ["TS2_TEST_APWORLD"])
        read_registry(modules, world)
        assignments(modules["locations"])["LOC_BASE"].right.value += 1
        with self.assertRaisesRegex(ValueError, "^DataPackage checksum:"):
            read_registry(modules, world)


class SlotDataTest(unittest.TestCase):
    def test_archive_must_write_what_the_client_reads(self):
        skips = {"option_off": 0, "option_insane": 3}
        check_options({"skips": skips}, REQUIRED)
        with self.assertRaisesRegex(ValueError, "client requires: missing \\['coinsanity'\\]"):
            check_options({"skips": skips}, REQUIRED - {"coinsanity"})
        with self.assertRaisesRegex(ValueError, "quick_loads: the option allows \\[0, 1\\], the client accepts 1 to 1"):
            check_options({"quick_loads": {"option_false": 0, "option_true": 1}}, REQUIRED)
        above, below, unknown_class = {**skips, "option_absurd": 4}, {**skips, "option_none": -1}, {}
        for spec in (above, below, unknown_class):
            with self.subTest(spec=spec), self.assertRaisesRegex(ValueError, "skips: .* the client accepts 0 to 3"):
                check_options({"skips": spec}, REQUIRED)

    def test_literal_in_slot_data_must_lie_in_the_client_range(self):
        options = ast.parse("class ToyStory2Options(PerGameCommonOptions):\n    skips: Skips\n")
        world = """class ToyStory2World:
    def fill_slot_data(self):
        return {"on_screen_item_feed": %s, **{f"{c.key}_{suffix}": 0 for c in CATEGORIES for suffix in ("missions",)}}
"""
        read_options(options, ast.parse(world % "3").body[0])
        for feed in ("4", "2", "True"):
            with self.subTest(feed=feed), self.assertRaisesRegex(ValueError, f"on_screen_item_feed: the archive writes {feed}"):
                read_options(options, ast.parse(world % feed).body[0])

    def test_feed_mode_and_omitted_soul_names(self):
        items = {"Soul of Hamm", "Soul of Rex"}
        current = {"on_screen_item_feed": 3, "omit_souls": ["Hamm", "Rex"]}
        check_slot_data(current, set(current), items)
        with self.assertRaisesRegex(ValueError, "slot_data keys: missing \\['world_version'\\]; unexpected \\['omit_souls'\\]"):
            check_slot_data(current, {"on_screen_item_feed", "world_version"}, items)
        for changes in ({"on_screen_item_feed": 4}, {"on_screen_item_feed": 3.0}, {"omit_souls": "Hamm"},
                        {"omit_souls": ["Soul of Hamm"]}, {"omit_souls": ["Rex", "Hamm"]}, {"omit_souls": ["Rex", "Rex"]}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                check_slot_data(current | changes, set(current), items)

    def test_omitted_souls_in_full_receipt_history(self):
        sd = json.loads((HERE / "fixtures/slot-data.json").read_bytes())["solo"]
        sd.update(npc_souls=1, omit_souls=["Hamm", "Rex"])
        connected = {"cmd": "Connected", "slot_data": sd, "missing_locations": [], "checked_locations": []}
        package = {"item_name_to_id": {"Soul of Hamm": 1, "Soul of Rex": 2}, "location_name_to_id": {}}
        hamm = {"item": 1, "location": -2, "player": 0, "flags": 0}
        rex = {**hamm, "item": 2}
        full = {"cmd": "ReceivedItems", "index": 0, "items": [rex, hamm, hamm]}
        missing = {**full, "items": [rex, {**hamm, "location": -1}, {**hamm, "player": 2}]}

        def check(*packets):
            check_packets(packets, set(sd), package, {None: set()}, {})

        check(connected)
        check(connected, full, {**missing, "index": 3})
        with self.assertRaisesRegex(ValueError, "Hamm"):
            check(connected, full, connected, missing)
        foreign = {"cmd": "Connected", "slot": 2, "slot_info": {"2": {"game": "ChecksFinder"}}, "slot_data": {}}
        check(connected, foreign, missing)


if __name__ == "__main__":
    unittest.main()
