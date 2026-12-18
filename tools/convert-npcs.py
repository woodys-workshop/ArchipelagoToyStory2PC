"""Convert the NPC Shuffle placements from the Toy Story 2 APWorld."""

import json
import math
import re

STAGES = (1, 2, 4, 5, 7, 8, 10, 11, 13, 14)
TRIPLE = r"(-?\d+),\s*(-?\d+),\s*(-?\d+)"
SPOT = re.compile(r"\s*\{\s*" + TRIPLE + r", turn = (\d+), buzz = (?:nil|\{ " + TRIPLE + r" \}), "
                  r"ride = (?:nil|\{ mesh = (\d+), rel = \{ " + TRIPLE + r" \}, yaw = (-?[\d.]+) \}), zone = (?:true|false) \},")
NUDGE = re.compile(r'\s*\{ type = 0x([0-9A-F]+), slot = \w+, spot = "([^"]+)", dx = (-?\d+), dz = (-?\d+), up = (-?\d+), '
                   r"turn = (\d+), buzz = (?:nil|\{ " + TRIPLE + r" \}) \},")
NAMED = r'\["([^"]+)"\] = '
RACE_TIME = ("TK.GAME_SECS = { [4] = 50, [5] = 30, [11] = 27, [13] = 60 }",
             "function TK.race_secs(base) return math.max(10, math.min(99, (base * 105 + 99) // 100)) end",
             "local secs = TK.race_secs(SP and (S.data.time or {})[SP.name] or TK.GAME_SECS[S.level] or tm.secs)",
             "if racer_home() then secs = TK.GAME_SECS[S.level] or tm.secs end")


def vector(*values):
    return "{" + ", ".join(str(int(v or 0)) for v in values) + "}"


def table(script, name):
    start = script.index(name + " = (function() return {")
    return script[start:script.index("} end)()", start)].splitlines()[1:]


def hiding_spots(script):
    rows = {}
    for line in table(script, "REX_HIDE_DATA"):
        if stage := re.match(r"\s*\[(\d+)\] = \{ slot = .* actor = \{ -?\d+, (-?\d+),", line):
            level, home_y, talk = int(stage[1]), int(stage[2]) // 32, None
            rows[level] = []
        if points := re.match(r"\s*pts = \{ " + TRIPLE + ", " + TRIPLE + ",", line):
            talk = [int(value) for value in points.groups()]
        if match := SPOT.fullmatch(line):
            x, y, z, turn, *buzz, mesh, px, py, pz, yaw = match.groups()
            if buzz[0] is None:
                if not talk:
                    raise ValueError(f"Stage {level} has no talk points of Rex")
                # A spot without a Buzz offset gets Rex's own talk vector, turned to the spot.
                angle, dx, dz = int(turn) * math.tau / 4096, talk[0] - talk[3], talk[2] - talk[5]
                buzz = (math.floor(dx * math.cos(angle) + dz * math.sin(angle) + 0.5), talk[1] - home_y,
                        math.floor(dz * math.cos(angle) - dx * math.sin(angle) + 0.5))
            # HidingSpot fields: offset, buzz, on_platform, mesh, platform_yaw.
            fields = [vector(x, y, z), vector(*buzz), vector(px, py, pz), str(int(mesh or -1)), str(float(yaw)) if yaw else "0"]
            rows[level].append("        {" + ", ".join(fields) + "},")
    if set(rows) != set(STAGES) or any(len(v) != 5 for v in rows.values()):
        raise ValueError("Expected five hiding spots in each of the ten regular stages")
    lines = ["constexpr HidingSpot hiding_spots[][5] = {"]
    for level in STAGES:
        lines += ["    {", *rows[level], "    },"]
    return lines + ["};"]


def placements(script):
    nudges, tokens, course, times, givers = [], [], {}, {}, set()

    def spot(name):
        """0-4: the home of Hamm, the Missing Toys giver, Mr. Potato Head, Rex or the race giver. 5-9: Rex's hiding spots."""
        if hiding := re.fullmatch(r"Rex hiding spot ([1-5])", name):
            return 4 + int(hiding[1])
        homes = {"Hamm's spot": 0, "Mr. Potato Head's spot": 2, "Rex's spot": 3}
        if name in homes or name.endswith(" (race)'s spot"):
            return homes.get(name, 4)
        if not name.endswith("'s spot"):
            raise ValueError("Unknown NPC spot: " + name)
        givers.add((level, name))  # Every other spot is the home of the level's Missing Toys giver.
        return 1

    for line in table(script, "TS2N_DATA"):
        if stage := re.fullmatch(r"\s*\[(\d+)\] = \{", line):
            level = stage[1]
        elif match := NUDGE.fullmatch(line):
            kind, name, dx, dz, up, turn, bx, by, bz = match.groups()
            # Nudge fields: file, creature, spot, shift, turn, place_buzz, buzz.
            fields = [level, str(int(kind, 16)), str(spot(name)), vector(dx, up, dz), turn, json.dumps(bx is not None), vector(bx, by, bz)]
            nudges.append("    {" + ", ".join(fields) + "},")
        elif re.fullmatch(r"\s*tok = \{ (?:" + NAMED + r"\{ " + TRIPLE + r" \}, )* ?\},", line):
            tokens += [f"    {{{level}, {spot(name)}, {vector(x, y, z)}}}," for name, x, y, z in re.findall(NAMED + r"\{ " + TRIPLE + r" \}", line)]
        elif match := re.fullmatch(r"\s*" + NAMED + r"\{ ((?:\{ " + TRIPLE + r" \},? )*)\},", line):
            course[level, spot(match[1])] = ", ".join(vector(*item) for item in re.findall(TRIPLE, match[2]))
        elif re.fullmatch(r"\s*time = \{ (?:" + NAMED + r"\d+, )* ?\},", line):
            times.update({(level, spot(name)): int(seconds) for name, seconds in re.findall(NAMED + r"(\d+)", line)})
        elif line.strip() not in ("nudge = {", "course = {", "},"):
            raise ValueError("Unexpected line in TS2N_DATA: " + line.strip())
    if len({stage for stage, _ in givers}) != len(givers):
        raise ValueError(f"More than one Missing Toys giver in a stage: {sorted(givers)}")
    if not times.keys() <= course.keys() or any(items.count("{") != 5 for items in course.values()):
        raise ValueError("Expected five items in every race course and a course for every race time")
    # The client knows the item links of these four stages.
    if not {stage for stage, _ in course} <= {"4", "5", "11", "13"}:
        raise ValueError("Expected race courses in the stages 4, 5, 11 and 13 only")
    # A moved race giver gets TK.race_secs of the spot's time or, without one, of the game's time in the stage. At home he keeps the game's.
    if not all(line in script for line in RACE_TIME):
        raise ValueError("\n".join(["Expected the lines", *RACE_TIME]))
    game = {"4": 50, "5": 30, "11": 27, "13": 60}  # TK.GAME_SECS. They are the PC game's own times, which the client leaves at home.
    # Course fields: file, spot, time, item.
    secs = {key: max(10, min(99, (times.get(key, game[key[0]]) * 105 + 99) // 100)) for key in course}
    courses = [f"    {{{level}, {place}, {secs[level, place]}, {{{items}}}}}," for (level, place), items in course.items()]
    return ["constexpr Nudge nudges[] = {", *nudges, "};", "constexpr TokenPoint token_points[] = {", *tokens, "};",
            "constexpr Course courses[] = {", *courses, "};"]


def header(archive):
    script = archive.read("toystory2/docs/ts2.lua").decode()
    return "\n".join(["// Generated from the TS2 APWorld by tools/convert-npcs.py.", *hiding_spots(script), *placements(script), ""])
