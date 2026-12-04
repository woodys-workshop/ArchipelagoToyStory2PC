# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone==5.0.9", "pefile==2024.8.26"]
# ///
"""Regenerate or check src/regions.inc from a pinned decomp, original executables and regional symbol tables."""

import argparse
import hashlib
import json
import re
import struct
import subprocess
from pathlib import Path

import capstone
import pefile

from symbol_names import (REGIONS, ROOT, TABLE, category, check_files, decomp_symbols, pin, render,
                          require, source_files, source_names)


def u32(data, at):
    return struct.unpack_from("<I", data, at)[0]


class Original:
    def __init__(self, raw, region, us, table, ported_addresses=None):
        self.region = region
        self.size = len(raw)
        self.pe = pefile.PE(data=raw, fast_load=True)
        pe = self.pe.OPTIONAL_HEADER
        self.base = pe.ImageBase
        self.text_rva = pe.BaseOfCode
        text = self.pe.get_section_by_rva(self.text_rva)
        require(self.pe.FILE_HEADER.Machine == 0x14c and pe.Magic == 0x10b and
                text.Name.rstrip(b"\0") == b".text" and text.SizeOfRawData == pe.SizeOfCode and
                pe.SizeOfStackReserve == 0x100000, f"{region}: unexpected PE code or stack")
        self.code = text.get_data()
        self.cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.us = us
        self.symbols = {}
        blocks = [tuple(int(b[k], 16) for k in ("first", "last", "address")) for b in table.get("blocks", [])]
        require(all(lo <= hi and (i == 0 or blocks[i - 1][1] < lo) for i, (lo, hi, _) in enumerate(blocks)),
                f"{region}: overlapping or unordered symbol blocks")
        for name, obj in us.items():
            value = int(obj["address"], 16)
            if region == "us":
                self.symbols[name] = value
            elif ported_addresses is None or value in ported_addresses:
                for lo, hi, target in blocks:
                    if lo <= value <= hi:
                        self.symbols[name] = target + value - lo
                        break
        require(len(set(self.symbols.values())) == len(self.symbols), f"{region}: ambiguous regional symbol addresses")
        self.derived = {}
        self.operand_only = []

    def at(self, va, size):
        return self.pe.get_data(va - self.base, size)

    def unique(self, pattern):
        signature = b"".join(b"." if b == "?" else re.escape(bytes.fromhex(b)) for b in pattern.split())
        matches = list(re.finditer(b"(?=(" + signature + b"))", self.code, re.DOTALL))
        require(len(matches) == 1, f"{self.region}: {len(matches)} matches for {pattern}")
        return self.base + self.text_rva + matches[0].start()

    def target(self, va):
        ins = self.at(va, 5)
        require(ins[:1] == b"\xe8", f"{self.region}: no direct call at {va:#x}")
        return (va + 5 + u32(ins, 1)) & 0xffffffff

    def calls_to(self, address):
        start = self.base + self.text_rva
        return [start + m.start() for m in re.finditer(b"\xe8", self.code) if m.start() + 5 <= len(self.code)
                and (start + m.start() + 5 + u32(self.code, m.start() + 1)) & 0xffffffff == address]

    def owner(self, va):
        return max((p, n) for n, p in self.symbols.items() if p <= va and self.us[n]["kind"] != "global")[1]

    def record_global(self, name, address, source):
        require(name in self.us and self.us[name]["kind"] == "global", f"{self.region}: no decomp global for {name} ({source})")
        require(self.symbols.get(name, address) == address, f"{self.region}: {name} disagrees with {source}")
        if name not in self.symbols:
            require(address not in self.symbols.values(), f"{self.region}: {name} from {source} overlaps another symbol")
            self.operand_only.append(name)
        self.symbols[name] = address
        self.derived[name] = source

    def check_map(self):
        select = self.unique("89 2D ? ? ? ? 4D 66 89 2D ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? 8B 44 24 30")
        require(self.owner(select) == "Toy2::LevelSelect::Tick", "unexpected map cursor stores")
        self.record_global("Toy2::LevelSelect::g_levelSelectCursor", u32(self.at(select, 13), 2), "LevelSelect::Tick cursor store")
        self.record_global("Toy2::g_levelIndex", u32(self.at(select, 14), 10), "LevelSelect::Tick story-index store")
        require(self.target(select + 14) == self.symbols["AudioManager::FlushSoundVoices"] and
                self.target(select + 19) == self.symbols["AudioManager::StopAndWait"], "unexpected map exit calls")
        table_load = self.unique("56 57 33 FF 33 F6 B9 ? ? ? ? 8B 11 33 C0 8A 82 ? ? ? ? 85 C0")
        require(table_load == self.symbols["Toy2::ComputeTokenProgress"], "unexpected map progress function")
        table = u32(self.at(table_load, 11), 7)
        self.record_global("Toy2::g_levelFileConversion", table, "ComputeTokenProgress map-order operand")
        require(struct.unpack("<16i", self.at(table, 64)) == (1, 2, 6, 4, 5, 3, 7, 8, 9, 10, 11, 12, 13, 14, 15, -1),
                f"{self.region}: unexpected file order")

    def check_title(self):
        start = self.unique("66 89 3D ? ? ? ? 68 ? ? ? ? E8 ? ? ? ? 68 ? ? ? ? E8 ? ? ? ? 83 C4 08 89 1D ? ? ? ? 89 1D ? ? ? ? E8")
        require(self.owner(start) == "Toy2::Run" and self.target(start + 12) == self.symbols["SaveManager::InitProgressData"] and
                self.target(start + 22) == self.symbols["SaveManager::LoadProgressData"], f"{self.region}: title reset")
        data = self.at(start, 42)
        require(u32(data, 8) == u32(data, 18) == self.symbols["SaveManager::g_save0Data"], "title save arguments")
        self.record_global("Toy2::g_pastInitialBoot", u32(data, 3), "Run title reset: mov word ptr [pastInitialBoot],di")
        self.record_global("Toy2::g_saveLoaded", u32(data, 38), "Run title reset: mov dword ptr [saveLoaded],ebx")
        draw = self.symbols["Toy2::MainMenu::Draw"]
        choice = self.at(draw + 0x112, 10)
        next_screen = u32(choice, 2)
        require(choice[:2] == b"\xc7\x05" and u32(choice, 6) == 2 and
                self.at(draw + 0x349, 5) == b"\xa1" + choice[2:6], f"{self.region}: title choice and return disagree")
        self.record_global("Toy2::MainMenu::g_nextScreen", next_screen, "MainMenu::Draw first choice store and return value")

    def check_records(self):
        camera = self.at(self.symbols["Toy2::LevelSelect::Tick"] + 0x21f, 6)
        pickups = self.at(self.symbols["Toy2::Collectables::Interactions"] + 0x1e7, 6)
        require(camera[:2] == b"\x8b\x3d" and pickups[:2] == b"\x8b\x35", f"{self.region}: level-record loads")
        records = u32(camera, 2) - 2 * 4
        require(u32(pickups, 2) == records + 63 * 4, f"{self.region}: record 2 and 63 disagree")
        self.record_global("Toy2::Levels::g_recordData", records, "LevelSelect::Tick record 2; Collectables::Interactions record 63")

    def check_toy_hud(self):
        compare = self.unique("8B 0D ? ? ? ? 3B CB 75 ? 39 1D ? ? ? ? 74 ? 68 ? ? ? ? 6A FB E8")
        reset = self.unique("89 1D ? ? ? ? 89 1D ? ? ? ? 89 3D ? ? ? ? C7 05 ? ? ? ? 84 03 00 00")
        cache = u32(self.at(compare, 16), 12)
        count = self.symbols["Toy2::g_collectionCount"]
        require(self.owner(compare) == "Toy2::RenderHUD" and self.owner(reset) == "Toy2::EnterLevel" and
                u32(self.at(compare, 6), 2) == u32(self.at(reset, 6), 2) == count and
                u32(self.at(reset, 12), 8) == cache, f"{self.region}: toy HUD sound guard and level reset disagree")
        self.record_global("Toy2::g_unk830E38", cache, "RenderHUD five-toy sound guard and EnterLevel prior-count reset")

    def check_controller(self):
        poll = self.unique("39 3D ? ? ? ? 0F 84 ? ? ? ? A1 ? ? ? ? 50 8B 08 FF 51 64")
        sample = self.unique("A1 ? ? ? ? 68 ? ? ? ? 6A 50 50 8B 08 FF 51 24 85 C0 74 0B")
        bindings = self.unique("B9 ? ? ? ? 8B 31 81 FE 00 04 00 00 7C 15 81 FE 1F 04 00 00 7D 0D "
                               "80 BE ? ? ? ? 00 74 04 66 0B 79 04 83 C1 08 81 F9 ? ? ? ? 7C D6")
        require(all(self.owner(p) == "InputManager::UpdateInputState" for p in (poll, sample, bindings)), "controller update")
        state = u32(self.at(sample, 10), 6)
        devices = u32(self.at(poll, 17), 13)
        require(u32(self.at(sample, 5), 1) == devices and u32(self.at(bindings, 29), 25) + 0x400 == state + 48,
                f"{self.region}: GetDeviceState and button mapping disagree")
        self.record_global("InputManager::g_isInputDeviceValid", u32(self.at(poll, 6), 2), "UpdateInputState slot-zero guard before Poll")
        self.record_global("InputManager::g_directInputDevices", devices, "UpdateInputState slot-zero Poll and GetDeviceState receiver")
        self.record_global("InputManager::g_joystickState", state, "GetDeviceState(80) destination and indexed button bytes at +48")
        first = u32(self.at(bindings, 5), 1)
        save = self.unique("56 83 FD 63 68 88 01 00 00 6A 01 75 07 68 ? ? ? ? EB 05 68 ? ? ? ? E8")
        profile = u32(self.at(save, 18), 14)
        require(self.owner(save) == "SaveManager::SaveToFile" and first == profile + 8 and
                u32(self.at(bindings, 45), 41) == first + 38 * 8, f"{self.region}: active control profile bounds")
        self.record_global("SaveManager::g_save99Data", profile, "SaveToFile(99), 392 bytes; UpdateInputState reads 38 key/action pairs at +8")


def add_inputs(parser):
    parser.add_argument("--decomp", required=True, type=Path, help="local clone of woodys-workshop/toy2-pc-decomp")
    parser.add_argument("--commit", help="full decomp commit ID (default: pin in src/regions.inc)")
    parser.add_argument("--regions", required=True, type=Path, help="directory with manifest.json and the 14 original executables")
    parser.add_argument("--symbols", required=True, type=Path, help="directory containing the 14 regional symbol JSON files")


def originals(args):
    manifest = json.loads((args.regions / "manifest.json").read_text(encoding="utf-8"))["images"]
    require(sorted(e["region"] for e in manifest) == REGIONS, "Unexpected regional manifest")
    us_table = json.loads((args.symbols / "us.json").read_text(encoding="utf-8"))
    source = us_table["source"]["decomp_commit"]
    require(re.fullmatch(r"[0-9a-f]{40}", source), "Utility Belt US table lacks clean commit provenance")
    us = decomp_symbols(args.decomp, args.commit)
    required = set(source_names(us, source_files(ROOT / "src") + check_files(ROOT)))

    # Port blocks cover only the marked US addresses used to generate them. A new marker
    # between two block endpoints is not evidence that the new symbol moved with them.
    belt = us_table["symbols"]
    by_address = {int(obj["address"], 16): name for name, obj in belt.items()}
    require(len(by_address) == len(belt), "Ambiguous addresses in Utility Belt US table")
    if source == args.commit:
        require(us.keys() == belt.keys(), "Utility Belt US names differ from their stated decomp commit")
    ported = set()
    for name, obj in us.items():
        address = int(obj["address"], 16)
        other = by_address.get(address)
        if source == args.commit:
            require(other == name and belt[name]["kind"] == obj["kind"], f"{name}: Utility Belt US table differs from its stated commit")
        if other != name and (other in us or name in belt):
            require(name not in required, f"{name}: moved or reused US marker at {address:#x} in the Utility Belt port")
            continue
        if other is not None:
            if category(obj) == category(belt[other]):
                ported.add(address)
            else:
                require(name not in required, f"{name}: different marker kind in the Utility Belt port")
    for entry in sorted(manifest, key=lambda e: e["region"]):
        region = entry["region"]
        table = us_table if region == "us" else json.loads((args.symbols / f"{region}.json").read_text(encoding="utf-8"))
        raw = (args.regions / entry["exe"]).read_bytes()
        digest = hashlib.sha256(raw).hexdigest()
        require(digest == entry["exe_sha256"] == table["build"]["sha256"] and table["build"]["label"] == region,
                f"{region}: original or table identity mismatch")
        require(table["source"]["decomp_commit"] == source, f"{region}: port provenance differs from Utility Belt US table")
        original = Original(raw, region, us, table, ported)
        original.port_commit = source
        require(original.base == int(table["build"]["image_base"], 16), f"{region}: image base")
        yield entry, original


def generate(args):
    rows = []
    builds = []
    names = None
    for entry, original in originals(args):
        region = original.region
        if names is None:
            names = source_names(original.us)
        try:
            original.check_map()
            original.check_title()
            original.check_records()
            original.check_toy_hud()
            original.check_controller()
        except KeyError as error:
            raise ValueError(f"{region}: unresolved game symbol in regional check: {error}") from error
        missing = [n for n in names if n not in original.symbols]
        require(not missing, f"{region}: unresolved game symbols: {missing}")
        rvas = {n: original.symbols[n] - original.base for n in names}
        for name, rva in rvas.items():
            section = original.pe.get_section_by_rva(rva)
            require(section and bool(section.Characteristics & 0x20000000) == (original.us[name]["kind"] != "global"),
                    f"{region}: {name} has wrong section")
        if region == "us":
            us_base = original.base
        rows.append((region, entry["exe_sha256"], original.size, list(rvas.values())))
        builds.append(dict(region=region, iso=entry["iso"], member=entry["member"], sha256=entry["exe_sha256"],
                           file_size=original.size, rvas=rvas, operands=original.derived,
                           operand_only=original.operand_only, decomp_commit=args.commit, port_decomp_commit=original.port_commit))
    text = render(args.commit, us_base, names, rows)
    if args.output:
        with args.output.open("x", encoding="utf-8", newline="\n") as output:
            output.write(text)
    else:
        require((ROOT / TABLE).read_text(encoding="utf-8") == text, f"{TABLE} is stale; regenerate with --output")
    if args.report:
        with args.report.open("x", encoding="utf-8") as report:
            report.write(json.dumps(builds, indent=2) + "\n")
    print(f"{len(builds)} originals and {len(names)} source symbols per build")
    print(f"{sum(len(b['operand_only']) for b in builds)} regional addresses supplied by AP operand checks outside the ports")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_inputs(parser)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="compare with checked-in regions (default)")
    mode.add_argument("--output", type=Path, help="write the regenerated include to a new file")
    parser.add_argument("--report", type=Path, help="write regional hashes, RVAs and operand checks to a new JSON file")
    args = parser.parse_args()
    try:
        args.commit = args.commit or pin((ROOT / TABLE).read_text(encoding="utf-8"))[0]
        generate(args)
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Regional check failed: {error}\n")


if __name__ == "__main__":
    main()
