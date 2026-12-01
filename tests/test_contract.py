import os
import unittest

from contract import assignments, read_modules, read_registry


class RegistryTest(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("TS2_TEST_APWORLD"), "requires --apworld")
    def test_location_base_changes_package_checksum(self):
        modules, world = read_modules(os.environ["TS2_TEST_APWORLD"])
        read_registry(modules, world)
        assignments(modules["locations"])["LOC_BASE"].right.value += 1
        with self.assertRaisesRegex(ValueError, "^DataPackage checksum:"):
            read_registry(modules, world)


if __name__ == "__main__":
    unittest.main()
