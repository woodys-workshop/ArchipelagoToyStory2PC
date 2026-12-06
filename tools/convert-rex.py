"""Convert the Hide 'n Seek placements from the Toy Story 2 APWorld."""

import json
import re

STAGES = (1, 2, 4, 5, 7, 8, 10, 11, 13, 14)
TRIPLE = r"(-?\d+),\s*(-?\d+),\s*(-?\d+)"
SPOT = re.compile(r"\s*\{\s*" + TRIPLE + r", turn = (\d+), buzz = (?:nil|\{ " + TRIPLE + r" \}), "
                  r"ride = (?:nil|\{ mesh = (\d+), rel = \{ " + TRIPLE + r" \}, yaw = (-?[\d.]+) \}), zone = (true|false) \},")


def vector(*values):
    return "{" + ", ".join(str(int(v or 0)) for v in values) + "}"


def header(archive):
    script = archive.read("toystory2/docs/ts2.lua").decode()
    start = script.index("REX_HIDE_DATA = (function() return {")
    rows = {}
    for line in script[start:script.index("} end)()", start)].splitlines():
        if stage := re.match(r"\s*\[(\d+)\] = \{ slot =", line):
            level = int(stage[1])
            rows[level] = []
        if match := SPOT.fullmatch(line):
            x, y, z, turn, bx, by, bz, mesh, px, py, pz, yaw, zone = match.groups()
            # Spot fields: offset, buzz, on_platform, turn, mesh, platform_yaw, place_buzz, always_visible_area.
            fields = [vector(x, y, z), vector(bx, by, bz), vector(px, py, pz),
                      str(int(turn)), str(int(mesh or -1)), str(float(yaw)) if yaw else "0", json.dumps(bx is not None), zone]
            rows[level].append("        {" + ", ".join(fields) + "},")
    if set(rows) != set(STAGES) or any(len(v) != 5 for v in rows.values()):
        raise ValueError("Expected five hiding spots in each of the ten regular stages")
    lines = ["// Generated from the TS2 APWorld by tools/convert-rex.py.",
             "constexpr Spot rex_spots[][5] = {"]
    for level in STAGES:
        lines += ["    {", *rows[level], "    },"]
    return "\n".join(lines + ["};", ""])
