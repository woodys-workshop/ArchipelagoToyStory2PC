"""Export route rules, Rex area names, soul requirements and video sheet data from the TS2 APWorld."""

import ast
import json


def table(archive, module, name):
    member = f"toystory2/{module}.py"
    for node in ast.parse(archive.read(member), filename=member).body:
        if isinstance(node, (ast.Assign, ast.AnnAssign)):
            target = node.target if isinstance(node, ast.AnnAssign) else node.targets[0]
            if isinstance(target, ast.Name) and target.id == name:
                return node.value
    raise ValueError(f"Missing {module}.{name}")


def arguments(call, constructor):
    if (not isinstance(call, ast.Call) or not isinstance(call.func, ast.Name)
            or call.func.id != constructor or call.keywords):
        raise ValueError(f"Expected positional {constructor} fields")
    return tuple(map(ast.literal_eval, call.args))


def check_fields(archive, module, constructor, expected):
    """Rows are read by position, here and in generate_coin_map.py and tests/contract.py."""
    member = f"toystory2/{module}.py"
    for node in ast.parse(archive.read(member), filename=member).body:
        if isinstance(node, ast.ClassDef) and node.name == constructor:
            fields = " ".join(field.target.id for field in node.body if isinstance(field, ast.AnnAssign))
            if fields != expected:
                raise ValueError(f"{module}.{constructor} has the fields {fields}. The tools read {expected} by position")
            return
    raise ValueError(f"Missing {module}.{constructor}")


def routes(archive):
    check_fields(archive, "logic_data", "Loc", "name level option idx addr group kind area logic easy hard insane misc souls")
    check_fields(archive, "rex_spots", "RexSpot", "n area logic easy hard insane souls")
    names = ast.literal_eval(table(archive, "sheet_names", "SHEET_NAME"))
    prefix = ast.literal_eval(table(archive, "souls", "SOUL_PREFIX"))
    groups = table(archive, "souls", "GROUP_OPTION")
    options = {group.id: ast.literal_eval(option) for group, option in zip(groups.keys, groups.values, strict=True)}
    soul_options = {prefix + ast.literal_eval(row.args[0]): options[row.args[1].id]
                    for row in table(archive, "souls", "SOULS").elts}

    def required_souls(text=""):
        items = (part.strip() for part in text.replace(" and ", "|").split("|"))
        return tuple((item, soul_options[item]) for item in items if item.startswith(prefix))

    for entry in table(archive, "logic_data", "ALL_LOCATIONS").elts:
        loc = arguments(entry, "Loc")
        key, level = loc[:2]
        yield key, names.get(key, key), level, "", loc[8:12], required_souls(*loc[13:])

    spots = table(archive, "rex_spots", "REX_SPOTS")
    for level_node, entries in zip(spots.keys, spots.values, strict=True):
        level = ast.literal_eval(level_node)
        for entry in entries.elts:
            row = arguments(entry, "RexSpot")
            spot = f"Hiding Spot {row[0]}"
            key = f"{level} - Talk to Rex - {spot}"
            yield key, names.get(key, f"Talk to Rex - {level} - {spot}"), level, row[1], row[2:6], required_souls(*row[6:])


def initializer(value):
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=False)
    return "{" + ", ".join(map(initializer, value)) + "}"


def header(archive):
    lines = ["// Generated from the TS2 APWorld by tools/convert-routes.py.",
             "constexpr VideoRoute video_routes[] = {"]
    for row in routes(archive):
        lines.append(f"    {initializer(row)},")
    urls = ast.literal_eval(table(archive, "skip_videos", "SHEET_CSV"))
    tabs = [urls[tier] for tier in ("Base", "Easy", "Hard", "Insane")]
    if not all(url.startswith("https://") for url in tabs):
        raise ValueError("Expected HTTPS sheet URLs")
    return "\n".join([*lines, "};", f"constexpr const char* video_sheet_urls[] = {initializer(tabs)};", ""])
