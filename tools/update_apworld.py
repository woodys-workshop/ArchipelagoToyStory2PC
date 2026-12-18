#!/usr/bin/env python3
"""Update the client to a new Toy Story 2 APWorld, or stop at a change that the client has to follow."""

import argparse
import difflib
import hashlib
from importlib import import_module
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from zipfile import BadZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests"))
from apworld import open_apworld
from contract import option_lines, read_modules, read_options
from generate_coin_map import world_rows

ARCHIVE = ROOT / "toystory2.apworld"
PACKAGE = ROOT / "build/ToyStory2AP.zip"
UNCHANGED = "Nothing was changed."
AGAIN = "then run this script again"
# Members whose changed lines a person has to read: the PS1 connector, which the PC client mirrors, and the launcher.
TO_READ = ("docs/ts2.lua", "ts2_client.py", "pc_launcher.py")
# Runs beside the new archive's pc_launcher.py: install the player ZIP into a game folder and fill in a room.
LAUNCHER = """
import sys
import pc_launcher
exe = "game/toy2.exe"
pc_launcher.install_part(exe, "ToyStory2AP", data=open(sys.argv[1], "rb").read(), version="check")
room = pc_launcher.ini_values("wss://example.invalid:38281", "Buzz", "secret")
pc_launcher.write_ini(exe, room)
assert pc_launcher.read_ini(exe) == {key.lower(): value for key, value in room.items()}, "the INI does not hold the room"
"""


def stop(message):
    sys.exit(f"STOP: {message}")


def run(failure, *command, cwd=ROOT, **env):
    """Return the output of a command. If it fails, print the output and stop with the failure text."""
    result = subprocess.run(command, cwd=cwd, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1", **env},
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode:
        print(result.stdout, end="")
        stop(failure)
    return result.stdout


def read(path):
    """What the client's build and checks take from an archive."""
    try:
        modules, world, version = read_modules(path)
        options, keys = read_options(modules["options"], world)
        with open_apworld(path) as (archive, _):
            members = {name.removeprefix("toystory2/"): archive.read(name) for name in archive.namelist()}
            routes = list(import_module("convert-routes").routes(archive))
            npcs = import_module("convert-npcs").header(archive)
        coins = world_rows(path)
    except (BadZipFile, KeyError, OSError, ValueError) as error:
        stop(f"the tools cannot read {path}: {error}\n{UNCHANGED} If the options, the route table, the NPC placements or the "
             f"coin rows have another format, adapt the tool that reads them and the code that uses its output, {AGAIN}. "
             f"The tools then have to read {ARCHIVE.name} in the repository root as well.")
    return SimpleNamespace(version=version, options=option_lines(options, keys), members=members, routes=routes,
                           npcs=npcs, coins=coins)


def changed_lines(old, new):
    """The hunks of a diff without context."""
    return list(difflib.unified_diff(old, new, lineterm="", n=0))[2:]


def report(old, new):
    """Print what differs between two archives."""
    names = sorted(name for name in old.members.keys() | new.members.keys() if old.members.get(name) != new.members.get(name))
    print(f"APWorld {old.version} -> {new.version}, changed members: {', '.join(names) or 'none'}")
    for line in changed_lines(old.options, new.options):
        if line[0] in "+-":
            print(f"NOTE: option {line}")
    if [row[0] for row in old.routes] != [row[0] for row in new.routes]:
        print("NOTE: the route table has other rows: /explain and /skipvideos change")
    elif old.routes != new.routes:
        rows = sum(a != b for a, b in zip(old.routes, new.routes))
        print(f"NOTE: the route table has another text in {rows} of {len(new.routes)} rows: /explain and /skipvideos change")
    for name in TO_READ:
        before = old.members.get(name, b"").decode("utf-8", "replace").splitlines()
        after = new.members.get(name, b"").decode("utf-8", "replace").splitlines()
        hunks = changed_lines(before, after)
        if hunks:
            print(f"NOTE: changed lines to read in {name}: {sum(line[0] in '+-' for line in hunks)}")
            print("\n".join("    " + line for line in hunks))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apworld", type=Path, help="the new Toy Story 2 APWorld")
    parser.add_argument("sdk", type=Path, metavar="SDK_DIR", help="x86 xwin SDK directory for build.py")
    parser.add_argument("--game-data", type=Path, metavar="DIR",
                        help="the game's data directory, to check src/coin_map.hpp against the coin rows and the levels")
    parser.add_argument("--npcs-tested", action="store_true",
                        help="accept changed NPC placements after an NPC Shuffle test in the game")
    args = parser.parse_args()
    path = args.apworld.resolve()
    for archive in (path, ARCHIVE):
        if not archive.is_file():
            parser.error(f"{archive} does not exist. The new APWorld is compared with {ARCHIVE.name} in the repository root.")
    for directory in (args.sdk, args.game_data):
        if directory and not directory.is_dir():
            parser.error(f"{directory} is not a directory")

    data = path.read_bytes()
    if data == ARCHIVE.read_bytes():
        stop(f"{ARCHIVE.name} in the repository root has the same content as {path}, so there is no previous archive to "
             f"compare it with.\n{UNCHANGED} If this script has already run through with this archive, only the commands "
             f"that it printed are left to run. Otherwise put the previous release's archive in the root, {AGAIN}.")
    summary = run("the contract checker does not accept this archive, in the part that it names.\n"
                  f'{UNCHANGED} For a changed contract, follow "Checking APWorld changes" in README.md, {AGAIN}.',
                  sys.executable, ROOT / "tests/contract.py", path)
    print(summary.splitlines()[0])
    old, new = read(ARCHIVE), read(path)
    report(old, new)

    if not re.fullmatch(r"\d+\.\d+\.\d+", str(new.version)):
        stop(f"the APWorld's version is {new.version}. The client version and the release tag need MAJOR.MINOR.PATCH.\n"
             f"{UNCHANGED} For a build without a release, pass this archive to build.py with --apworld.")
    if old.npcs != new.npcs:
        if not args.npcs_tested:
            stop("the NPC placements changed (REX_HIDE_DATA or TS2N_DATA in docs/ts2.lua). The client takes them from the "
                 f"archive, so only the game shows that the NPCs stand right.\n{UNCHANGED} Build with --apworld {path}, test "
                 f"NPC Shuffle in the game, {AGAIN} with --npcs-tested.")
        print("NOTE: the NPC placements changed. --npcs-tested states that NPC Shuffle was tested with them")
    if args.game_data:
        run(f"the coin map check fails for the coin rows of this APWorld and the levels in {args.game_data}.\n{UNCHANGED} "
            "If the coin map differs, a coin would send another location: regenerate the map without --check, test the "
            f"coins in the game, {AGAIN}. A KeyError names a level file that the directory lacks.",
            sys.executable, ROOT / "tools/generate_coin_map.py", path, args.game_data.resolve(), "--check")
    elif old.coins != new.coins:
        stop(f"the coin rows of logic_data.py changed, and src/coin_map.hpp maps the game's coins to them.\n{UNCHANGED} "
             "Run this script with --game-data DIR to check the map against the game's levels.")

    # Every check has passed. Nothing is written before this line.
    header = ROOT / "src/version.h"
    text = re.sub(r'(TS2AP_VERSION ")[^"]*', rf"\g<1>{new.version}", header.read_text(encoding="ascii"))
    header.write_text(text, encoding="ascii", newline="\n")
    written = "This script wrote src/version.h."
    print("Running the host suite with the new archive", flush=True)
    run(f"the host suite fails.\n{written} Correct the cause, {AGAIN}.",
        sys.executable, ROOT / "tests/run.py", "--apworld", path)
    print("Building with the Win32 tests", flush=True)
    run(f"the build or a Win32 test fails.\n{written} Correct the cause, {AGAIN}.",
        sys.executable, ROOT / "build.py", args.sdk.resolve(), "--apworld", path, "--win32-tests")
    with TemporaryDirectory(prefix="ts2-ap-launcher-") as directory:
        work = Path(directory)
        (work / "pc_launcher.py").write_bytes(new.members.get("pc_launcher.py", b""))
        # The launcher records what it installed in the home directory.
        run(f"the APWorld's launcher did not install {PACKAGE.name} and fill in a room.\n{written} If pc_launcher.py "
            "refuses the ZIP or the INI, their layout has to follow it. If its functions are not the ones that LAUNCHER "
            "calls in this script, adapt that check. Then run this script again.",
            sys.executable, "-E", "-c", LAUNCHER, PACKAGE, cwd=work, HOME=directory)
    # Last, so that a run that failed above leaves the previous archive for the next comparison.
    ARCHIVE.write_bytes(data)

    print(f"Built {PACKAGE.relative_to(ROOT)} (SHA-256 {hashlib.sha256(PACKAGE.read_bytes()).hexdigest()}). "
          "The APWorld's launcher installs it.")
    print("To release, from the repository root:")
    print(f'  git commit -m "chore: bump client version to {new.version}" src/version.h')
    print("  git push")
    print(f'  gh release create v{new.version} {PACKAGE.relative_to(ROOT)} --title v{new.version} '
          f'--notes "Built with Toy Story 2 APWorld {new.version} (SHA-256 {hashlib.sha256(data).hexdigest()})."')
    print(f'If release v{new.version} exists already, add the "Built with" sentence to its notes and replace its ZIP:')
    print(f"  gh release upload v{new.version} {PACKAGE.relative_to(ROOT)} --clobber")


if __name__ == "__main__":
    main()
