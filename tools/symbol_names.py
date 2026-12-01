#!/usr/bin/env python3
"""Check the ASI's game symbol names, or print a reviewable rename patch for another decomp commit."""

import argparse
import ast
import difflib
from pathlib import Path
import re
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
TABLE = Path("src/regions.inc")
REGIONS = "czech danish dutch finnish french german italian norwegian polish russian spanish swedish uk us".split()
PIN = re.compile(r"^// toy2-pc-decomp: ([0-9a-f]{40}); US image base: (0x[0-9a-f]+)$", re.M)
NAME = r"[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*"
CPP_SKIP = (r'//(?:\\\n|[^\n])*|/\*[\s\S]*?\*/|R"(?P<delimiter>[^\s()\\]{0,16})\([\s\S]*?\)(?P=delimiter)"'
            r"|'(?:\\.|[^'\\\n])*'")
CPP_STRING = r'"(?:\\[\s\S]|[^"\\\n])*"'
CPP_USE = re.compile(CPP_SKIP + r'|(?P<lookup>\b(?:address|at<[^;"()]+>)\s*\(\s*)?(?P<string>' + CPP_STRING + ')')

# A reccmp marker belongs to the following definition, in its enclosing C++ namespaces.
TOKENS = re.compile(CPP_SKIP + '|' + CPP_STRING + '|'
                    r'''^[ \t]*\#(?:[^\n\\]|\\[\s\S])*|\bnamespace\s+(?P<scope>[\w:]+)?\s*\{|[{}]''', re.M)
MARKER = re.compile(r"//\s*(FUNCTION|STUB|GLOBAL|LIBRARY):\s+TOY2\s+(0x[\da-fA-F]+);?(?:\s.*)?$")
DECLARATION = re.compile(r"\s*([\w\s:*&~]+?)(?=[\[=(;])")
FUNCTION_BODY = re.compile(r"\([^(){};]*\)\s*\{")
POINTER = re.compile(r"\(\s*\*\s*([\w:]+)\s*\)\s*\(")
COMMENT_NAME = re.compile(r"\s*//[ \t]+(\S+)[ \t\r]*(?:\n|$)")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def markers(path, text):
    scopes = []
    for token in TOKENS.finditer(text):
        word = token[0]
        if word.startswith("namespace"):
            scopes.append(token["scope"] or "(anonymous)")
        elif word == "{":
            scopes.append(None)
        elif word == "}":
            require(scopes, f"{path}: unmatched closing brace")
            scopes.pop()
        elif match := MARKER.fullmatch(word):
            kind, address = match.groups()
            location = f"{path}:{text.count(chr(10), 0, token.start()) + 1}"
            if kind == "LIBRARY" or (kind == "GLOBAL" and path == "src/LibraryMSVC.h"):
                comment = COMMENT_NAME.match(text, token.end())
                require(comment, f"{location}: expected the linked CRT name in a comment")
                name = comment[1]
            else:
                decl = DECLARATION.match(text, token.end())
                require(decl, f"{location}: no declaration after {word}")
                if kind in ("FUNCTION", "STUB"):
                    require(None not in scopes, f"{location}: {kind} inside a non-namespace scope")
                    require(FUNCTION_BODY.match(text, decl.end()),
                            f"{location}: unsupported {kind} definition: expected a simple parameter list followed by a body")
                if kind == "GLOBAL" and text[decl.end()] == "(":
                    found = POINTER.match(text, decl.end())
                else:
                    found = re.search(r"([\w:~]+)$", decl[1].rstrip())
                require(found, f"{location}: cannot read the declared name")
                name = "::".join([s for s in scopes if s] + [found[1]])
            yield name, {"kind": kind.lower(), "address": f"0x{int(address, 16):08X}", "source": location}
    require(not scopes, f"{path}: unclosed scope")


def decomp_symbols(repo, commit):
    def git(*args):
        return subprocess.check_output(["git", "--no-replace-objects", "-C", str(repo), *args]).decode("utf-8")

    require(re.fullmatch(r"[0-9a-f]{40}", commit), "Use a full 40-digit decomp Git commit ID")
    require(git("cat-file", "-t", commit).strip() == "commit", f"{commit} is not a Git commit")
    symbols = {}
    addresses = {}
    for path in git("ls-tree", "-rz", "--name-only", commit, "--", "src").split("\0"):
        if Path(path).suffix not in (".c", ".cc", ".cpp", ".h", ".hpp", ".inc"):
            continue
        for name, obj in markers(path, git("cat-file", "blob", f"{commit}:{path}")):
            address = obj["address"]
            if name in symbols or address in addresses:
                other = addresses.get(address, name)
                raise ValueError(f"{commit}: ambiguous marker: {other} at {symbols[other]['source']} and "
                                 f"{name} at {obj['source']} ({address})")
            symbols[name] = obj
            addresses[address] = name
    require(symbols, f"{commit}: no TOY2 markers in src")
    return symbols


def source_files(root):
    return sorted(p for p in root.rglob("*") if p.suffix in (".cpp", ".h", ".hpp"))


def check_files(root):
    return [root / "tools/generate_regions.py", root / "tests/soul_regions.py"]


def category(obj):
    return "function" if obj["kind"] == "stub" else obj["kind"]


def python_strings(text, path):
    nodes = list(ast.walk(ast.parse(text, filename=str(path))))
    keys = {n.slice for n in nodes if isinstance(n, ast.Subscript) and
            (getattr(n.value, "id", None) or getattr(n.value, "attr", None)) in ("sym", "symbols")}
    lines = text.splitlines(keepends=True)
    offsets = [0]
    for line in lines:
        offsets.append(offsets[-1] + len(line))

    def offset(line, column):
        # AST columns are UTF-8 byte offsets, including for sources with non-ASCII text.
        return offsets[line - 1] + len(lines[line - 1].encode("utf-8")[:column].decode("utf-8"))

    for node in nodes:
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            yield node.value, node in keys, offset(node.lineno, node.col_offset), offset(node.end_lineno, node.end_col_offset)


def references(text, known, path):
    if path.suffix == ".py":
        strings = python_strings(text, path)
    else:
        strings = ((m["string"][1:-1], m["lookup"], *m.span("string")) for m in CPP_USE.finditer(text) if m["string"])
    refs = {}
    for name, lookup, start, end in strings:
        if not lookup and not (re.fullmatch(NAME, name) and ("::" in name or name in known)):
            continue
        location = f"{path.as_posix()}:{text.count(chr(10), 0, start) + 1}"
        require(lookup or "::" in name, f"{location}: ambiguous unqualified game symbol {name!r} outside a lookup")
        require(name in known, f"{location}: unresolved game symbol {name!r}")
        literal = re.fullmatch(r'''[rRuU]?("{3}|'{3}|"|')(?P<name>.*)\1''', text[start:end], re.S)
        require(literal and literal["name"] == name, f"{location}: expected a single, unescaped symbol literal for {name!r}")
        refs[start + literal.start("name"), start + literal.end("name")] = name
    return refs


def source_names(symbols, paths=None):
    if paths is None:
        paths = source_files(ROOT / "src")
    return sorted({n for p in paths for n in references(p.read_text(encoding="utf-8"), symbols, p).values()})


def render(commit, base, names, regions):
    lines = ["// Generated by tools/generate_regions.py from SHA-256-verified original PC executables.",
             f"// toy2-pc-decomp: {commit}; US image base: {base:#010x}",
             "constexpr std::string_view symbol_names[] = {"]
    lines.extend(f'    "{n}",' for n in names)
    lines += ["};", "struct Region {", "    const char* name;", "    const char* sha256;", "    std::uint32_t file_size;",
              "    std::uint32_t rvas[std::size(symbol_names)];", "};", "constexpr Region regions[] = {"]
    for region, digest, size, rvas in regions:
        lines.append(f'    {{"{region}", "{digest}", {size}, {{')
        for i in range(0, len(rvas), 8):
            lines.append("        " + ", ".join(f"0x{r:x}" for r in rvas[i:i + 8]) + ",")
        lines.append("    }},")
    return "\n".join(lines + ["};", ""])


def pin(text):
    match = PIN.search(text)
    require(match, f"{TABLE}: missing decomp commit or US image base")
    return match[1], int(match[2], 16)


def initializer(text, name):
    _, found, rest = text.partition(name + "[] = ")
    require(found and "};" in rest, f"{TABLE}: missing {name} initializer")
    body = rest.split("};", 1)[0] + "}"
    return ast.literal_eval(body.replace("{", "[").replace("}", "]"))


def refresh(repo, target, root=ROOT):
    table = (root / TABLE).read_text(encoding="utf-8")
    current, base = pin(table)
    target = target or current
    names = initializer(table, "symbol_names")
    regions = initializer(table, "regions")
    require([r[0] for r in regions] == REGIONS, f"{TABLE}: expected the 14 regional rows")
    require(names == sorted(set(names)) and all(len(rvas) == len(names) for _, _, _, rvas in regions),
            f"{TABLE}: inconsistent columns")
    require(render(current, base, names, regions) == table, f"{TABLE}: unexpected generated format")
    us, = (row for row in regions if row[0] == "us")
    old = decomp_symbols(repo, current)
    new = old if target == current else decomp_symbols(repo, target)
    for name, rva in zip(names, us[3], strict=True):
        require(name in old and int(old[name]["address"], 16) == base + rva,
                f"{TABLE}: {name} does not match the {current} marker at US {base + rva:#010x}")

    files = source_files(root / "src") + source_files(root / "tests") + check_files(root)
    sources = {}
    referenced = set()
    runtime = set()
    for path in files:
        text = path.read_text(encoding="utf-8")
        refs = references(text, old, path)
        sources[path] = (text, refs)
        referenced.update(refs.values())
        if root / "src" in path.parents:
            runtime.update(refs.values())
    require(runtime == set(names), f"{TABLE}: source/table differ: {sorted(runtime.symmetric_difference(names))}; "
            "regenerate with the original executables for a change in the symbol set")

    by_address = {obj["address"]: name for name, obj in new.items()}
    renames = {}
    for name in sorted(referenced):
        address = old[name]["address"]
        replacement = by_address.get(address)
        if name in new and new[name]["address"] != address:
            raise ValueError(f"{name}: moved from US {address} to {new[name]['address']} in {target}; review the marker")
        require(replacement, f"{name}: unresolved at US {address} in {target} (was {old[name]['source']})")
        require(category(old[name]) == category(new[replacement]), f"{name}: marker changed kind at US {address}")
        if replacement != name:
            require(replacement not in old and re.fullmatch(NAME, replacement),
                    f"{name}: moved or reused name at US {address}: {replacement}; review {new[replacement]['source']}")
            renames[name] = replacement

    changes = {}
    for path, (text, refs) in sources.items():
        updated = text
        for (start, end), name in sorted(refs.items(), reverse=True):
            if name in renames:
                updated = updated[:start] + renames[name] + updated[end:]
        if new is not old:
            references(updated, new, path)
        if updated != text:
            changes[path.relative_to(root)] = (text, updated)
    order = sorted(range(len(names)), key=lambda i: renames.get(names[i], names[i]))
    updated_names = [renames.get(names[i], names[i]) for i in order]
    for row in regions:
        row[3] = [row[3][i] for i in order]
    updated = render(target, base, updated_names, regions)
    if table != updated:
        changes[TABLE] = (table, updated)
    return changes, renames, target, len(names)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--decomp", required=True, type=Path, help="local clone of woodys-workshop/toy2-pc-decomp")
    parser.add_argument("--commit", help="full target commit ID (default: pin in src/regions.inc)")
    parser.add_argument("--patch", action="store_true", help="write a unified diff to stdout; never edit the checkout")
    args = parser.parse_args()
    try:
        changes, renames, target, count = refresh(args.decomp, args.commit)
    except (OSError, ValueError, IndexError, SyntaxError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Symbol check failed: {error}\n")
    for old, new in renames.items():
        print(f"{old} -> {new}", file=sys.stderr)
    if changes and not args.patch:
        parser.exit(1, "Symbol names or commit differ. Use --patch to review the proposed changes.\n")
    for path, (before, after) in changes.items():
        diff = difflib.unified_diff(before.splitlines(True), after.splitlines(True), f"a/{path.as_posix()}", f"b/{path.as_posix()}")
        for line in diff:
            if not line.endswith("\n"):
                line += "\n\\ No newline at end of file\n"
            sys.stdout.buffer.write(line.encode("utf-8"))
    print(f"{count} ASI symbol columns checked against toy2-pc-decomp {target}", file=sys.stderr)


if __name__ == "__main__":
    main()
