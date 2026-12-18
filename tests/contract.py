"""Check a local Toy Story 2 APWorld against the PC client and optional AP room packets."""

import argparse
import ast
from collections import Counter, defaultdict
from hashlib import sha1, sha256
import json
from pathlib import Path
import re
import sys
from zipfile import BadZipFile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
from apworld import open_apworld

GAME = "Toy Story 2"
# The client requires this checksum in RoomInfo and this hash of the DataPackage's name/ID maps.
PACKAGE_CHECKSUM, CATALOG_HASH = re.findall(r'^constexpr char (?:checksum|catalog_hash)\[\] = "(\w+)";',
                                            (HERE.parent / "src/network.cpp").read_text(encoding="utf-8"), re.M)
# The client requires these slot_data keys: numbers in the range of their row (0 to 1 without one), arrays, objects and the seed.
SLOT = (HERE.parent / "src/slot.cpp").read_text(encoding="utf-8")
NUMBERS = re.search(r"constexpr Range numbers\[\] = \{(.+?)\n\};", SLOT, re.S)[1]
RANGES = {key: (int(low or 0), int(high or 1)) for key, low, high in re.findall(r'\{"(\w+)"(?:, (\d+), (\d+))?\}', NUMBERS)}
if not len(RANGES) == NUMBERS.count("{") == NUMBERS.count('"') / 2:
    raise ValueError("a row of numbers[] in src/slot.cpp was not read")
ARRAYS, OBJECTS = re.findall(r"for \(auto key : \{(.+?)\}\)", SLOT)
REQUIRED = {*RANGES, *re.findall(r'"(\w+)"', ARRAYS + OBJECTS), "seed_name"}
# The client does not read these keys and behaves as with these values. An archive with another value needs client code.
RANGES.update(dict.fromkeys(("skip_cutscenes", "quick_loads", "remembered_shortcuts"), (1, 1)), on_screen_item_feed=(3, 3))
MISSION_CATEGORIES = ("race", "hamm", "boss", "hidden", "missing_toys", "potato_head")


def equal(label, actual, expected):
    if actual == expected:
        return
    if isinstance(expected, set):
        missing = sorted(expected - actual)[:5]
        extra = sorted(actual - expected)[:5]
        raise ValueError(f"{label}: missing {missing}; unexpected {extra} (up to five each)")
    raise ValueError(f"{label}: expected {expected!r}, got {actual!r}")


def assignments(node):
    """Named data declarations at one scope, without importing the archive."""
    fields = {}
    for stmt in node.body:
        if isinstance(stmt, (ast.Assign, ast.AnnAssign)):
            target = stmt.targets[0] if isinstance(stmt, ast.Assign) else stmt.target
            if isinstance(target, ast.Name):
                fields[target.id] = stmt.value
    return fields


def read_modules(path):
    with open_apworld(path) as (archive, version):
        modules = {name: ast.parse(archive.read(f"toystory2/{name}.py")) for name in
                   ("__init__", "items", "locations", "logic_data", "missions", "npc_shuffle", "options", "souls")}
    world = next(node for node in modules["__init__"].body if getattr(node, "name", None) == "ToyStory2World")
    return modules, world, version


def read_options(module, world):
    toggle = {"default": 0, "option_false": 0, "option_true": 1}
    types = {"Toggle": toggle, "DefaultOnToggle": {**toggle, "default": 1}, "Range": {}, "Choice": {}}
    for stmt in module.body:
        if isinstance(stmt, ast.ClassDef) and stmt.bases[0].id in types:
            attrs = {name: ast.literal_eval(expr) for name, expr in assignments(stmt).items()
                     if name == "default" or name.startswith(("option_", "range_", "alias_"))}
            types[stmt.name] = {**types[stmt.bases[0].id], **attrs}
        elif isinstance(stmt, ast.Assign) and isinstance(stmt.value, ast.Call) and (
                stmt.value.func.id == "_mission_options"):
            on, pool, required = (node.id for node in stmt.targets[0].elts)
            limit, pool_size, need = map(ast.literal_eval, stmt.value.args[-3:])
            types[on] = toggle
            types[pool] = {"range_start": 1, "range_end": limit, "default": pool_size}
            types[required] = {**types[pool], "default": need}

    cls = next(node for node in module.body if getattr(node, "name", None) == "ToyStory2Options")
    options = {n.target.id: types.get(n.annotation.id, {}) for n in cls.body if isinstance(n, ast.AnnAssign)}
    func = next(node for node in world.body if getattr(node, "name", None) == "fill_slot_data")
    output = next(node.value for node in func.body if isinstance(node, ast.Return))
    fields = {key.value: value for key, value in zip(output.keys, output.values) if key is not None}
    keys = set(fields)
    mission_fields = output.values[output.keys.index(None)]
    suffixes = ast.literal_eval(mission_fields.generators[1].iter)
    keys.update(f"{cat}_{suffix}" for cat in MISSION_CATEGORIES for suffix in suffixes)
    for key, (low, high) in RANGES.items():
        try:
            value = ast.literal_eval(fields[key])
        except (KeyError, ValueError):
            continue
        if type(value) is not int or not low <= value <= high:
            raise ValueError(f"{key}: the archive writes {value!r}, the client accepts {low} to {high}")
    return options, keys


def option_lines(options, keys):
    return [f"{name}: {json.dumps(spec)}" + (" [YAML only]" if name not in keys else "") for name, spec in options.items()]


def check_options(options, keys):
    """The archive must write every key that the client requires and keep each option within the client's range."""
    equal("slot_data keys that the client requires", REQUIRED & keys, REQUIRED)
    for key, (low, high) in RANGES.items():
        if key in options:
            values = sorted(value for name, value in options[key].items() if name.startswith(("option_", "range_")))
            if not values or values[0] < low or values[-1] > high:
                raise ValueError(f"{key}: the option allows {values}, the client accepts {low} to {high}")


def relative_id(expr, base_name, base):
    if (isinstance(expr, ast.BinOp) and isinstance(expr.op, ast.Add) and
            isinstance(expr.left, ast.Name) and expr.left.id == base_name):
        return base + ast.literal_eval(expr.right)
    raise ValueError(f"expected {base_name} + offset, got {ast.unparse(expr)}")


def read_registry(modules, world):
    tables = {name: assignments(module) for name, module in modules.items()}

    def literal(module, key):
        return ast.literal_eval(tables[module][key])

    base = literal("items", "BASE_ID")
    loc_base = relative_id(tables["locations"]["LOC_BASE"], "BASE_ID", base)
    items = tables["items"]["ITEM_TABLE"]
    item_ids = {k.value: relative_id(row.args[0], "BASE_ID", base) for k, row in zip(items.keys, items.values)}
    souls = tables["souls"]["SOULS"].elts
    equal("soul groups", dict(Counter(s.args[1].id for s in souls)),
          {"NPC": 21, "TOY": 10, "ENEMY": 24, "LOCK": 1, "MINIBOSS": 10, "BOSS": 4})
    soul_start = base + literal("souls", "SOUL_ID_OFFSET")
    soul_prefix = literal("souls", "SOUL_PREFIX")
    for index, row in enumerate(souls):
        item_ids[soul_prefix + row.args[0].value] = soul_start + index
    equal("item offsets", {i - base for i in item_ids.values()}, set(range(98)) | set(range(100, 170)) | set(range(200, 204)))

    fixed = defaultdict(set)
    loc_ids = {}
    table = tables["locations"]["LOCATION_TABLE"]
    for name, row in zip(table.keys, table.values):
        _, number, option = row.args
        if isinstance(number, ast.Constant) and number.value is None:
            equal("non-network goal", name.value, "Prospector Showdown - Defeat GOAL")
            continue
        fixed[option.value].add(name.value)
        loc_ids[name.value] = relative_id(number, "LOC_BASE", loc_base)
    equal("fixed location families", {key: len(names) for key, names in fixed.items()},
          {None: 118, "batterysanity": 49, "lifesanity": 13, "green_laser_sanity": 11,
           "rexsanity": 10, "hint_block_sanity": 18})

    levels = literal("__init__", "COIN_LEVELS")
    coins = {level: [] for level in levels}
    kinds = Counter()
    for row in tables["logic_data"]["ALL_LOCATIONS"].elts:
        name, level, option, index = (node.value for node in row.args[:4])
        if option == "Coinsanity":
            coins[level].append((name, index))
            kinds[row.args[6].value] += 1
    equal("physical coins in AP level order", list(map(len, coins.values())), [93, 99, 72, 103, 71, 89, 63, 72, 72, 88])
    equal("coin sources", dict(kinds), {"regular": 587, "enemy": 211, "plane": 16, "plane_box": 5, "miniboss": 3})

    fields = assignments(world)
    bundle_base = relative_id(fields["_COIN_BUNDLE_OFFSET"], "LOC_BASE", loc_base)
    bundle_stride = ast.literal_eval(fields["_COIN_BUNDLE_PER_LEVEL"])
    coin_base = relative_id(fields["_COIN_DESC_OFFSET"], "LOC_BASE", loc_base)
    coin_stride = ast.literal_eval(fields["_COIN_DESC_PER_LEVEL"])
    shop_base = relative_id(tables["locations"]["SHOP_LOC_BASE"], "LOC_BASE", loc_base)
    shop_stride = literal("locations", "SHOP_SLOTS_PER_LEVEL")
    shop_stock = literal("locations", "SHOP_MAX_STOCK")

    # The order of registered IDs affects the DataPackage checksum.
    for li, (level, rows) in enumerate(coins.items()):
        equal(f"{level} coin indices", [idx for _, idx in rows], list(range(1, len(rows) + 1)))
        for _, idx in rows:
            loc_ids[f"{level} - Coin Bundle {idx}"] = bundle_base + li * bundle_stride + idx
    for li, rows in enumerate(coins.values()):
        for name, idx in rows:
            loc_ids[name] = coin_base + li * coin_stride + idx
    for li, level in enumerate(levels):
        for slot in range(1, shop_stock + 1):
            loc_ids[f"{level} - Hamm's Shop - Slot {slot}"] = shop_base + li * shop_stride + slot - 1

    # src/slot.cpp expects these NPCs in npc_spots besides Hamm, the Missing Toys giver and Rex of every level.
    equal("levels[] in src/slot.cpp: the levels whose Mr. Potato Head and whose race giver NPC Shuffle moves",
          (list(literal("npc_shuffle", "POTATO_PART")), list(literal("npc_shuffle", "RACE_GIVER"))),
          (["Andy's House", "Construction Yard", "Al's Toy Barn", "Elevator Hop", "Airport Infiltration"],
           ["Construction Yard", "Alleys and Gullies", "Al's Penthouse", "Airport Infiltration"]))

    cats = tables["missions"]["CATEGORIES"].elts
    equal("mission categories", tuple(row.args[0].value for row in cats), MISSION_CATEGORIES)
    parts = literal("missions", "POTATO_PART")
    mission_base = relative_id(tables["missions"]["MISSION_LOC_BASE"], "LOC_BASE", loc_base)
    mission_levels = literal("missions", "COIN_LEVELS")
    for row in cats:
        category, index, _, objective = (n.value for n in row.args)
        for li, level in enumerate(mission_levels):
            if category == "potato_head" and level not in parts:
                continue
            what = objective.format(part=parts.get(level))
            loc_ids[f"{level} - Star Command Mission - {what}"] = mission_base + li * 10 + index

    item_groups = {}
    for group, key in (("Moves", "MOVE_ITEMS"), ("Weapon Moves", "WEAPON_MOVE_ITEMS"),
                       ("Traversal Moves", "TRAVERSAL_MOVE_ITEMS"), ("Gadgets", "GADGET_ITEMS"),
                       ("Missing Parts", "MISSING_PART_ITEMS"), ("Level Unlocks", "LEVEL_UNLOCK_ITEMS"),
                       ("Coin Bundles", "COIN_BUNDLE_ITEMS"), ("Traps", "TRAP_ITEMS"), ("Filler", "FILLER_ITEMS")):
        item_groups[group] = sorted(literal("items", key))
    toy_bundles = literal("items", "TOY_BUNDLE_NAME")
    item_groups["Missing Toys"] = sorted([*toy_bundles, *toy_bundles.values()])
    part_bundles = literal("items", "RACING_PART_BUNDLE")
    item_groups["Racing Parts"] = sorted([*part_bundles, *part_bundles.values()])
    equal("item groups", {key.value for key in assignments(world)["item_name_groups"].keys}, set(item_groups))
    equal("the world declares location groups", "location_name_groups" in ast.dump(modules["__init__"]), False)
    item_groups["Everything"] = sorted(item_ids)
    package = {"item_name_groups": dict(sorted(item_groups.items())), "item_name_to_id": item_ids,
               "location_name_groups": {"Everywhere": sorted(loc_ids)}, "location_name_to_id": loc_ids}
    digest = sha1(json.dumps(package, ensure_ascii=False, separators=(",", ":")).encode()).hexdigest()
    equal("DataPackage checksum", digest, PACKAGE_CHECKSUM)
    names = {key: package[key] for key in ("item_name_to_id", "location_name_to_id")}
    digest = sha256(json.dumps(names, ensure_ascii=False, separators=(",", ":"), sort_keys=True).encode()).hexdigest()
    equal("client catalog hash", digest, CATALOG_HASH)
    equal("unique item and location IDs", (len(set(item_ids.values())), len(set(loc_ids.values()))), (172, 1978))
    return package, fixed, coins


def active_locations(sd, loc_ids, fixed, coins):
    """Reconstruct one slot's expected public IDs from its resolved options."""
    names = set(fixed[None])
    for option, family in fixed.items():
        if option and sd[option]:
            names.update(family)
    size = sd["coinsanity_checks_bundle_size"]
    equal("all-coins wire sentinel", size == 0, bool(sd["coinsanity_checks_all_coins"]))
    equal("physical wallet mode", sd["coin_wallet"], int(not sd["coinsanity"]))
    for level, rows in coins.items():
        if sd["hamm_checks"] != 1:
            names.remove(f"{level} - Hamm's 50 Coins Token")
        if sd["hamm_checks"] == 2:
            prices = sd["hamm_shop_prices"][level]
            equal(f"{level} shop stock", len(prices), sd["hamm_shop_items"])
            names.update(f"{level} - Hamm's Shop - Slot {i}" for i in range(1, len(prices) + 1))
        if sd["coinsanity"]:
            if size == 1:
                names.update(name for name, _ in rows)
            else:
                count = (len(rows) + size - 1) // size if size else 1
                names.update(f"{level} - Coin Bundle {i}" for i in range(1, count + 1))
    for category, level, underlying, star, shop, code in sd["missions"]:
        equal(f"{star} underlying check exists", underlying in names, True)
        equal(f"{star} network ID", code, loc_ids[star])
        if shop:
            prices = sd["hamm_shop_prices"][level]
            last_priciest = max(range(len(prices)), key=lambda i: (prices[i], i)) + 1
            target = f"{level} - Hamm's Shop - Slot {last_priciest}"
            equal("Hamm mission", (category, underlying, star), ("hamm", target, target))
        else:
            equal("mission name", star, underlying.replace(" - ", " - Star Command Mission - ", 1))
            names.add(star)
    return {loc_ids[name] for name in names}


def check_slot_data(sd, keys, item_ids):
    equal("slot_data keys", set(sd), keys)
    for key, (low, high) in RANGES.items():
        if key in sd and (type(sd[key]) is not int or not low <= sd[key] <= high):
            raise ValueError(f"{key} must be an integer from {low} to {high}")
    names = sd["omit_souls"]
    if not isinstance(names, list) or not all(isinstance(n, str) and "Soul of " + n in item_ids for n in names):
        raise ValueError("omit_souls must be a list of bare soul names from the item catalog")
    equal("sorted unique omit_souls", names, sorted(set(names)))


def check_packets(packets, keys, package, fixed, coins):
    if isinstance(packets, dict):
        packets = [packets]
    checked = 0
    item_ids = package["item_name_to_id"]
    omitted = []
    for packet in packets:
        if packet["cmd"] == "Connected":
            omitted = []
            if "slot_info" in packet and packet["slot_info"][str(packet["slot"])]["game"] != GAME:
                continue
            if "slot_data" not in packet:
                continue
            sd = packet["slot_data"]
            check_slot_data(sd, keys, item_ids)
            omitted = sd["omit_souls"]
            expected = active_locations(sd, package["location_name_to_id"], fixed, coins)
            active = packet["missing_locations"] + packet["checked_locations"]
            equal("active ID count including both lists", len(active), len(expected))
            equal("active IDs", set(active), expected)
            print(f"Connected: {len(active)} active locations, {len(packet['checked_locations'])} checked")
            checked += 1
        elif packet["cmd"] == "ReceivedItems" and omitted and packet["index"] == 0:
            starts = {r["item"] for r in packet["items"] if r["location"] == -2 and r["player"] == 0}
            missing = [name for name in omitted if item_ids["Soul of " + name] not in starts]
            equal("omitted souls without starting receipts", missing, [])
        elif packet["cmd"] == "DataPackage" and GAME in packet["data"]["games"]:
            actual = packet["data"]["games"][GAME]
            equal("reported DataPackage checksum", actual["checksum"], PACKAGE_CHECKSUM)
            for key in ("item_name_to_id", "location_name_to_id"):
                equal(key, set(actual[key].items()), set(package[key].items()))
            print("DataPackage: every Toy Story 2 item and location name/ID matches")
            checked += 1
    if not checked:
        raise ValueError("expected a Toy Story 2 Connected or DataPackage packet")


def check_fixtures(keys, package, fixed, coins):
    fixtures = json.loads((HERE / "fixtures/slot-data.json").read_text(encoding="utf-8"))
    solo = fixtures["solo"]
    mixed = {**solo, **fixtures["mixed_changes"]}
    equal("mixed fixture effective omit_souls", mixed["omit_souls"], ["Jessie", "Stinky Pete", "Zurg"])
    for sd, count in ((solo, 118), (mixed, 320)):
        check_slot_data(sd, keys, package["item_name_to_id"])
        active = active_locations(sd, package["location_name_to_id"], fixed, coins)
        equal(f"{sd['seed_name']} active locations", len(active), count)


def check_boxes(path):
    """The client's box table equals BOXES of docs/ts2.lua. Its order is the order of the room's "b" entries."""
    with open_apworld(path) as (archive, _):
        script = archive.read("toystory2/docs/ts2.lua").decode("utf-8")
    table = script[script.index("local BOXES = {"):script.index("M.BOX_COUNT")]
    theirs = re.findall(r"\{\s*(\d+),\s*(\d+),\s*\d+\s*\}", re.sub(r"--\[(=*)\[.*?\]\1\]|--[^\n]*", "", table, flags=re.S))
    ours = re.search(r"constexpr int boxes\[\]\[2\] = \{(.+?)\};", (HERE.parent / "src/extras.cpp").read_text(encoding="utf-8"), re.S)[1]
    equal("remembered boxes as (level file, box)", theirs, re.findall(r"\{(\d+), (\d+)\}", ours))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="path to the local Toy Story 2 APWorld")
    parser.add_argument("--list", choices=("items", "locations", "options"), help="print the complete selected inventory")
    parser.add_argument("--packets", type=Path,
                        help="check JSON Connected or DataPackage packets, including full ReceivedItems histories with starting inventory")
    args = parser.parse_args()
    part = "archive"
    try:
        modules, world, version = read_modules(args.archive)
        part = "slot data that the client reads"
        options, keys = read_options(modules["options"], world)
        check_options(options, keys)
        part = "remembered boxes"
        check_boxes(args.archive)
        part = "catalog"
        package, fixed, coins = read_registry(modules, world)
        part = "room fixtures"
        check_fixtures(keys, package, fixed, coins)
        print(f"{args.archive}: APWorld {version}, {len(package['item_name_to_id'])} items, {len(package['location_name_to_id'])} locations, "
              f"{len(options)} declared YAML options, {len(keys)} slot_data keys")
        print("Room fixtures: 118 solo and 320 mixed-slot locations")
        print(f"DataPackage checksum: {PACKAGE_CHECKSUM}")
        if args.list == "options":
            print("\n".join(option_lines(options, keys)))
            print("Additional slot_data keys:", ", ".join(sorted(keys - set(options))))
        elif args.list:
            for name, code in sorted(package[args.list[:-1] + "_name_to_id"].items(), key=lambda kv: kv[1]):
                print(code, name, sep="\t")
        if args.packets:
            part = "room packets"
            packets = json.loads(args.packets.read_text(encoding="utf-8"))
            check_packets(packets, keys, package, fixed, coins)
    except (BadZipFile, KeyError, OSError, ValueError, TypeError) as exc:
        parser.exit(1, f"Contract check failed ({part}): {exc}\n")


if __name__ == "__main__":
    main()
