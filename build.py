#!/usr/bin/env python3
"""Build the x86 ASI and player ZIP with clang-cl and an xwin SDK, or in an x86 MSVC prompt."""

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
from tools.symbol_names import TABLE, initializer

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
DEFAULT_APWORLD = ROOT / "toystory2.apworld"


def generate_headers(generated, version, apworld=None):
    path = apworld or DEFAULT_APWORLD
    with open_apworld(path) as (archive, world_version):
        if world_version != version:
            mismatch = f"{path}: APWorld {world_version} does not match player {version}"
            if apworld is None:
                raise ValueError(f"{mismatch}; use --apworld PATH for an alternate build")
            print(f"Warning: {mismatch}", file=sys.stderr)
        generated.mkdir(parents=True, exist_ok=True)
        for tool, header in (("convert-rex", "rex_placements.inc"), ("convert-routes", "skip_video_routes.inc")):
            text = import_module(f"tools.{tool}").header(archive)
            (generated / header).write_text(text, encoding="utf-8", newline="\n")


def package_player(archive, entries):
    # Read every input before opening the ZIP, so that a missing one leaves the previous ZIP in place.
    members = [(name, path.read_bytes()) for name, path in entries]
    with zipfile.ZipFile(archive, "w") as package:
        for name, data in members:
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            package.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED)


def run_win32_tests(work, compiler, linker, compiled, libraries):
    def run(*command):
        subprocess.run(command, cwd=work, check=True)

    def compile_source(source, *flags):
        obj = source.stem + "_test.obj"
        run(*compiler, "/UNDEBUG", *flags, "/c", source, f"/Fo{obj}")
        return obj

    prefix = work / "wineprefix"
    runner = [] if os.name == "nt" else ["wine"]
    env = None
    if runner:
        env = os.environ.copy()
        env["WINEPREFIX"] = str(prefix)
        overrides = env.get("WINEDLLOVERRIDES", "")
        env["WINEDLLOVERRIDES"] = (overrides + ";" if overrides else "") + "winemenubuilder.exe=d"

    def execute(name, *args):
        print(f"Win32: {name}", flush=True)
        subprocess.run([*runner, work / f"{name}.exe", *args], cwd=work, env=env, check=True, timeout=60)

    tests = ROOT / "tests"
    fixture = tests / "fixtures/slot-data.json"
    shutil.copyfile(fixture, work / fixture.name)
    objects = {obj.stem: obj for obj in compiled}
    programs = {
        "config": [objects["config"]],
        "state": [objects["state"]],
        "overlay_font": [objects["overlay_font"]],
        "video_panel": [objects["skip_videos"]],
        "network": [obj for obj in compiled if obj.stem != "network"],
    }
    try:
        for name, inputs in programs.items():
            test = compile_source(tests / f"{name}.cpp")
            run(*linker, "/subsystem:console", f"/out:{name}.exe", test, *inputs, *libraries)
            args = [fixture.name] if name == "network" else []
            execute(name, *args)

        # startup.cpp supplies game.cpp and calls the installer explicitly from a same-size, unknown host EXE.
        entry = compile_source(ROOT / "src/entry.cpp", "/DDllMain=unused_entry")
        client = [obj for obj in compiled if obj.stem not in ("game", "entry")]
        run(*linker, "/dll", "/out:startup.dll", "/implib:startup.lib", compile_source(tests / "startup.cpp"), entry, *client, *libraries)
        host = work / "startup_host.cpp"
        host.write_text('extern "C" __declspec(dllimport) int __cdecl startup_tests();\nint main() { return startup_tests(); }\n')
        run(*linker, "/subsystem:console", "/out:startup.exe", compile_source(host), "startup.lib")
        regions = initializer((ROOT / TABLE).read_text(encoding="utf-8"), "regions")
        with (work / "startup.exe").open("ab") as exe:
            host_size = exe.tell()
            exe.truncate(min(size for _, _, size, _ in regions if size >= host_size))
        execute("startup")
    finally:
        if env is not None and prefix.is_dir():
            subprocess.run([env.get("WINESERVER", "wineserver"), "-k"], env=env)
    print("All Win32 tests passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", nargs="?" if os.name == "nt" else None, type=Path, metavar="SDK_DIR",
                        help="x86 xwin SDK directory (omit in an x86 Native Tools Command Prompt for Visual Studio)")
    parser.add_argument("--apworld", type=Path, metavar="PATH",
                        help="local Toy Story 2 APWorld (default: toystory2.apworld in the repository root)")
    parser.add_argument("--curl-archive", type=Path, help="local pinned curl release ZIP for an offline build")
    parser.add_argument("--zlib-archive", type=Path, help="local pinned zlib release ZIP for an offline build")
    parser.add_argument("--win32-tests", action="store_true", help="build and run the Win32 tests (requires Wine and a display on Linux)")
    parser.add_argument("-j", "--jobs", type=int, default=min(4, os.cpu_count() or 1), help="parallel compilations")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("jobs must be positive")
    sdk = args.sdk.resolve() if args.sdk else None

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
    output = scripts / "ToyStory2AP.asi"

    flags = ["/nologo", "/std:c++17", "/EHsc", "/MT", "/O2", "/utf-8", "/DNDEBUG", "/DNOMINMAX=",
             "/DWIN32_LEAN_AND_MEAN", "/D_WIN32_WINNT=0x0602", "/DCURL_STATICLIB",
             f"/I{ROOT / 'third_party'}", f"/I{generated}", f"/I{curl_include}", f"/I{zlib_include}"]
    link_flags = ["/nologo", "/machine:x86", "/incremental:no", "/opt:ref", "/opt:icf"]
    dll_flags = ["/dll", f"/out:{output}"]
    if sdk is None:
        compiler = ["cl", *flags]
        linker = ["link", *link_flags]
        rc = ["rc"]
    else:
        compiler = ["clang-cl", "--target=i686-pc-windows-msvc", "/X", *flags]
        for include in ("crt/include", "sdk/include/ucrt", "sdk/include/shared", "sdk/include/um"):
            compiler += ["/imsvc", str(sdk / include)]
        linker = ["lld-link", *link_flags, "/timestamp:0"]
        dll_flags.append("/noimplib")
        for library in ("crt/lib/x86", "sdk/lib/ucrt/x86", "sdk/lib/um/x86"):
            linker.append(f"/libpath:{sdk / library}")
        rc = ["llvm-rc", "/I", sdk / "sdk/include/um", "/I", sdk / "sdk/include/shared"]

    resource = objects / "version.res"
    subprocess.run([*rc, "/d", f"TS2AP_VERSION_NUMBERS={version.replace('.', ',')},0", "/fo", resource, "version.rc"],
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
    subprocess.run([*linker, *dll_flags, *compiled, resource, *libraries], cwd=ROOT, check=True)
    config = shutil.copyfile(ROOT / "scripts/ToyStory2AP.ini", scripts / "ToyStory2AP.ini")
    archive = BUILD / "ToyStory2AP.zip"
    package_player(archive, [("scripts/ToyStory2AP.asi", output), ("scripts/ToyStory2AP.ini", config)])
    print(f"Built {output}\nPackaged {archive}")


if __name__ == "__main__":
    main()
