from contextlib import redirect_stderr
from io import StringIO
import json
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from zipfile import BadZipFile, ZIP_DEFLATED, ZIP_STORED, ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build import generate_headers
from tools.apworld import open_apworld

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
                with open_apworld(self.path) as (_, actual):
                    self.assertEqual(actual, version)

    @unittest.skipUnless(os.environ.get("TS2_TEST_APWORLD"), "requires --apworld")
    def test_build_requires_explicit_mismatched_apworld(self):
        apworld = Path(os.environ["TS2_TEST_APWORLD"])
        with open_apworld(apworld) as (_, version):
            player = "4.0.1" if version == "4.0.0" else "4.0.0"
        generated = self.path.parent / "generated"
        mismatch = f"APWorld {version} does not match player {player}"
        with patch("build.DEFAULT_APWORLD", apworld), self.assertRaisesRegex(ValueError, mismatch + ".*--apworld"):
            generate_headers(generated, player)
        self.assertFalse(generated.exists())
        with redirect_stderr(StringIO()) as warning:
            generate_headers(generated, player, apworld)
        self.assertIn(mismatch, warning.getvalue())
        self.assertTrue((generated / "rex_placements.inc").is_file())
        self.assertTrue((generated / "skip_video_routes.inc").is_file())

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
