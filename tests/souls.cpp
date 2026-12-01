#include "../src/api.hpp"
#include "../src/souls.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <limits>

namespace ap {
namespace {
Game game;
int file = 1, bars, subtitles, yell, arena;
std::int16_t transition;
bool bound = true;
int script[23]{};
std::uintptr_t cursor;
alignas(8) unsigned char slots[64][0x9c]{};
struct Point { int x, y, z; };
std::array<Point, 3> camera_targets{};
bool same(Point a, Point b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
struct Path { std::uint16_t count, type; Point points[38]; };
Path ordinary{}, *paths[96]{};
struct Mesh { Point origin; int platform; std::uint32_t tree; char bounds[32]; } meshes[32]{};
struct Platform { Point origin; std::int16_t angle[3]; char motion[30]; std::int16_t mesh, flags; } platforms[32]{};
struct Scaler { char model[0x8c]; int flags; } lid{};
struct Link { char transform[0x30]; Scaler* scaler; } link{ {}, &lid };
struct Scene { char prefix[0x4c]; Link* links; int count; } scene{ {}, &link, 1 }, *image = &scene;

const char* levels[] = {"", "Andy's House", "Andy's Neighborhood", "Slime Time", "Construction Yard", "Alleys and Gullies",
                        "Bombs Away!", "Al's Toy Barn", "Al's Space Land", "Toy Barn Encounter", "Elevator Hop", "Al's Penthouse",
                        "The Evil Emperor Zurg", "Airport Infiltration", "Tarmac Trouble", "Prospector Showdown"};
int stage_calls, stage_during, cull_calls, record, rex_slot;
Path* path_seen;
void on_stage(int f) { assert(f == file); ++stage_calls; stage_during = arena; }

template<class T> T read(int slot, int offset) {
    T value;
    std::memcpy(&value, slots[slot] + offset, sizeof(T));
    return value;
}
template<class T> void write(int slot, int offset, T value) { std::memcpy(slots[slot] + offset, &value, sizeof(T)); }
void actor(int slot, int kind, int phase = 1) {
    write(slot, 0x14, static_cast<std::int16_t>(kind));
    write(slot, 0x40, static_cast<std::uint16_t>(0x83));
    write(slot, 0x7e, static_cast<std::int16_t>(phase));
}
bool hidden(int slot) { return read<std::uint16_t>(slot, 0x40) & 0x2000; }

void on_cull(void*) {
    ++cull_calls;
    for (int i = 0; i < 64; ++i) {
        auto flags = read<std::uint16_t>(i, 0x40);
        write(i, 0x40, static_cast<std::uint16_t>((flags & ~0x2000u) | 1));
    }
}
std::string_view spoken;
void on_dialogue(int slot, int rec, const char* text, int, int, int) {
    script[1] = rec;
    script[6] = script[12] = slot;
    if (bars) return;
    spoken = text ? text : "";
    bars = subtitles = 1;
    cursor = reinterpret_cast<std::uintptr_t>(script);
    path_seen = paths[rec];
}
const int* dialogue_floor = nullptr;
void on_cutscene() {
    path_seen = paths[record];
    if (dialogue_floor) write(script[6], 4, *dialogue_floor);
}

using Stage = void (*)(int);
using Cull = void (*)(void*);
using Cutscene = void (*)();
using Dialogue = void (*)(int, int, const char*, int, int, int);
Stage stage;
Cull cull;
Cutscene cutscene;
Dialogue dialogue;
void begin() { souls_frame(game, world, false); }
void end() { souls_frame(game, world, true); }

void setup(int f) {
    end(); file = f; bound = true; bars = subtitles = 0;
    arena = 0; stage_calls = cull_calls = 0;
    lid.flags = 0; path_seen = nullptr;
    world = {};
    world.ready = true;
    world.options["missions"] = Json::array();
    std::memset(slots, 0, sizeof(slots));
    std::fill(std::begin(paths), std::end(paths), nullptr);
}

void actors_and_arenas() {
    setup(2);
    actor(6, 13); actor(1, 13, 102); actor(26, 15, 10); actor(0, 12, 101);
    world.options = {{"npc_souls",1}, {"enemy_souls",1}, {"miniboss_souls",1}};
    begin(); cull(nullptr); stage(file);
    assert(cull_calls == 1 && hidden(6) && !hidden(1) && hidden(26) && hidden(0));
    assert(stage_calls == 1 && stage_during == 200 && arena == 0);
    assert(read<std::int16_t>(1, 0x7e) == 102 && read<std::int16_t>(26, 0x7e) == 10);
    end(); world.inventory["Soul of Sarge"]++; world.inventory["Soul of Zurg Kite"]++;
    world.options["missing_toy_souls"] = 1;
    begin(); cull(nullptr); stage(file);
    assert(!hidden(6) && hidden(1) && !hidden(26) && hidden(0) && stage_during == 0);

    setup(10);
    actor(0, 23); actor(1, 23, 102); actor(22, 23); actor(8, 31, 30);
    world.options = {{"npc_souls",1}, {"miniboss_souls",1}};
    world.inventory["Soul of Papa Mouse"]++;
    begin(); cull(nullptr); stage(file);
    assert(hidden(0) && !hidden(1) && !hidden(22) && hidden(8) && stage_during == -1 && arena == 0);

    setup(7);
    actor(7, 30); actor(16, 25, 20); actor(17, 24, 0);
    world.options = {{"lock_souls",1}, {"enemy_souls",1}};
    begin(); cull(nullptr);
    assert(hidden(7) && hidden(16) && hidden(17) && read<std::int16_t>(7, 0x7e) == 1);
    end(); world.inventory["Soul of Plane"]++;
    begin(); cull(nullptr);
    assert(hidden(7) && !hidden(16) && !hidden(17) && read<std::int16_t>(17, 0x7e) == 0);

    setup(3); actor(0, 16, 99); world.options["boss_souls"] = 1;
    begin(); cull(nullptr); stage(file);
    assert(stage_calls == 0 && hidden(0) && (lid.flags & 1));
    end(); assert(!(lid.flags & 1));
    world.inventory["Soul of Slime Time"]++;
    begin(); cull(nullptr); stage(file);
    assert(stage_calls == 1 && !hidden(0) && !(lid.flags & 1));

    setup(9); actor(0, 54, 26); actor(8, 3, 4);
    world.options = {{"enemy_souls",1}, {"boss_souls",1}};
    begin(); cull(nullptr); stage(file); assert(stage_calls == 0 && hidden(0));
    end(); world.inventory["Soul of Toy Barn Encounter"]++;
    begin(); cull(nullptr); stage(file);
    assert(stage_calls == 1 && !hidden(0) && hidden(8) && read<std::int16_t>(8, 0x7e) == 4);
    assert(!boss_souls_ready(world, file));
    for (auto name : {"Bouncer Zurg Robot", "Propeller Zurg Robot", "Zurg Car", "Floating Zurg Robot", "Zurg Soldier"})
        world.inventory[std::string("Soul of ") + name]++;
    end(); begin(); cull(nullptr);
    assert(boss_souls_ready(world, file) && !hidden(8));
}

void final_showdown() {
    setup(15);
    actor(0, 58); actor(1, 45); actor(2, 61); actor(3, 39); actor(4, 1);
    world.options["miniboss_souls"] = 1;
    begin(); cull(nullptr); stage(file);
    assert(stage_calls == 1 && !hidden(0) && !hidden(1) && !hidden(2));
    end(); world.options["require_final_showdown_souls"] = 1;
    world.options["require_woody_jessie_souls"] = 3;
    assert(missing_final_souls(world) == 5);
    begin(); cull(nullptr); stage(file);
    assert(stage_calls == 1 && hidden(0) && hidden(1) && hidden(2) && !hidden(3) && !hidden(4));
    end(); world.inventory["Soul of Blacksmith"]++;
    begin(); cull(nullptr); stage(file);
    assert(stage_calls == 1 && !hidden(0) && hidden(1) && missing_final_souls(world) == 4);
    end(); world.options["miniboss_souls"] = 0; world.options["boss_souls"] = 1;
    assert(missing_final_souls(world) == 3);
    begin(); cull(nullptr); assert(hidden(0) && hidden(1) && hidden(2));
    end(); world.inventory["Soul of Stinky Pete"]++;
    begin(); cull(nullptr); assert(!hidden(0) && !hidden(1) && !hidden(2));
    end(); world.inventory["Soul of Woody"]++;
    assert(missing_final_souls(world) == 1 && !boss_souls_ready(world, 15));
    world.inventory["Soul of Jessie"]++;
    begin(); stage(file); assert(stage_calls == 2 && boss_souls_ready(world, 15));
    assert(world.pending_ids.empty() && !world.finished);
}

void arrange_rex(int f, int slot, int rec, int count) {
    setup(f); rex_slot = slot; record = rec; actor(slot, 62);
    ordinary = {}; ordinary.count = count; ordinary.type = rec;
    for (int i = 0; i < count; ++i) ordinary.points[i] = {1000 + 70*i, 60 + i, -1800 - 3*i};
    paths[rec] = &ordinary;
    world.options["rexsanity"] = 1;
    for (int level = 1; level <= 15; ++level) if (level % 3) world.options["rex_spots"][levels[level]] = 1;
    world.locations[std::string(levels[file]) + " - Talk to Rex"] = file;
    world.active_ids = {file};
}

void talk() { dialogue(rex_slot, record, nullptr, -1, 0, -1); }

void rex_checks() {
    arrange_rex(1, 35, 39, 18);
    assert(rex_spot_area(levels[1], 1) == "Crib");
    assert(rex_spot_area(levels[3], 1).empty() && rex_spot_area(levels[1], 6).empty());
    begin(); end(); assert(world.pending_ids.empty());
    begin(); dialogue(1, record, nullptr, -1, 0, -1); assert(world.pending_ids.empty());
    talk(); assert(world.pending_ids.empty()); // An already-open dialogue rejects replacement.
    bars = 0; talk(); talk(); assert(world.pending_ids == std::set<Id>{1} && path_seen == &ordinary);
    assert(spoken == "congratulations on finding me buzz! have an ^ap item^!");
    for (auto line : {"sorry buzz", "buzz can't", "buzz are you", "...", "..."}) {
        bars = 0; talk(); assert(spoken.substr(0, std::strlen(line)) == line);
    }
    end(); transition = 5; begin(); end(); transition = 0; begin(); bars = 0; talk();
    assert(spoken.substr(0, 10) == "sorry buzz");
    end(); world.pending_ids.clear();
    world.options["npc_souls"] = 1; bars = 0;
    begin(); cull(nullptr); talk(); assert(hidden(rex_slot) && world.pending_ids.empty());
    end(); world.inventory["Soul of Rex"]++;
    bars = 0; begin(); cull(nullptr); talk(); assert(!hidden(rex_slot) && world.pending_ids.count(1));

    end(); world.pending_ids.clear(); bars = 0; bound = false;
    begin(); talk(); assert(world.pending_ids.empty());
    end(); bound = true; bars = 0;
    begin(); world.ready = false; talk(); assert(world.pending_ids.empty());
}

void rex_placements() {
    constexpr int scenes[][4] = {{1,35,39,18}, {2,27,11,38}, {4,17,35,16}, {5,34,20,30}, {7,31,11,30},
                                 {8,41,5,30}, {10,23,38,18}, {11,12,20,18}, {13,33,34,18}, {14,47,10,30}};
    meshes[20] = {{0,3200,0},1,1,{}}; platforms[1].mesh = 20;
    meshes[8] = {{640,64,128},0,1,{}}; platforms[0].mesh = 8;
    for (const auto& [f, slot, rec, points] : scenes) {
        arrange_rex(f, slot, rec, points);
        world.options["rexsanity"] = 2;
        std::array<Point,5> placed{};
        for (int n = 1; n <= 5; ++n) {
            world.options["rex_spots"][levels[f]] = n; bars = 0;
            begin(); auto at = read<Point>(rex_slot, 0); placed[n-1] = at;
            assert(same(at, read<Point>(rex_slot, 0x50)) && same(at, read<Point>(rex_slot, 0x5c)) && yell == 600);
            for (int i = 0; i < n - 1; ++i) assert(!same(at, placed[i]));
            talk(); assert(paths[record] == &ordinary && path_seen != &ordinary && world.pending_ids.count(f));
            assert(same(at, {32*path_seen->points[1].x, 32*path_seen->points[1].y, 32*path_seen->points[1].z}));
            auto* translated = path_seen;
            cutscene(); assert(path_seen == translated && paths[record] == &ordinary);
            script[6] = -1; cutscene(); assert(path_seen == &ordinary);
            end(); begin(); assert(same(read<Point>(rex_slot, 0), at)); end();
        }
    }
    arrange_rex(14, 47, 10, 30);
    world.options["rexsanity"] = 2; world.options["rex_spots"][levels[14]] = 4;
    meshes[8] = {{320,64,128},0,1,{}}; platforms[0].mesh = 8; platforms[0].flags = 8;
    begin(); auto before = read<Point>(rex_slot, 0); talk(); cutscene(); end();
    camera_targets.fill(before);
    meshes[8].origin.x += 3200; begin(); auto moved = read<Point>(rex_slot, 0); cutscene(); end();
    assert(same(moved, {before.x + 3200, before.y, before.z}));
    assert(same(camera_targets[2], moved));
    meshes[8].origin.z += 6400;
    begin(); meshes[8].origin.z += 3200; cull(nullptr);
    assert(same(read<Point>(rex_slot, 0x50), {moved.x, moved.y, moved.z + 9600})); end();
    script[6] = 39;
    platforms[0].angle[1] = 4096;
    begin(); cutscene(); assert(!same(moved, read<Point>(rex_slot, 0)) && same(camera_targets[2], moved)); end();
    world.pending_ids.clear(); bars = 0;
    meshes[8].tree = 0; begin(); cull(nullptr); talk();
    assert(hidden(rex_slot) && world.pending_ids.empty());
}

void arena_and_rex_dialogue(int file, int slot, int path, int spot, int boss, int boss_path) {
    arrange_rex(file, slot, path, 30);
    world.options["rexsanity"] = 2;
    world.options["rex_spots"][levels[file]] = spot;
    begin();
    write(rex_slot, 0x40, static_cast<std::uint16_t>(0x203));
    stage(file);
    assert(stage_during == -1 && arena == 0);
    write(rex_slot, 0x40, static_cast<std::uint16_t>(3));
    talk(); stage(file); cutscene();
    assert(stage_during == -1 && arena == 0 && path_seen != &ordinary && script[6] == rex_slot);
    bars = subtitles = 0;
    stage(file); assert(stage_during == 0);
    arena = 1; on_dialogue(boss, boss_path, "arena", -1, 0, -1);
    talk(); stage(file); cutscene();
    assert(stage_during == 1 && script[1] == boss_path && script[6] == boss && path_seen == &ordinary && spoken == "arena");
    end();
}

void relocated_rex_keeps_authored_height() {
    arrange_rex(11, 12, 20, 18);
    world.options["rexsanity"] = 2;
    world.options["rex_spots"][levels[11]] = 4;
    begin(); talk();
    const int height = read<int>(rex_slot, 0x54);
    int ground = std::numeric_limits<int>::min();
    dialogue_floor = &ground;
    cutscene(); assert(read<int>(rex_slot, 4) == height);
    ground = height + 327648;
    cutscene(); assert(read<int>(rex_slot, 4) == height);
    script[6] = script[12] = 0;
    cutscene(); assert(read<int>(0, 4) == ground);
    end(); bars = 0; world.options["rexsanity"] = 1;
    begin(); talk(); cutscene(); assert(read<int>(rex_slot, 4) == ground);
    dialogue_floor = nullptr; end();
}
} // namespace

int Game::file() const { return ap::file; }
bool save_binding_ready() { return bound; }
void moves_committed(const World&) {}
void log(std::string_view) {}

std::uintptr_t Game::address(std::string_view name) const {
    static const std::map<std::string_view, std::uintptr_t> symbols = {
        {"Toy2::Game::MainLoop", 1000}, {"Toy2::Game::UpdateActors", 2000}, {"Toy2::Actor::RotatingHint", 3000},
        {"Toy2::Camera::CullActors", reinterpret_cast<std::uintptr_t>(on_cull)},
        {"Toy2::HandleLevelInteractions", reinterpret_cast<std::uintptr_t>(on_stage)},
        {"Toy2::Cutscene::Update", reinterpret_cast<std::uintptr_t>(on_cutscene)},
        {"Toy2::Dialogue::Begin", reinterpret_cast<std::uintptr_t>(on_dialogue)},
        {"Toy2::g_levelActors", reinterpret_cast<std::uintptr_t>(slots)},
        {"Toy2::g_levelTransition", reinterpret_cast<std::uintptr_t>(&transition)},
        {"Toy2::Levels::g_recordData", reinterpret_cast<std::uintptr_t>(paths)}, {"Renderer::g_enableCinematicBars", reinterpret_cast<std::uintptr_t>(&bars)},
        {"Toy2::Dialogue::g_unk50A518", reinterpret_cast<std::uintptr_t>(&subtitles)}, {"Toy2::Dialogue::g_dialogueScript", reinterpret_cast<std::uintptr_t>(script)},
        {"Toy2::Camera::g_unk50A294", reinterpret_cast<std::uintptr_t>(&cursor)}, {"Toy2::Gadget::g_unk830CA4", reinterpret_cast<std::uintptr_t>(&yell)},
        {"Toy2::Camera::g_scriptedCameraState", reinterpret_cast<std::uintptr_t>(camera_targets.data())},
        {"Toy2::Collision::g_collisionMeshInstances", reinterpret_cast<std::uintptr_t>(meshes)},
        {"Toy2::Platform::g_platformDescriptors", reinterpret_cast<std::uintptr_t>(platforms)},
        {"NGNLoader::g_ngnImage", reinterpret_cast<std::uintptr_t>(&image)},
        {"Toy2::AndysNeighborhood::g_unk52F664", reinterpret_cast<std::uintptr_t>(&arena)},
        {"Toy2::ElevatorHop::g_unk52FC4C", reinterpret_cast<std::uintptr_t>(&arena)},
        {"Toy2::AlsToyBarn::g_unk52FA14", reinterpret_cast<std::uintptr_t>(&arena)},
        {"Toy2::AlsSpaceLand::g_unk52FAE0", reinterpret_cast<std::uintptr_t>(&arena)},
    };
    return symbols.at(name);
}

bool register_game_call(std::uintptr_t site, std::uintptr_t original, std::uintptr_t replacement, std::string&) {
    if (original == reinterpret_cast<std::uintptr_t>(on_cull) && site == 2000 + 0xfc) cull = reinterpret_cast<Cull>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_stage) && site == 1000 + 0x1a1) stage = reinterpret_cast<Stage>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_cutscene) && site == 1000 + 0x152) cutscene = reinterpret_cast<Cutscene>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_dialogue) && site == 3000 + 0x180) dialogue = reinterpret_cast<Dialogue>(replacement);
    else return false;
    return true;
}
} // namespace ap

int main() {
    std::string reason;
    assert(ap::install_soul_hooks(ap::game, reason));
    ap::actors_and_arenas(); ap::final_showdown(); ap::rex_checks(); ap::rex_placements();
    ap::arena_and_rex_dialogue(7, 31, 11, 5, 0, 5); ap::arena_and_rex_dialogue(8, 41, 5, 1, 40, 17);
    ap::relocated_rex_keeps_authored_height();
}
