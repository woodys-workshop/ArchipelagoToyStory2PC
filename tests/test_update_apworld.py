from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from update_apworld import report


class UpdateApworldTest(unittest.TestCase):
    def test_report_notes_options_routes_and_lines_to_read(self):
        old = SimpleNamespace(version="1.0.0", options=["skips: {}", "gone: {}"], routes=[("Prize", "Jump"), ("Coin", "")],
                              members={"docs/ts2.lua": b"-- one\r\nsame\r\n", "rules.py": b"old"})
        new = SimpleNamespace(version="1.0.1", options=["skips: {}", "moves: {} [YAML only]"],
                              routes=[("Prize", "Grab"), ("Coin", "")],
                              members={"docs/ts2.lua": b"-- two\r\nsame\r\n", "rules.py": b"new"})
        with redirect_stdout(StringIO()) as output:
            report(old, new)
        self.assertEqual(output.getvalue(), """APWorld 1.0.0 -> 1.0.1, changed members: docs/ts2.lua, rules.py
NOTE: option -gone: {}
NOTE: option +moves: {} [YAML only]
NOTE: the route table has another text in 1 of 2 rows: /explain and /skipvideos change
NOTE: changed lines to read in docs/ts2.lua: 2
    @@ -1 +1 @@
    --- one
    +-- two
""")


if __name__ == "__main__":
    unittest.main()
