#!/usr/bin/env python3
"""Build the x86 ASI and its ZIP with clang-cl, llvm-rc and lld-link."""

import argparse
import os
import re
import shutil
import subprocess
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor
from importlib import import_module
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.apworld import open_apworld
from tools.build_curl import SYSTEM_LIBS, build_curl, build_zlib

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
NAME = "ToyStory2AP"
DEFAULT_APWORLD = ROOT / "toystory2.apworld"


def generate_headers(generated, version, apworld=None):
    path = apworld or DEFAULT_APWORLD
    with open_apworld(path) as (archive, world_version):
        if version and world_version != version:
            mismatch = f"{path}: APWorld {world_version} does not match player {version}"
            if apworld is None:
                raise ValueError(f"{mismatch}; use --apworld PATH for an alternate build")
            print(f"Warning: {mismatch}", file=sys.stderr)
        generated.mkdir(parents=True, exist_ok=True)
        for tool, header in (("convert-npcs", "npc_placements.inc"), ("convert-routes", "skip_video_routes.inc")):
            text = import_module(f"tools.{tool}").header(archive)
            (generated / header).write_text(text, encoding="utf-8", newline="\n")


def run_win32_tests(work, compiler, linker, compiled, libraries):
    def run(*command):
        subprocess.run(command, cwd=work, check=True)

    prefix = work / "wineprefix"
    runner = [] if os.name == "nt" else ["wine"]
    env = None
    if runner:
        env = os.environ.copy()
        env["WINEPREFIX"] = str(prefix)
        overrides = env.get("WINEDLLOVERRIDES", "")
        env["WINEDLLOVERRIDES"] = (overrides + ";" if overrides else "") + "winemenubuilder.exe=d"

    tests = ROOT / "tests"
    fixture = tests / "fixtures/slot-data.json"
    shutil.copyfile(fixture, work / fixture.name)
    objects = {obj.stem: obj for obj in compiled}
    programs = {
        "config": [objects["config"]],
        "state": [objects["state"]],
        "overlay_font": [objects["overlay_font"]],
        "video_panel": [],
        "network": [obj for obj in compiled if obj.stem != "network"],
        "startup": [obj for obj in compiled if obj.stem != "game"],
    }
    try:
        if runner:
            subprocess.run([*runner, "wineboot"], env=env, check=True, timeout=600)  # Create the prefix outside a test's limit.
        for name, inputs in programs.items():
            test = f"{name}_test.obj"
            run(*compiler, "/UNDEBUG", "/c", tests / f"{name}.cpp", f"/Fo{test}")
            run(*linker, "/subsystem:console", f"/out:{name}.exe", test, *inputs, *libraries)
            args = [fixture.name] if name == "network" else []
            print(f"Win32: {name}", flush=True)
            subprocess.run([*runner, work / f"{name}.exe", *args], cwd=work, env=env, check=True, timeout=60)
    finally:
        if env is not None and prefix.is_dir():
            subprocess.run([env.get("WINESERVER", "wineserver"), "-k"], env=env)
    print("All Win32 tests passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path, metavar="SDK_DIR",
                        help="x86 xwin SDK directory: crt/{include,lib/x86} and sdk/{include/{ucrt,shared,um},lib/{ucrt,um}/x86}")
    parser.add_argument("--apworld", type=Path, metavar="PATH",
                        help="local Toy Story 2 APWorld (default: toystory2.apworld in the repository root)")
    parser.add_argument("--curl-archive", type=Path, help="local pinned curl release ZIP for an offline build")
    parser.add_argument("--zlib-archive", type=Path, help="local pinned zlib release ZIP for an offline build")
    parser.add_argument("--win32-tests", action="store_true", help="build and run the Win32 tests (requires Wine and a display on Linux)")
    parser.add_argument("-j", "--jobs", type=int, default=min(4, os.cpu_count() or 1), help="parallel compilations")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("jobs must be positive")
    sdk = args.sdk.resolve()
    if not (sdk / "crt/lib/x86/libcmt.lib").is_file():
        parser.error(f"missing x86 MSVC SDK libraries in {sdk}")

    version_header = (ROOT / "src/version.h").read_text(encoding="ascii")
    match = re.search(r'^#define TS2AP_VERSION "(\d+\.\d+\.\d+)"$', version_header, re.MULTILINE)
    if not match:
        parser.error('expected TS2AP_VERSION in src/version.h to be "MAJOR.MINOR.PATCH"')
    version = match.group(1)
    generated = BUILD / "generated"
    try:
        generate_headers(generated, version, args.apworld)
    except (KeyError, OSError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Cannot generate APWorld headers: {error}\n")

    try:
        curl_include, curl_library = build_curl(sdk, args.jobs, args.curl_archive)
        zlib_include, zlib_library = build_zlib(sdk, args.jobs, args.zlib_archive)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Cannot build static dependencies: {error}\n")

    scripts = BUILD / "scripts"
    objects = BUILD / "obj"
    scripts.mkdir(parents=True, exist_ok=True)
    objects.mkdir(exist_ok=True)
    output = scripts / f"{NAME}.asi"

    compiler = ["clang-cl", "--target=i686-pc-windows-msvc", "/X", "/std:c++17", "/EHsc", "/MT", "/O2",
                "/DNDEBUG", "/D_WIN32_WINNT=0x0602",  # Windows 8: MSVC's static C++ standard library imports its functions
                "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX=", "/DCURL_STATICLIB"]
    compiler += [f"/I{path}" for path in (ROOT / "third_party", generated, curl_include, zlib_include)]
    for include in ("crt/include", "sdk/include/ucrt", "sdk/include/shared", "sdk/include/um"):
        compiler += ["/imsvc", sdk / include]
    linker = ["lld-link", "/machine:x86", "/opt:ref", "/opt:icf", "/nodefaultlib:libucrt.lib", "/defaultlib:ucrt.lib"]
    for library in ("crt/lib/x86", "sdk/lib/ucrt/x86", "sdk/lib/um/x86"):
        linker.append(f"/libpath:{sdk / library}")

    resource = objects / "version.res"
    subprocess.run(["llvm-rc", "/I", sdk / "sdk/include/um", "/I", sdk / "sdk/include/shared",
                    "/d", f"TS2AP_VERSION_NUMBERS={version.replace('.', ',')},0", "/fo", resource, "version.rc"],
                   cwd=ROOT / "src", check=True)

    def compile_source(source):
        obj = objects / (source.stem + ".obj")
        print(f"Compiling {source.name}", flush=True)
        subprocess.run([*compiler, "/c", source.relative_to(ROOT), f"/Fo{obj}"], cwd=ROOT, check=True)
        return obj

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        compiled = list(pool.map(compile_source, sorted((ROOT / "src").glob("*.cpp"))))
    libraries = [curl_library, zlib_library, *SYSTEM_LIBS, "kernel32.lib", "user32.lib", "gdi32.lib", "shell32.lib"]
    if args.win32_tests:
        with TemporaryDirectory(prefix="ts2-ap-win32-") as directory:
            run_win32_tests(Path(directory), compiler, linker, compiled, libraries)
    # Embed common PE metadata when linking
    subprocess.run([*linker, "/dll", "/noimplib", f"/out:{output}", "/release",
                    "/debug", f"/pdb:{objects / NAME}.pdb", f"/pdbaltpath:{NAME}.pdb", "/ignore:4099",
                    *compiled, resource, *libraries], cwd=ROOT, check=True)
    config = shutil.copyfile(ROOT / f"scripts/{NAME}.ini", scripts / f"{NAME}.ini")
    archive = BUILD / f"{NAME}.zip"
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as package:
        package.write(output, f"scripts/{NAME}.asi")
        package.write(config, f"scripts/{NAME}.ini")
    print(f"Built {output}\nPackaged {archive}")


if __name__ == "__main__":
    main()
