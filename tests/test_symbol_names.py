import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import symbol_names as symbols


SOURCE = """namespace Game {
// FUNCTION: TOY2 0x401000
void Run() {}
// GLOBAL: TOY2 0x402000
int g_count;
}
// FUNCTION: TOY2 0x403000
void Nullsub6() {}
// LIBRARY: TOY2 0x404000
// _fopen
"""


@unittest.skipUnless(shutil.which("git"), "symbol checks require Git")
class SymbolRefreshTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.repo = self.root / "decomp"
        subprocess.run(["git", "init", "-q", str(self.repo)], check=True)
        self.sha = hashlib.sha256(b"us").hexdigest()
        self.project = f"targets:\n  TOY2:\n    hash:\n      sha256: {self.sha}\n"
        self.pin = self.commit("baseline", SOURCE)
        for directory in ("src", "tests", "tools"):
            (self.root / directory).mkdir()
        self.asi = self.root / "src/game.cpp"
        self.asi.write_text('call(game.address("Game::Run"), game.at<int>("Game::g_count"));\n')
        self.validator = self.root / "tests/soul_regions.py"
        self.validator.write_text("callee = sym['Game::Run']\n")
        (self.root / "tools/generate_regions.py").write_text('observed = "Game::g_count"\n')
        rows = [(region, hashlib.sha256(region.encode()).hexdigest(), 100, [0x1000 + i, 0x2000 - i])
                for i, region in enumerate(reversed(symbols.REGIONS))]
        self.table = self.root / symbols.TABLE
        self.table.write_text(symbols.render(self.pin, 0x400000, ["Game::Run", "Game::g_count"], sorted(rows)))

    def commit(self, branch, source, project=None):
        # Import independent snapshots without relying on the developer's Git identity or checkout.
        files = {"src/Game.cpp": source, "reccmp-project.yml": self.project if project is None else project}
        stream = f"commit refs/heads/{branch}\ncommitter Fixture <fixture@example.invalid> 1 +0000\ndata 4\ntest\n"
        for path, text in files.items():
            stream += f"M 100644 inline {path}\ndata {len(text.encode())}\n{text}\n"
        subprocess.run(["git", "-C", self.repo, "fast-import", "--quiet"], input=stream.encode(), check=True)
        return subprocess.check_output(["git", "-C", self.repo, "rev-parse", branch], text=True).strip()

    def apply(self, changes):
        for path, (before, after) in changes.items():
            self.assertEqual((self.root / path).read_text(encoding="utf-8"), before)
            (self.root / path).write_text(after, encoding="utf-8")

    def test_patch_uses_commit_objects_and_preserves_each_regional_column(self):
        target = self.commit("target", SOURCE.replace("g_count", "Count"))
        subprocess.run(["git", "-C", self.repo, "switch", "-q", "baseline"], check=True)
        (self.repo / "src/Game.cpp").write_text(SOURCE.replace("g_count", "WorkInProgress"))
        changes, renames, *_ = symbols.refresh(self.repo, target, self.root)
        self.assertEqual(renames, {"Game::g_count": "Game::Count"})
        self.assertIn('"Game::g_count"', self.asi.read_text())
        self.assertEqual(set(changes), {symbols.TABLE, Path("src/game.cpp"), Path("tools/generate_regions.py")})
        originals = symbols.initializer(self.table.read_text(), "regions")
        self.apply(changes)
        self.assertEqual(symbols.initializer(self.table.read_text(), "symbol_names"), ["Game::Count", "Game::Run"])
        for before, after in zip(originals, symbols.initializer(self.table.read_text(), "regions"), strict=True):
            self.assertEqual(before[:3], after[:3])
            self.assertEqual(before[3][::-1], after[3])
        self.assertFalse(symbols.refresh(self.repo, target, self.root)[0])

    def test_two_renames_cannot_change_protocol_command(self):
        source = SOURCE.removeprefix("namespace Game {\n").replace("void Run() {}", "void Say() {}\nnamespace Game {")
        first = self.commit("say", source)
        second = self.commit("draw", source.replace("void Say()", "void DrawCard()"))
        network = self.root / "src/network.cpp"
        protocol = 'if (cmd == "Say") queue_message(text);\n'
        chat = 'send("Say");\n'
        network.write_text(protocol + chat)
        with self.assertRaisesRegex(ValueError, r"src/network\.cpp:1: ambiguous.*'Say'"):
            symbols.refresh(self.repo, first, self.root)
        self.assertEqual(network.read_text(), protocol + chat)

        other_text = '// send("Game::Run");\nsend(R"msg({"text":"Game::Run"})msg");\n'
        network.write_text(other_text)
        changes, renames, *_ = symbols.refresh(self.repo, first, self.root)
        self.assertEqual(renames, {"Game::Run": "Say"})
        self.apply(changes)
        self.assertEqual(self.validator.read_text(), "callee = sym['Say']\n")
        for collision in (chat, protocol):
            with self.subTest(collision=collision):
                network.write_text(other_text + collision)
                with self.assertRaisesRegex(ValueError, r"src/network\.cpp:3: ambiguous.*'Say'"):
                    symbols.refresh(self.repo, second, self.root)
                self.assertEqual(network.read_text(), other_text + collision)

        network.write_text(other_text)
        changes, renames, *_ = symbols.refresh(self.repo, second, self.root)
        self.assertEqual(renames, {"Say": "DrawCard"})
        self.apply(changes)
        self.assertIn('game.address("DrawCard")', self.asi.read_text())
        self.assertEqual(self.validator.read_text(), "callee = sym['DrawCard']\n")
        self.assertEqual(network.read_text(), other_text)
        self.assertFalse(symbols.refresh(self.repo, second, self.root)[0])

    def test_patch_finds_validator_keys_crt_calls_and_data_entries(self):
        validator = ("label = 'café'; a = symbols['Nullsub6']\n" 'b = original.symbols["Game::g_count"]\n'
                     "# sym['Nullsub6']\n" 'note = "sym[\'Nullsub6\']"\n')
        self.validator.write_text(validator, encoding="utf-8")
        lookup = self.root / "tests/lookup.cpp"
        lookup.write_text('auto open = game.address("_fopen");\n')
        data = self.root / "src/collectible_map.hpp"
        data.write_text('const Entry entries[] = {{"Game::g_count", 7}};\n')
        target = self.commit("keys", SOURCE.replace("Nullsub6", "Noop").replace("g_count", "Count").replace("_fopen", "_open_file"))
        changes, renames, *_ = symbols.refresh(self.repo, target, self.root)
        self.assertEqual(renames, {"Game::g_count": "Game::Count", "Nullsub6": "Noop", "_fopen": "_open_file"})
        self.apply(changes)
        expected = validator.replace("symbols['Nullsub6']", "symbols['Noop']").replace("Game::g_count", "Game::Count")
        self.assertEqual(self.validator.read_text(encoding="utf-8"), expected)
        self.assertEqual(lookup.read_text(), 'auto open = game.address("_open_file");\n')
        self.assertEqual(data.read_text(), 'const Entry entries[] = {{"Game::Count", 7}};\n')
        self.assertFalse(symbols.refresh(self.repo, target, self.root)[0])
        for key in ("sym['Typo']", 'symbols["Typo"]'):
            self.validator.write_text(f"check = {key}\n")
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, r"soul_regions\.py:1: unresolved.*Typo"):
                symbols.refresh(self.repo, target, self.root)

    def test_rejects_unsupported_cpp_at_the_marker(self):
        for branch, source, line, message in [
            ("annotation", SOURCE.replace("void Run()", "__declspec(noinline) void Run()"), 2, "unsupported FUNCTION"),
            ("member", SOURCE.replace("// FUNCTION", "struct Boss {\n// FUNCTION", 1)
             .replace("void Run() {}", "void Tick() {}\n};"), 3, "non-namespace scope"),
        ]:
            with self.subTest(branch=branch), self.assertRaisesRegex(ValueError, rf"src/Game\.cpp:{line}: .*{message}"):
                symbols.refresh(self.repo, self.commit(branch, source), self.root)

    def test_rejects_missing_moved_and_ambiguous_markers(self):
        for branch, source, error in [
            ("missing", SOURCE.replace("// GLOBAL: TOY2 0x402000", ""), "unresolved"),
            ("moved", SOURCE.replace("0x402000", "0x402010"), "moved"),
            ("alias", SOURCE.replace("0x402000", "0x401000"), "ambiguous"),
            ("duplicate", SOURCE.replace("g_count", "Run"), "ambiguous"),
        ]:
            with self.subTest(branch=branch), self.assertRaisesRegex(ValueError, error):
                symbols.refresh(self.repo, self.commit(branch, source), self.root)

    def test_rejects_stale_us_column_and_unknown_unqualified_lookup(self):
        self.table.write_text(self.table.read_text().replace("0x2000,", "0x2100,"))
        with self.assertRaisesRegex(ValueError, "does not match"):
            symbols.refresh(self.repo, self.pin, self.root)
        with self.assertRaisesRegex(ValueError, "unresolved.*NullTypo"):
            symbols.references('game.address("NullTypo")', {}, self.asi)


if __name__ == "__main__":
    unittest.main()
