# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone==5.0.9", "pefile==2024.8.26"]
# ///
"""Verify the call sites, data layouts and stage identities that src/souls.cpp uses against the regional PC executables."""

import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from generate_regions import ROOT, add_inputs, originals, require, u32
from symbol_names import TABLE, pin


def check_build(original):
    sym = original.symbols
    name = original.region
    source = (ROOT / "src/souls.cpp").read_text(encoding="utf-8")
    hooks = re.findall(r"register_game_call\(\w+ \+ (0x[0-9a-f]+), native_(\w+),", source)
    offsets = {native: int(offset, 16) for offset, native in hooks}

    def site(caller, offset, target, back, pattern):
        start = original.unique(pattern)
        address = sym[caller] + offset
        require(start + back == address and original.owner(address) == caller and original.target(address) == sym[target],
                f"{name}: changed {caller} -> {target}")
        boundaries = {i.address for i in original.cs.disasm(original.at(sym[caller], offset + 5), sym[caller])}
        require({start, address} <= boundaries, f"{name}: {target} signature or call is not an instruction boundary")
        require([i for i in original.calls_to(sym[target]) if original.owner(i) == caller] == [address],
                f"{name}: ambiguous {target} call in {caller}")
        return address

    cull = site("Toy2::Game::UpdateActors", offsets["cull"], "Toy2::Camera::CullActors", 16,
                "68 ? ? ? ? 89 1C BD ? ? ? ? 89 6C BC 18 E8 ? ? ? ? A1 ? ? ? ? 83 C4 04 83 F8 0A")
    require(u32(original.at(cull - 16, 5), 1) == sym["Toy2::Camera::g_activeCameraTransform"], f"{name}: cull camera")
    require(u32(original.at(cull - 11, 7), 3) == sym["Toy2::Actor::g_activeActors"], f"{name}: cull actor list")
    reject = original.unique("8B CA 81 E1 00 20 00 00 66 85 C9 75 ? 83 CA 02 66 89 50 40")
    require(original.owner(reject) == "Toy2::Game::UpdateActors", f"{name}: inactive flag")
    dest = reject + 13 + int.from_bytes(original.at(reject + 12, 1), "little", signed=True)
    require(original.at(dest, 2) == b"\x89\xae" and u32(original.at(dest, 6), 2) == sym["Toy2::Actor::g_activeActors"],
            f"{name}: inactive actor removal")

    stage = site("Toy2::Game::MainLoop", offsets["level"], "Toy2::HandleLevelInteractions", 7,
                 "8B 0D ? ? ? ? 51 E8 ? ? ? ? 83 C4 04 E8 ? ? ? ? 66 89 3D ? ? ? ?")
    require(u32(original.at(stage - 7, 6), 2) == sym["Toy2::g_levelFileIndex"] and original.target(stage + 8) == sym["Toy2::Lighting::UpdateBuzzLight"],
            f"{name}: level argument or continuation")
    space = sym["Toy2::AlsSpaceLand::Interactions"]
    shots = original.unique("85 C0 74 10 57 E8 ? ? ? ? 6A 01 E8 ? ? ? ? 83 C4 08")
    lasers = [space + int(offset, 16) for offset in re.findall(r"space \+ (0x[0-9a-f]+), native_laser", source)]
    require(lasers == [shots + 5, shots + 12] == original.calls_to(sym["Toy2::AlsSpaceLand::FireLaser"]) and
            {shots, *lasers} <= {i.address for i in original.cs.disasm(original.at(space, shots + 17 - space), space)},
            f"{name}: the level script must make both FireLaser calls, each with one argument")
    # The Spider Gunro's end: a 16-bit lifetime and a kind 9 bytes after it, in 64 particles of 0x3c bytes.
    expire = original.unique("B8 ? ? ? ? B1 59 38 48 09 75 05 66 C7 00 01 00 83 C0 3C 3D ? ? ? ?")
    pool = sym["Nu3D::Particles::g_particleInstances"] + 0x24
    require([u32(original.at(expire, 25), i) for i in (1, 21)] == [pool, pool + 64 * 0x3c], f"{name}: particle layout")
    presets = original.unique("C1 E7 04 81 C7 ? ? ? ? C7 44 24 10 96 00 00 00")
    require(original.owner(presets) == "AudioManager::PlaySoundEffect" and
            u32(original.at(presets, 9), 5) == sym["AudioManager::g_soundEffectPresets"], f"{name}: sound preset rows")
    camera = site("Toy2::Game::MainLoop", offsets["cutscene"], "Toy2::Cutscene::Update", 5,
                  "E8 ? ? ? ? E8 ? ? ? ? 68 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? 68 ? ? ? ? E8 ? ? ? ? 83 C4 08")
    require(original.target(camera - 5) == sym["Toy2::Shadow::ResetShadowCount"] and
            original.target(camera + 10) == sym["Toy2::Buzz::HandleGameplay"], f"{name}: cutscene call order")
    update, = (p for p in original.calls_to(sym["Toy2::Game::UpdateActors"]) if original.owner(p) == "Toy2::Game::MainLoop")
    require(camera + 10 < update < stage, f"{name}: camera and platform movement must precede actor culling and level interactions")
    floor = original.unique("8D 14 8D ? ? ? ? 52 E8 ? ? ? ? 8B 0F 83 C4 08 8D 14 89 C1 E2 03 2B D1 89 04 95 ? ? ? ?")
    actor_base = sym["Toy2::g_levelActors"]
    require(original.owner(floor) == "Toy2::Cutscene::Update" and original.target(floor + 8) == sym["Nu3D::Collision::GetGroundHeight"] and
            u32(original.at(floor, 33), 3) == actor_base and u32(original.at(floor, 33), 29) == actor_base + 4,
            f"{name}: dialogue must snap the selected actor's Y to the floor query result")
    no_floor = original.unique("C7 40 04 00 00 00 80 66 C7 05 ? ? ? ? 00 10")
    require(original.owner(no_floor) == "Nu3D::Collision::ResolveGroundCeiling", f"{name}: missing no-ground Y sentinel")
    site("Toy2::Actor::RotatingHint", offsets["dialogue"], "Toy2::Dialogue::Begin", 13,
         "8B 4C 24 14 6A FF 6A 00 6A FF 50 51 55 E8 ? ? ? ? 83 C4 18 5F 5E 5D C3")

    busy = original.unique("8B 54 24 0C 89 35 ? ? ? ? A3 ? ? ? ? A1 ? ? ? ? 33 F6 89 15 ? ? ? ? 3B C6 89 15 ? ? ? ? 89 0D ? ? ? ? 0F 85 ? ? ? ?")
    script = sym["Toy2::Dialogue::g_dialogueScript"]
    operands = [u32(original.at(busy + i, 4), 0) for i in (6, 11, 16, 24, 32, 38)]
    require(original.owner(busy) == "Toy2::Dialogue::Begin" and
            operands == [script + 4, script + 52, sym["Renderer::g_enableCinematicBars"], script + 24, script + 48, script + 40],
            f"{name}: native dialogue camera operands must be written before the busy return")

    casts = (ROOT / "src/npcs.hpp").read_text(encoding="utf-8")
    scenes = {int(f): (int(s), int(r)) for f, s, r in re.findall(r"\{(\d+), \{(?:\{-?\d+,\d+\}, ){3}\{(\d+),(\d+)\}", casts)}
    levels = ["Toy2::AndysHouse::Interactions", "Toy2::AndysNeighborhood::Interactions", "Toy2::ConstructionYard::Interactions",
              "Toy2::AlleysAndGullies::Interactions", "Toy2::AlsToyBarn::Interactions", "Toy2::AlsSpaceLand::Interactions",
              "Toy2::ElevatorHop::Interactions", "Toy2::AlsPenthouse::Interactions", "Toy2::AirportInfiltration::Interactions",
              "Toy2::TarmacTrouble::Interactions"]
    hints = original.calls_to(sym["Toy2::Actor::RotatingHint"])
    require(len(hints) == len(scenes) == len(levels) == 10, f"{name}: expected ten Rex actors")
    owners = dict(zip(sorted(scenes), levels, strict=True))
    for file, level in owners.items():
        address, = (p for p in hints if original.owner(p) == level)
        slot, record = scenes[file]
        require(original.at(address - 9, 1) == b"\x68" and original.at(address - 4, 4) == bytes([0x6a, record, 0x6a, slot]),
                f"{name}: wrong Rex slot or dialogue path in {level}")

    # The house fight starts in the Tin Robot's own AI. The other nine have a separate arena state.
    arenas = source.split("constexpr Arena arenas[] = {", 1)[1].split("};", 1)[0]
    progress = re.findall(r'\{(?:\d+,(?:nullptr|"([\w:]+)"))?\}', arenas)
    gates = {file: gate for file, gate in enumerate(progress) if gate}
    require(len(gates) == 9, f"{name}: expected nine separate miniboss arena states")
    for file, gate in gates.items():
        ptr = re.escape(struct.pack("<I", sym[gate]))
        store = rb"(?:\xc7\x05" + ptr + rb"\x01\x00\x00\x00|\x89[\x1d\x35]" + ptr + rb")"
        matches = [original.base + original.text_rva + m.end() for m in re.finditer(store + rb"(?=\xe8)", original.code)]
        entry, = (site for site in matches if original.target(site) == sym["Toy2::Dialogue::Begin"])
        owner = original.owner(entry)
        require(owner == owners[file], f"{name}: wrong arena state at {gate}")
        args = {"Toy2::AlsToyBarn::Interactions": (9, b"\x6a\x05\x56"), "Toy2::AlsSpaceLand::Interactions": (14, b"\x6a\x11\x6a\x28")}.get(owner)
        if args:
            hint, = (p for p in hints if original.owner(p) == owner)
            distance, pushes = args
            require(hint < entry and original.at(entry - distance, len(pushes)) == pushes, f"{name}: overlapping Rex and arena dialogue order or actor/record")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_inputs(parser)
    args = parser.parse_args()
    try:
        args.commit = args.commit or pin((ROOT / TABLE).read_text(encoding="utf-8"))[0]
        for entry, original in originals(args):
            check_build(original)
            print(original.region, entry["exe_sha256"], "4 hook sites, 2 laser calls, particle and sound layouts, 10 Rex callers, 9 arena states, 2 shared arena intros, dialogue busy guard and actor floor snap")
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Soul regional check failed: {error}\n")


if __name__ == "__main__":
    main()
