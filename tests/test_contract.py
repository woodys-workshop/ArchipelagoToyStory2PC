import json
import os
import unittest

from contract import HERE, assignments, check_packets, check_slot_data, read_modules, read_options, read_registry


class RegistryTest(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("TS2_TEST_APWORLD"), "requires --apworld")
    def test_location_base_changes_package_checksum(self):
        modules, world, _ = read_modules(os.environ["TS2_TEST_APWORLD"])
        read_registry(modules, world)
        assignments(modules["locations"])["LOC_BASE"].right.value += 1
        with self.assertRaisesRegex(ValueError, "^DataPackage checksum:"):
            read_registry(modules, world)

    @unittest.skipUnless(os.environ.get("TS2_TEST_APWORLD"), "requires --apworld")
    def test_option_schema_must_match_manifest_version(self):
        modules, world, version = read_modules(os.environ["TS2_TEST_APWORLD"])
        if version not in ("4.0.0", "4.0.1", "4.0.2"):
            self.skipTest("requires Toy Story 2 4.0.0, 4.0.1 or 4.0.2")
        other_version = "4.0.0" if version == "4.0.1" else "4.0.1"
        with self.assertRaisesRegex(ValueError, "omit_souls option|declared YAML options"):
            read_options(modules["options"], world, other_version)


class SlotDataTest(unittest.TestCase):
    def test_feed_mode_and_omitted_soul_names(self):
        items = {"Soul of Hamm", "Soul of Rex"}
        legacy = {"on_screen_item_feed": 0}
        check_slot_data(legacy, set(legacy), items)
        current = {"on_screen_item_feed": 3, "omit_souls": ["Hamm", "Rex"]}
        check_slot_data(current, set(current), items)
        for changes in ({"on_screen_item_feed": 0}, {"on_screen_item_feed": 3.0}, {"omit_souls": "Hamm"},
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
