#!/usr/bin/env python3
"""Run the offline host regressions with Python 3.10+, a POSIX C++17 compiler and zlib."""

import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent


def run_tests(work, cxx, apworld):
    env = {**os.environ, "TMPDIR": str(work), "PYTHONDONTWRITEBYTECODE": "1",
           "TS2_TEST_APWORLD": str(apworld or "")}

    def run(*command):
        subprocess.run(command, cwd=work, env=env, check=True)

    def cpp(name, *units, flags=(), libs=(), args=()):
        print(f"  {name}", flush=True)
        binary = work / name
        sources = [ROOT / "src" / (unit + ".cpp") for unit in units]
        run(cxx, "-std=c++17", "-pthread", "-UNDEBUG", "-I", ROOT / "third_party", *flags,
            TESTS / (name + ".cpp"), *sources, *libs, "-o", binary)
        run(binary, *args)

    print("Python: unit tests", flush=True)
    run(sys.executable, "-m", "unittest", "discover", "-s", TESTS)

    data_include = ["-I", work if apworld else TESTS / "fixtures"]
    if apworld:
        print("APWorld contract: options, item and location IDs, and room fixtures", flush=True)
        run(sys.executable, TESTS / "contract.py", apworld)
        run(sys.executable, ROOT / "tools/convert-routes.py", apworld, work / "skip_video_routes.inc")
        run(sys.executable, ROOT / "tools/convert-rex.py", apworld, work / "rex_placements.inc")

    print("C++: WebSocket frames and per-message compression", flush=True)
    cpp("websocket_frames")
    cpp("permessage_deflate", "permessage_deflate", libs=["-lz"])
    print("C++: slot validation and profile persistence", flush=True)
    cpp("slot", "slot", args=[TESTS / "fixtures/slot-data.json"])
    cpp("state", "state")
    print("C++: F8 room commands", flush=True)
    cpp("commands", "commands", "state", "missions", "skip_videos", flags=data_include)
    print("C++ mock gameplay: missions, overlay, hints menu and extra buttons", flush=True)
    cpp("missions", "missions", "state")
    cpp("overlay", flags=["-D__cdecl="])
    cpp("hints", "missions", "state")
    cpp("extra_buttons")
    print("C++ mock gameplay: one-shot claims, coin bundles and life pickups", flush=True)
    cpp("moves", "state", "missions", flags=["-D__cdecl="])
    cpp("coins", "state", "missions")
    cpp("collectibles", "state", "missions")
    print("C++ mock gameplay: save binding and level selector", flush=True)
    cpp("progress", "state", "missions", "souls", flags=data_include)

    if apworld:
        print("C++ mock gameplay: Souls and Rex placements", flush=True)
        cpp("souls", "souls", "state", "missions", flags=data_include)
    else:
        print("F8 commands used the bundled route fixture. Supply --apworld PATH for the APWorld contract and Souls/Rex checks.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        "Add --win32-tests to the build.py command to run tests/config.cpp (INI), tests/network.cpp (room worker), "
        "tests/startup.cpp (hook installation), tests/video_panel.cpp (F8 window), tests/overlay_font.cpp (HUD font masks) "
        "and tests/state.cpp (also run on POSIX). tests/soul_regions.py checks original regional executables against their symbol tables."))
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"),
                        help="host GCC or Clang executable (default: $CXX or c++)")
    parser.add_argument("--apworld", type=Path,
                        help="check the local APWorld's options, IDs and room fixtures, and test its command routes and Souls/Rex placements")
    args = parser.parse_args()
    cxx = shutil.which(args.cxx)
    if not cxx:
        parser.error(f"C++ compiler not found: {args.cxx}")
    try:
        with TemporaryDirectory(prefix="ts2-ap-tests-") as directory:
            run_tests(Path(directory), os.path.abspath(cxx), args.apworld.resolve() if args.apworld else None)
    except subprocess.CalledProcessError as error:
        parser.exit(1, f"Failed ({error.returncode}): {shlex.join(map(str, error.cmd))}\n")
    except OSError as error:
        parser.exit(1, f"Test run failed: {error}\n")
    print("All selected tests passed.")


if __name__ == "__main__":
    main()
