"""Export route rules, soul requirements and video sheet data from the TS2 APWorld."""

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


def routes(archive):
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
        yield key, names.get(key, key), level, loc[8:12], required_souls(*loc[13:])

    spots = table(archive, "rex_spots", "REX_SPOTS")
    for level_node, entries in zip(spots.keys, spots.values, strict=True):
        level = ast.literal_eval(level_node)
        for entry in entries.elts:
            row = arguments(entry, "RexSpot")
            spot = f"Hiding Spot {row[0]}"
            key = f"{level} - Talk to Rex - {spot}"
            yield key, names.get(key, f"Talk to Rex - {level} - {spot}"), level, row[2:6], required_souls(*row[6:])


def initializer(value):
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=False)
    return "{" + ", ".join(map(initializer, value)) + "}"


def header(archive):
    lines = ["// Generated from the TS2 APWorld by tools/convert-routes.py.",
             "constexpr VideoRoute video_routes[] = {"]
    for row in routes(archive):
        lines.append(f"    {initializer(row)},")
    lines.extend(["};", "", "constexpr const char* video_sheet_urls[] = {"])
    urls = ast.literal_eval(table(archive, "skip_videos", "SHEET_CSV"))
    for tier in ("Base", "Easy", "Hard", "Insane"):
        url = urls[tier]
        if not url.startswith("https://"):
            raise ValueError(f"Expected an HTTPS sheet URL for {tier}")
        lines.append(f"    {json.dumps(url, ensure_ascii=False)},")
    return "\n".join([*lines, "};", ""])


if __name__ == "__main__":
    from apworld import write_header

    write_header(header, __doc__, "build/generated/skip_video_routes.inc")
