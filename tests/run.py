#!/usr/bin/env python3
"""Run the offline host regressions with Python 3.10+, a POSIX C++17 compiler, ar and zlib."""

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
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from build import generate_headers


def run_tests(work, cxx, apworld):
    env = {**os.environ, "TMPDIR": str(work), "PYTHONDONTWRITEBYTECODE": "1",
           "TS2_TEST_APWORLD": str(apworld or "")}

    def run(*command):
        subprocess.run(command, cwd=work, env=env, check=True)

    flags = ["-std=c++17", "-pthread", "-UNDEBUG", "-D__cdecl=", "-I", ROOT / "third_party"]

    print("Python: unit tests", flush=True)
    run(sys.executable, "-m", "unittest", "discover", "-s", TESTS)

    if apworld:
        print("APWorld contract: options, item and location IDs, and room fixtures", flush=True)
        run(sys.executable, TESTS / "contract.py", apworld)
        generate_headers(work, None, apworld)
        print("C++: src/skip_videos.cpp with the APWorld's routes", flush=True)
        run(cxx, *flags, "-I", work, "-fsyntax-only", ROOT / "src/skip_videos.cpp")

    # Each test links the client units it does not mock.
    units = ["permessage_deflate", "slot", "state", "commands", "missions", "skip_videos", "souls"]
    for unit in units:
        print(f"C++: src/{unit}.cpp", flush=True)
        # The command test asserts the texts of the bundled routes. The souls test places the NPCs at the APWorld's spots.
        include = work if apworld and unit == "souls" else TESTS / "fixtures"
        run(cxx, *flags, "-I", include, "-c", ROOT / "src" / (unit + ".cpp"), "-o", unit + ".o")
    run("ar", "rcs", "client.a", *(unit + ".o" for unit in units))

    tests = ["websocket_frames", "permessage_deflate", "slot", "state", "commands", "missions", "overlay", "hints",
             "extra_buttons", "moves", "coins", "collectibles", "progress"]
    if apworld:
        tests.append("souls")
    for name in tests:
        print(f"C++: {name}", flush=True)
        run(cxx, *flags, TESTS / (name + ".cpp"), "client.a", "-lz", "-o", work / name)
        run(work / name, TESTS / "fixtures/slot-data.json")
    if not apworld:
        print("Supply --apworld PATH for the APWorld contract, its route table and the Souls/NPC checks.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"),
                        help="host GCC or Clang executable (default: $CXX or c++)")
    parser.add_argument("--apworld", type=Path,
                        help="check the local APWorld's options, IDs and room fixtures, compile its routes and test its Souls/NPC placements")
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
