"""Convert the Hide 'n Seek placements from the Toy Story 2 APWorld."""

import ast
import json
import re

LEVELS = {1: "Andy's House", 2: "Andy's Neighborhood", 4: "Construction Yard",
          5: "Alleys and Gullies", 7: "Al's Toy Barn", 8: "Al's Space Land",
          10: "Elevator Hop", 11: "Al's Penthouse", 13: "Airport Infiltration", 14: "Tarmac Trouble"}
TRIPLE = r"(-?\d+),\s*(-?\d+),\s*(-?\d+)"
SPOT = re.compile(r"\s*\{\s*" + TRIPLE + r", turn = (\d+), buzz = (?:nil|\{ " + TRIPLE + r" \}), "
                  r"ride = (?:nil|\{ mesh = (\d+), rel = \{ " + TRIPLE + r" \}, yaw = (-?[\d.]+) \}), zone = (true|false) \},")


def areas(source):
    tree = ast.parse(source)
    table, = (n.value for n in tree.body if isinstance(n, ast.AnnAssign)
              and isinstance(n.target, ast.Name) and n.target.id == "REX_SPOTS")
    result = {}
    for name, entries in zip(table.keys, table.values, strict=True):
        names = []
        for index, entry in enumerate(entries.elts, 1):
            if entry.func.id != "RexSpot" or ast.literal_eval(entry.args[0]) != index:
                raise ValueError("Unexpected spot numbering in rex_spots.py")
            names.append(ast.literal_eval(entry.args[1]))
        result[ast.literal_eval(name)] = names
    return result


def vector(*values):
    return "{" + ", ".join(str(int(v or 0)) for v in values) + "}"


def header(archive):
    labels = areas(archive.read("toystory2/rex_spots.py").decode())
    script = archive.read("toystory2/docs/ts2.lua").decode()
    start = script.index("REX_HIDE_DATA = (function() return {")
    rows = {}
    for line in script[start:script.index("} end)()", start)].splitlines():
        if stage := re.match(r"\s*\[(\d+)\] = \{ slot =", line):
            level = LEVELS[int(stage[1])]
            rows[level] = []
        if match := SPOT.fullmatch(line):
            x, y, z, turn, bx, by, bz, mesh, px, py, pz, yaw, zone = match.groups()
            # Spot fields: area, offset, buzz, on_platform, turn, mesh, platform_yaw, place_buzz, always_visible_area.
            fields = [json.dumps(labels[level][len(rows[level])]), vector(x, y, z), vector(bx, by, bz), vector(px, py, pz),
                      str(int(turn)), str(int(mesh or -1)), str(float(yaw)) if yaw else "0", json.dumps(bx is not None), zone]
            rows[level].append("        {" + ", ".join(fields) + "},")
    if set(rows) != set(LEVELS.values()) or any(len(v) != 5 for v in rows.values()):
        raise ValueError("Expected five hiding spots in each of the ten regular stages")
    lines = ["// Generated from the TS2 APWorld by tools/convert-rex.py.",
             "constexpr Spot rex_spots[][5] = {"]
    for level in LEVELS.values():
        lines += ["    {", *rows[level], "    },"]
    return "\n".join(lines + ["};", ""])


if __name__ == "__main__":
    from apworld import write_header

    write_header(header, __doc__, "build/generated/rex_placements.inc")
