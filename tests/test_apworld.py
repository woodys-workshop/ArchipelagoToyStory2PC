import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import BadZipFile, ZIP_DEFLATED, ZIP_STORED, ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from apworld import open_apworld

MANIFEST = "toystory2/archipelago.json"


class LocalApworldTest(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "local.apworld"

    def test_reads_repacked_worlds_and_different_world_versions(self):
        for version, compression in (("1.0.0", ZIP_STORED), ("1.0.0", ZIP_DEFLATED), ("99.0.0", ZIP_DEFLATED)):
            manifest = {"game": "Toy Story 2", "world_version": version}
            with self.subTest(version=version, compression=compression):
                with ZipFile(self.path, "w", compression) as archive:
                    archive.writestr(MANIFEST, json.dumps(manifest))
                with open_apworld(self.path) as archive:
                    self.assertEqual(json.loads(archive.read(MANIFEST)), manifest)

    def test_requires_toy_story_2_manifest(self):
        for contents in ('{"game": "Other Game"}', '{}', '[]', 'invalid JSON'):
            with self.subTest(contents=contents):
                with ZipFile(self.path, "w") as archive:
                    archive.writestr(MANIFEST, contents)
                with self.assertRaises(ValueError), open_apworld(self.path):
                    pass

    def test_missing_manifest(self):
        with ZipFile(self.path, "w") as archive:
            archive.writestr("toystory2/__init__.py", "")
        with self.assertRaises(KeyError), open_apworld(self.path):
            pass

    def test_missing_or_invalid_archive(self):
        with self.assertRaises(FileNotFoundError), open_apworld(self.path):
            pass
        self.path.write_bytes(b"invalid ZIP")
        with self.assertRaises(BadZipFile), open_apworld(self.path):
            pass


if __name__ == "__main__":
    unittest.main()
