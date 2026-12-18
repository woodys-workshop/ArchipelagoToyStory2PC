#include "../src/api.hpp"
#include "../src/level_records.hpp"
#include "../src/npcs.hpp"
#include "../src/souls.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <limits>

namespace ap {
namespace {
Game game;
int file = 1, bars, subtitles, arena, sector, sector_during;
int hamm_timer, shared_timer, potato_timer, rex_timer;
constexpr int muted = std::numeric_limits<int>::max();
std::int16_t transition, in_cutscene;
bool bound = true;
int script[23]{};
std::uintptr_t cursor;
alignas(8) unsigned char slots[64][0x9c]{};
std::array<Point, 3> camera_targets{};
Point buzz_pos{};
bool same(Point a, Point b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
Point fixed(Point p) { return {32 * p.x, 32 * p.y, 32 * p.z}; }
struct Path { std::uint16_t count, type; Point points[64]; };
Path ordinary{}, records[64]{}, *paths[96]{}, seen{};
struct Mesh { Point origin; int platform; std::uint32_t tree; char bounds[32]; } meshes[32]{};
struct Platform { Point origin; std::int16_t angle[3]; char motion[30]; std::int16_t mesh, flags; } platforms[32]{};
struct Scaler { char model[0x84]; int area, packed, flags; } scalers[128]{}, &lid = scalers[0];
struct Link { float pos[3]; char transform[0x24]; Scaler* scaler; char matrix[0x40]; } links[128]{{{}, {}, &lid, {}}};
struct AreaEntry { AreaEntry* next; Scaler* scaler; } entries[128]{};
struct Area { AreaEntry* scalers; void* portals; } areas[64]{};
struct Scene { char prefix[0x4c]; Link* links; int count; char paths[0x200]; Area* areas; } scene{{}, links, 128, {}, nullptr}, *image = &scene;
struct TokenSlot { int link, state; std::int32_t* y; int timer; } tokens[5]{};
PickupRecord pickups[5]{};
PickupTable table{};
// The race of the level script. Its next call sets the state race_event: an offer (1) shows the five items at their
// own heights, the start (2) sets the time, and the end of the time (0) hides the items.
int race_state, race_timer, race_event;
constexpr int item_y = -1750;
unsigned char creatures[64][0x20]{};

int stage_calls, stage_during, cull_calls, record, rex_slot;
Path* path_seen;
struct Particle { char motion[0x24]; std::int16_t life; char sprite[7]; unsigned char kind; char draw[14]; } particles[64]{};
std::int16_t presets[218][8]{};
Path loops[11]{};
int fresh, counts_during, shot, shot_during, lasers;
unsigned posed;
void on_laser(int) { ++lasers; }
void on_pose(int link, int x, int y, int z) { assert(!x && !y && !z); posed |= 1u << link; }
decltype(&on_laser) laser[2];

template<class T> T& field(int slot, int offset) { return *reinterpret_cast<T*>(slots[slot] + offset); }
void actor(int slot, int kind, int phase = 1) {
    field<std::int16_t>(slot, 0x14) = kind;
    field<std::uint16_t>(slot, 0x40) = 0x83;
    field<std::int16_t>(slot, 0x7e) = phase;
}
bool hidden(int slot) { return field<std::uint16_t>(slot, 0x40) & 0x2000; }
Actor& self(int slot) { return *reinterpret_cast<Actor*>(slots[slot]); }

void on_cull(void*) {
    ++cull_calls;
    for (int i = 0; i < 64; ++i) {
        auto& flags = field<std::uint16_t>(i, 0x40);
        flags = (flags & ~0x2000u) | 1;
    }
}
std::string spoken;
void on_dialogue(int slot, int rec, const char* text, int buzz_yaw, int npc_yaw, int reward) {
    script[1] = rec;
    script[6] = script[12] = slot;
    script[10] = buzz_yaw;
    script[13] = npc_yaw;
    if (bars) return;
    spoken = text ? text : "";
    bars = reward < 0 ? 1 : 10 + reward; // 10 and up: the conversation awards a token.
    subtitles = in_cutscene = 1;
    cursor = reinterpret_cast<std::uintptr_t>(script);
}
void on_stage(int f) {
    assert(f == file); ++stage_calls; stage_during = arena; sector_during = sector;
    // The handlers of Hamm, Bo Peep and Mr. Potato Head in Andy's House, each inside its sector test.
    constexpr int gated[][3] = {{3, 30, 29}, {4, 1, 28}, {6, 31, 25}};
    for (const auto& [home, slot, rec] : gated) {
        if (file != 1 || sector != home || !(self(slot).flags & 0x200)) continue;
        self(slot).flags &= ~0x200;
        on_dialogue(slot, rec, nullptr, 3600, 1760, 0); // Hamm's yaws and token.
    }
    if (race_event != race_state) {
        race_state = race_event;
        if (race_state == 2) race_timer = 150;
        for (int i = 1; i <= 5 && race_state < 2; ++i) table.records[i].y = race_state ? item_y : ap::hidden;
    }
    // The level script: a spawn, the record loops, a shot sound and the two laser calls of Al's Space Land.
    particles[0].life = 100; particles[0].kind = static_cast<unsigned char>(fresh);
    counts_during = 0;
    for (int i = 0; i < 11; ++i) if (paths[i] && paths[i]->count) counts_during |= 1 << i;
    shot_during = presets[shot][0];
    if (f == 8) { laser[0](0); laser[1](1); }
}
// The script reads the record of word 1 and puts the speaker on the ground it finds at point 1.
const int* dialogue_floor = nullptr;
void on_cutscene() {
    path_seen = paths[record];
    if (paths[script[1]]) seen = *paths[script[1]];
    if (dialogue_floor) field<int>(script[6], 4) = *dialogue_floor;
}
void on_move(int link, int x, int y, int z) {
    links[link].pos[0] = float(x); links[link].pos[1] = float(y); links[link].pos[2] = float(z);
}
Point link_place(int link) { return {int(links[link].pos[0]), int(links[link].pos[1]), int(links[link].pos[2])}; }

decltype(&on_stage) stage;
decltype(&on_cull) cull;
decltype(&on_cutscene) cutscene;
decltype(&on_dialogue) dialogue;
void begin() { souls_frame(game, world, false); }
void end() { souls_frame(game, world, true); }

// A level entry.
void setup(int f) {
    end(); file = f; bound = true; bars = subtitles = in_cutscene = 0;
    arena = 0; stage_calls = cull_calls = 0; sector = 8;
    hamm_timer = 200; shared_timer = 250; potato_timer = 150; rex_timer = 100; // Gadget::InitLevelUnlockGeometry
    lid.flags = 0; path_seen = nullptr;
    world = {};
    world.ready = true;
    world.options["missions"] = Json::array();
    std::memset(slots, 0, sizeof(slots));
    std::fill(std::begin(paths), std::end(paths), nullptr);
    std::fill(std::begin(areas), std::end(areas), Area{});
    scene.areas = nullptr;
    forget_npcs();
}

void actors_and_arenas() {
    setup(2);
    actor(6, 13); actor(1, 13, 102); actor(26, 15, 10); actor(0, 12, 101);
    world.options = {{"npc_souls",1}, {"enemy_souls",1}, {"miniboss_souls",1}};
    begin(); cull(nullptr); stage(file);
    assert(cull_calls == 1 && hidden(6) && !hidden(1) && hidden(26) && hidden(0));
    assert(stage_calls == 1 && stage_during == 200 && arena == 0);
    assert(field<std::int16_t>(1, 0x7e) == 102 && field<std::int16_t>(26, 0x7e) == 10);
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
    assert(hidden(7) && hidden(16) && hidden(17) && field<std::int16_t>(7, 0x7e) == 1);
    end(); world.inventory["Soul of Plane"]++;
    begin(); cull(nullptr);
    assert(hidden(7) && !hidden(16) && !hidden(17) && field<std::int16_t>(17, 0x7e) == 0);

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
    assert(stage_calls == 1 && !hidden(0) && hidden(8) && field<std::int16_t>(8, 0x7e) == 4);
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

// Rex with a talk record, and with npc_spots that put him on a hiding spot.
void arrange_rex(int f, int count, int spot = 0) {
    setup(f); rex_slot = cast_of(f)->role[Rex].slot; record = cast_of(f)->role[Rex].record; actor(rex_slot, 62);
    ordinary = {}; ordinary.count = count; ordinary.type = record;
    for (int i = 0; i < count; ++i) ordinary.points[i] = {1000 + 70*i, 60 + i, -1800 - 3*i};
    paths[record] = &ordinary;
    world.options["rexsanity"] = 1;
    world.locations[std::string(level_name(f)) + " - Talk to Rex"] = file;
    world.active_ids = {file};
    if (spot) {
        world.options["npc_shuffle"] = 2;
        world.options["npc_spots"][std::string(level_name(f))] = {{"rex", "rex" + std::to_string(spot)}};
    }
    place_npcs(game, world);
}

void talk() { dialogue(rex_slot, record, nullptr, -1, 0, -1); }

void rex_checks() {
    arrange_rex(1, 18);
    begin(); end(); assert(world.pending_ids.empty());
    begin(); dialogue(1, record, nullptr, -1, 0, -1); assert(world.pending_ids.empty());
    talk(); assert(world.pending_ids.empty()); // An already-open dialogue rejects replacement.
    bars = 0; talk(); talk(); assert(world.pending_ids == std::set<Id>{1});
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

void rex_hiding_spots() {
    for (const auto& cast : casts) {
        std::array<Point,5> placed{};
        for (int n = 1; n <= 5; ++n) {
            arrange_rex(cast.file, 58, n); // The longest talk record of a shuffled NPC has 58 points.
            begin(); auto at = self(rex_slot).pos; placed[n-1] = at;
            assert(same(at, self(rex_slot).boundary) && same(at, self(rex_slot).target) && rex_timer == muted);
            for (int i = 0; i < n - 1; ++i) assert(!same(at, placed[i]));
            talk(); cutscene();
            assert(paths[record] == &ordinary && path_seen != &ordinary && seen.count == 58 && world.pending_ids.count(cast.file));
            assert(same(at, fixed(seen.points[1])));
            script[6] = -1; cutscene(); assert(path_seen == &ordinary);
            end(); begin(); assert(same(self(rex_slot).pos, at)); end();
        }
    }
}

void arena_and_rex_dialogue(int file, int spot, int boss, int boss_path) {
    arrange_rex(file, 30, spot);
    begin();
    field<std::uint16_t>(rex_slot, 0x40) = 0x203;
    stage(file);
    assert(stage_during == -1 && arena == 0);
    field<std::uint16_t>(rex_slot, 0x40) = 3;
    talk(); stage(file); cutscene();
    assert(stage_during == -1 && arena == 0 && path_seen != &ordinary && script[6] == rex_slot);
    bars = subtitles = 0; // The conversation ends in a camera cut. Only a cut that follows a conversation holds the arena.
    stage(file); assert(stage_during == -1 && arena == 0);
    in_cutscene = 0; stage(file); assert(stage_during == 0);
    in_cutscene = 1; stage(file); assert(stage_during == 0);
    arena = 1; on_dialogue(boss, boss_path, "arena", -1, 0, -1);
    talk(); stage(file); cutscene();
    assert(stage_during == 1 && script[1] == boss_path && script[6] == boss && path_seen == &ordinary && spoken == "arena");
    end();
}

// An NPC at his home, his talk record, and the model of a token or of scenery in the list of its area.
void npc(int slot, int creature, Point home) {
    actor(slot, creature);
    self(slot).pos = self(slot).boundary = self(slot).target = fixed(home);
}
void talk_record(int number, Point buzz, Point speaker) {
    records[number] = {16, std::uint16_t(number), {buzz, speaker}};
    paths[number] = &records[number];
}
void model(int link, Point at, int area) {
    scalers[link].area = area;
    links[link].scaler = &scalers[link];
    on_move(link, at.x, at.y, at.z);
    entries[link] = {areas[area].scalers, &scalers[link]};
    areas[area].scalers = &entries[link];
}
void token(int slot, int link, Point at, int area) {
    model(link, at, area);
    pickups[slot] = {at.x, ap::hidden, at.z, std::uint8_t(link), 0x1b, 0};
    tokens[slot] = {link, 0, &pickups[slot].y, 0};
}
int listed(int area, int link) {
    int position = 0;
    for (auto* entry = areas[area].scalers; entry; entry = entry->next, ++position) if (entry->scaler == &scalers[link]) return position;
    return -1;
}

// The US homes, talk points and token places of Andy's House.
constexpr Point hamm_home{16781, 6706, -4305}, bo_home{18920, 5633, -12555}, potato_home{21243, 14591, 71}, rex_home{17558, 1876, -11068};
void andys_house(Json spots) {
    setup(1);
    scene.areas = areas;
    npc(30, 10, hamm_home); npc(1, 7, bo_home); npc(31, 9, potato_home); npc(35, 62, rex_home);
    talk_record(29, {17017, 6661, -4621}, {16781, 6671, -4305});
    records[29].points[2] = {17316, 6225, -4343}; // The first point of Hamm's camera path.
    talk_record(28, {18697, 5595, -12280}, {18920, 5595, -12555});
    talk_record(25, {20616, 14587, -228}, {20983, 14587, 71});
    talk_record(39, {16574, 1842, -11380}, {17539, 1851, -11058});
    model(60, {}, 3); token(0, 57, {16795, 5955, -3919}, 3); model(63, {}, 3); // Hamm's token between two models of its area.
    token(1, 58, {19190, 4839, -12319}, 4);
    world.options["npc_shuffle"] = 2;
    world.options["npc_spots"]["Andy's House"] = std::move(spots);
    place_npcs(game, world);
}

// The expected values are those of the US game.
void hamm_and_rex_swapped() {
    creatures[30][0x1f] = creatures[1][0x1f] = 64; // A movement speed, as Hamm of Construction Yard has.
    andys_house({{"hamm", "rex"}, {"mt", "mt"}, {"potato", "potato"}, {"rex", "hamm"}});
    auto& hamm = self(30);
    assert(same(hamm.boundary, fixed(rex_home)) && (hamm.flags & 0x20));
    assert(hamm.yaw == 2872 && hamm.target_yaw == 2872 && creatures[30][15] == 179);
    assert(!creatures[30][0x1f] && creatures[1][0x1f] == 64); // Buzz cannot push a mover. Bo Peep at home keeps her speed.
    assert(same(self(35).boundary, fixed(hamm_home)) && self(35).yaw == 1630);
    assert(same(self(1).boundary, fixed(bo_home)) && same(self(31).boundary, fixed(potato_home)) && !(self(1).flags & 0x20));
    // Hamm's token is at the token point of Rex's home, stays hidden and is listed under area 0 only.
    assert(same(link_place(57), {17177, 1126, -11189}) && pickups[0].x == 17177 && pickups[0].z == -11189 && pickups[0].y == ap::hidden);
    assert(listed(0, 57) == 0 && listed(3, 57) < 0 && listed(3, 63) == 0 && listed(3, 60) == 1);
    assert(same(link_place(58), {19190, 4839, -12319}) && listed(4, 58) == 0); // Bo Peep is at home.

    // Nobody stands on a hiding spot or a moving one: no idle call is muted, and a frame writes nothing.
    hamm.yaw = 2000;
    begin(); cull(nullptr);
    assert(hamm_timer == 200 && shared_timer == 250 && potato_timer == 150 && rex_timer == 100 && hamm.yaw == 2000);

    // Hamm's script runs in sector 3 only. A touch elsewhere gets that sector for the one call. Rex's has no sector.
    self(35).flags |= 0x200;
    stage(1); assert(sector_during == 8 && !bars);
    self(35).flags &= ~0x200;
    hamm.flags |= 0x200;
    stage(1); assert(sector_during == 3 && sector == 8 && bars && !(hamm.flags & 0x200) && script[13] == 1760);
    stage(1); assert(sector_during == 8);

    // His talk record goes with him, turned onto Rex's talk point, and the two facing words follow. The script's ground
    // query finds a floor 300 units below him: he keeps his height.
    int floor = hamm.boundary.y + 9600;
    dialogue_floor = &floor;
    cutscene();
    assert(seen.type == 29 && paths[29] == &records[29] && script[13] == 2872 && script[10] == 824);
    assert(same(seen.points[0], {16574, 1842, -11380}) && same(seen.points[1], rex_home) && same(seen.points[2], {17347, 1395, -11561}));
    assert(hamm.pos.y == hamm.boundary.y);

    // Bo Peep at home talks on the game's own record and stands on the floor that the script finds.
    bars = subtitles = 0;
    on_dialogue(1, 28, nullptr, -1, 0, -1);
    cutscene(); assert(self(1).pos.y == floor && same(seen.points[1], records[28].points[1]));
    end();

    // The next level entry forgets the movers: Hamm's conversation is the game's own again.
    forget_npcs();
    bars = subtitles = 0; dialogue_floor = nullptr;
    on_dialogue(30, 29, nullptr, 3600, 1760, -1);
    cutscene(); assert(same(seen.points[1], records[29].points[1]) && script[13] == 1760);
}

void npcs_on_hiding_spots() {
    andys_house({{"hamm", "rex3"}, {"mt", "rex1"}, {"potato", "rex2"}, {"rex", "hamm"}});
    // Mr. Potato Head on rex2: Rex's home plus the spot's offset. Hamm on rex3 has his own nudge of (83, 0, -16).
    constexpr Point rex2{17558 - 580, 1876 - 7531, -11068 - 1550}, rex3{17558 - 44 + 83, 1876 + 3500, -11068 + 12005 - 16};
    assert(same(self(31).boundary, fixed(rex2)) && same(self(30).boundary, fixed(rex3)));
    // An NPC on a hiding spot does not call out; Bo Peep has the shared countdown. Rex on Hamm's home calls out.
    assert(hamm_timer == muted && shared_timer == muted && potato_timer == muted && rex_timer == 100);
    // Bo Peep's script runs in sector 4, Mr. Potato Head's in sector 6. Buzz's talk point is the spot's, (67, -34, 1015) from him.
    self(1).flags |= 0x200;
    stage(1); assert(sector_during == 4 && script[6] == 1);
    bars = subtitles = 0;
    self(31).flags |= 0x200;
    stage(1); assert(sector_during == 6);
    cutscene();
    assert(same(seen.points[1], rex2) && same(seen.points[0], {rex2.x + 67, rex2.y - 34, rex2.z + 1015}));
}

// A level with made-up homes. Every NPC of its cast has a talk record with Buzz at (300, 0, 400) from him. The tokens of
// Hamm, the Missing Toys giver and the race giver are at (0, -750, 400), (10, -750, 400) and (20, -750, 400) from them.
constexpr Point homes[] = {{100, 0, 200}, {4000, 32, -600}, {-900, 64, 80}, {-8791, 1, 19497}, {700, 0, 9000}};
void level(int f, std::array<int, 5> kinds, Json spots) {
    setup(f);
    if (f != 14) scene.areas = areas; // Tarmac Trouble has no area lists.
    for (int role = 0; role < 5; ++role) {
        const auto [slot, rec] = cast_of(f)->role[role];
        if (slot < 0) continue;
        npc(slot, kinds[role], homes[role]);
        talk_record(rec, {homes[role].x + 300, homes[role].y, homes[role].z + 400}, homes[role]);
    }
    constexpr int owners[] = {Hamm, ToyOwner, RaceGiver};
    for (int i = 0; i < 3; ++i) token(i, 40 + i, {homes[owners[i]].x + 10 * i, homes[owners[i]].y - 750, homes[owners[i]].z + 400}, 1 + i);
    world.options["npc_shuffle"] = 2;
    world.options["npc_spots"][std::string(level_name(f))] = std::move(spots);
    place_npcs(game, world);
}

void riding_spot() {
    meshes[8] = {{320, 64, 128}, 0, 1, {}};
    platforms[0] = {};
    platforms[0].mesh = platforms[0].flags = 8; // The aircraft turns.
    level(14, {10, 60, 0, 62, 60}, {{"hamm", "rex4"}, {"mt", "mt"}, {"rex", "rex"}});
    // Hamm rides the aircraft: its origin plus his place on it. He faces the spot's talk point, which was recorded with
    // the aircraft at another yaw.
    auto& hamm = self(39);
    const Point start = hamm.boundary, token_start = link_place(40);
    const int dx = token_start.x - start.x / 32, dz = token_start.z - start.z / 32, yaw = hamm.yaw;
    assert(same(start, fixed({10 - 4306, 2 + 431, 4 - 7483})) && yaw == 874);
    // He talks, with his token as the reward. Before the next update the aircraft has moved and made a quarter turn: he,
    // his facing, his token, the talk record and the camera targets go with it, and Buzz is on the talk point at his own height.
    begin(); on_dialogue(39, 2, nullptr, -1, 0, 0); cutscene(); end();
    camera_targets.fill({start.x + 320, start.y, start.z});
    meshes[8].origin.x += 3200; platforms[0].angle[1] = 4096;
    buzz_pos = {1, 2, 3};
    begin(); cutscene();
    const Point turned = fixed({110 - 7483, 2 + 431, 4 + 4306}), talk = fixed(seen.points[0]);
    assert(same(hamm.boundary, turned) && same(hamm.pos, turned) && hamm.yaw == ((yaw + 1024) & 4095));
    assert(same(link_place(40), {turned.x / 32 + dz, token_start.y, turned.z / 32 - dx}) && pickups[0].x == turned.x / 32 + dz);
    assert(pickups[0].y == ap::hidden && same(fixed(seen.points[1]), turned) && same(camera_targets[2], {turned.x, turned.y, turned.z - 320}));
    assert(same(buzz_pos, {talk.x, 2, talk.z}) && talk.x != turned.x);
    // Buzz's update moves the aircraft after the frame began. The record of an awarded token has its height.
    meshes[8].origin.z += 6400;
    pickups[0].y = token_start.y;
    cull(nullptr);
    assert(same(hamm.boundary, {turned.x, turned.y, turned.z + 6400}) && same(buzz_pos, {talk.x, 2, talk.z + 6400}));
    meshes[8].origin.y -= 320;
    cull(nullptr); assert(pickups[0].y == token_start.y - 10 && buzz_pos.y == 2);
    end();
    // The conversation ends and the camera cut shows the token: Buzz keeps the talk point until the cut ends.
    bars = subtitles = 0;
    meshes[8].origin.z += 320;
    begin(); assert(buzz_pos.z == talk.z + 6720);
    in_cutscene = 0;
    meshes[8].origin.z += 320;
    cull(nullptr); end(); assert(buzz_pos.z == talk.z + 6720 && hamm.boundary.z == turned.z + 7040);
    // Another camera cut and Rex's conversation leave Buzz alone. Hamm's next conversation ends without a cut.
    in_cutscene = 1;
    begin(); on_dialogue(47, 10, nullptr, -1, 0, -1); cull(nullptr); end();
    assert(buzz_pos.z == talk.z + 6720);
    bars = subtitles = 0;
    on_dialogue(39, 2, nullptr, -1, 0, -1);
    begin(); assert(buzz_pos.z == talk.z + 7040);
    bars = subtitles = in_cutscene = 0;
    meshes[8].origin.z += 320;
    cull(nullptr); end(); assert(buzz_pos.z == talk.z + 7040 && hamm.boundary.z == turned.z + 7360);
}

// Hamm, the Foreman Tike, Mr. Potato Head, Rex and Slinky.
void construction_yard(Json spots) { level(4, {10, 18, 9, 62, 44}, std::move(spots)); }

void race_giver() {
    construction_yard({{"hamm", "rex"}, {"mt", "race"}, {"potato", "potato"}, {"rex", "hamm"}, {"race", "rex5"}});
    // Slinky on rex5 with his nudge (0, -90, 0). His token is at the spot's own token point, without the nudge.
    constexpr Point rex5{-8791 - 3757, 1 + 2, 19497 + 1302};
    assert(same(self(26).boundary, fixed({rex5.x, rex5.y - 90, rex5.z})) && same(link_place(42), {rex5.x - 1734, rex5.y - 750, rex5.z + 737}));
    // The Foreman Tike on Slinky's home: his token appears where Slinky's does.
    assert(same(self(18).boundary, fixed(homes[RaceGiver])) && same(link_place(41), {720, -750, 9400}));
    // Hamm on Rex's home, which has no token: 400 units toward Buzz's talk point and 750 up. Area 0 lists the three tokens.
    assert(same(link_place(40), {-8791 + 240, 1 - 750, 19497 + 320}) && listed(0, 40) == 2 && listed(0, 42) == 0);
    // Slinky has the shared countdown of this level: muted for him, and not for the Foreman Tike on a hiding spot.
    assert(shared_timer == muted && hamm_timer == 200);
    // Only the script of Andy's House tests the sector: a touch of Hamm leaves it alone here.
    self(20).flags |= 0x200;
    stage(4); assert(sector_during == 8);
    construction_yard({{"hamm", "hamm"}, {"mt", "rex1"}, {"potato", "potato"}, {"rex", "rex"}, {"race", "race"}});
    assert(same(self(18).boundary, fixed({-8791 + 21695, 1 - 7499, 19497 + 415})) && shared_timer == 250);
}

// A level with a timed race for five items. Their records and models have the links from `first` on and are listed
// under area 1. The table has a pickup before and after them, and behind its end a record that an earlier level left.
PickupTable start;
void race_level(int f, int first, Json spots) {
    level(f, {10, 18, 9, 62, 44}, std::move(spots));
    table = {};
    table.count = 7;
    for (int i = 0; i < 5; ++i) {
        table.records[1 + i] = {-7425 + 100 * i, ap::hidden, -6450, std::uint8_t(first + i), 0x1b, 0};
        model(first + i, {-7425 + 100 * i, item_y, -6450}, 1);
    }
    table.records[0] = {40, item_y, 50, std::uint8_t(first - 1), 0x1b, 0};
    table.records[6] = {60, item_y, 70, std::uint8_t(first + 5), 0x1b, 0};
    table.records[7] = {80, item_y, 90, std::uint8_t(first), 0x1b, 0};
    start = table;
    race_state = race_event = race_timer = 0;
}
void race(int event) { race_event = event; stage(file); }
Point place(const PickupRecord& item) { return {item.x, item.y, item.z}; }
bool others_untouched() {
    for (int i : {0, 6, 7}) if (std::memcmp(&table.records[i], &start.records[i], sizeof(PickupRecord))) return false;
    return true;
}

void race_course() {
    constexpr Point home = homes[Rex], rex5{home.x - 3757, home.y + 2, home.z + 1302};
    // Slinky at home: the game's course and time stay.
    race_level(4, 110, {{"hamm", "hamm"}, {"mt", "mt"}, {"potato", "potato"}, {"rex", "rex"}, {"race", "race"}});
    race(1); race(2);
    assert(race_timer == 150 && same(place(table.records[1]), {-7425, item_y, -6450}) && listed(1, 110) >= 0 && listed(0, 110) < 0);

    // Slinky on rex5 with his nudge (0, -90, 0). His offer puts the five wrenches and their models on the course of
    // the spot, without the nudge, and lists them under area 0 only. No other pickup moves.
    race_level(4, 110, {{"hamm", "hamm"}, {"mt", "mt"}, {"potato", "potato"}, {"rex", "rex"}, {"race", "rex5"}});
    constexpr Point course[] = {{9604, -631, 388}, {26849, -544, 776}, {27223, -614, -40339}, {-1955, -608, -40424}, {-1310, -615, -9120}};
    const auto on_course = [&] {
        for (int i = 0; i < 5; ++i) {
            const Point at{rex5.x + course[i].x, rex5.y + course[i].y, rex5.z + course[i].z};
            if (!same(place(table.records[1 + i]), at) || !same(link_place(110 + i), at) || listed(0, 110 + i) < 0 || listed(1, 110 + i) >= 0) return false;
        }
        return others_untouched();
    };
    race(1); assert(on_course() && race_timer == 0);
    // The start: 79, the spot's 75 plus 5% rounded up. A later frame and the end of the time leave the countdown alone.
    race(2); assert(race_timer == 179);
    race_timer = 142;
    stage(4); race(0); assert(race_timer == 142);
    // The game has hidden the items. Its next offer shows them at their own heights, and they are placed again.
    race(1); assert(on_course());
    // A win leaves the countdown alone.
    race(2); assert(race_timer == 179); race_timer = 120;
    race(3); assert(race_timer == 120);

    // The race giver on Rex's home in each level with such a race: the links of its items, the place of the first one
    // and the time. The spot of Construction Yard has none, so its race has the game's 50 plus 5%.
    constexpr struct { int file, first, timer; Point item; } races[] = {
        {4, 110, 153, {5031, -1326, -558}}, {5, 97, 148, {4114, -2643, 2822}}, {11, 101, 190, {5109, -678, 9145}}, {13, 56, 163, {-5462, -462, -18162}}};
    for (const auto& [f, first, timer, item] : races) {
        race_level(f, first, {{"rex", "race"}, {"race", "rex"}});
        race(1); race(2);
        assert(same(place(table.records[1]), {home.x + item.x, home.y + item.y, home.z + item.z}) && race_timer == timer && others_untouched());
    }
    // The countdown has two digits: the 95 of rex5 in Airport Infiltration becomes 99.
    race_level(13, 56, {{"race", "rex5"}}); race(1); race(2); assert(race_timer == 199);
}

// A nudge can turn the spot's talk direction or give Buzz a talk point of its own.
void nudged_talk_points() {
    // Al's Toy Barn: Mama Chicken on rex2 is shifted by (163, 22, 187) and turned by 4016. Her token is 400 units
    // toward the spot's talk point, (386, 0, 514), as it is without the nudge.
    level(7, {10, 34, 9, 62, 35}, {{"hamm", "hamm"}, {"mt", "rex2"}, {"potato", "potato"}, {"rex", "rex"}});
    constexpr Point rex2{-8791 + 23434, 1 + 2950, 19497 - 29134};
    assert(same(self(12).boundary, fixed({rex2.x + 163, rex2.y + 22, rex2.z + 187})) && self(12).yaw == 340);
    assert(same(link_place(41), {rex2.x + 240, rex2.y - 750, rex2.z + 320}));
    // Andy's Neighborhood: Sarge on rex1 is shifted by (450, 0, 311), and Buzz stands at (481, -4, -106) from him.
    level(2, {10, 13, 0, 62, 8}, {{"hamm", "hamm"}, {"mt", "rex1"}, {"rex", "rex"}});
    assert(same(self(6).boundary, fixed({-8791 + 5281 + 450, 1 - 148, 19497 - 14451 + 311})) && self(6).yaw == 1165);
}

void hazard_level(int f, int kind = 0) {
    setup(f); world.options["enemy_souls"] = 1; fresh = kind;
    for (int i = 0; i < 11; ++i) { loops[i].count = 2; paths[i] = &loops[i]; }
    presets[shot][0] = 7; posed = lasers = 0;
}
bool script_spawn_lives() { begin(); stage(file); end(); return particles[0].life == 100; }

void hazards() {
    constexpr struct { int file, kind; const char* soul; } kinds[] = {
        {1,12,"Boiling Water"}, {1,34,"Stove Top Burner"}, {1,16,"Stove Top Burner"}, {11,116,"Stove Top Burner"},
        {2,55,"Tree Debris"}, {2,56,"Tree Debris"}, {4,84,"Hot Nails"}, {4,67,"Hot Nails"}, {5,76,"Electricity"},
        {5,93,"Electricity"}, {10,76,"Electricity"}, {7,86,"Toy Aisle Power Shot Balls"}, {7,80,"Basketballs"},
        {8,96,"Zurg Aisle Power Shot Balls"}, {11,92,"Cannonballs"}};
    for (const auto& [f, kind, soul] : kinds) {
        hazard_level(f, kind); particles[1].life = 100; particles[1].kind = 0;
        assert(!script_spawn_lives() && !particles[0].life && particles[1].life == 100);
        world.inventory[std::string("Soul of ") + soul]++; assert(script_spawn_lives());
        hazard_level(f, kind); world.options["enemy_souls"] = 0; assert(script_spawn_lives());
    }
    // Other kinds, and hazard kinds in other levels: Alleys and Gullies has the cannonballs of the Zurg Boats.
    for (int kind : {4, 12, 92}) { hazard_level(5, kind); assert(script_spawn_lives()); }

    shot = 141; hazard_level(10, 79); // Elevator Hop: the fans have no kind of their own; their loops get empty records.
    assert(script_spawn_lives() && counts_during == 0x288 && shot_during == 0 && posed == 0xffff);
    world.inventory["Soul of Fans"]++; posed = 0;
    assert(script_spawn_lives() && counts_during == 0x78f && shot_during == 0 && posed == 0);
    world.inventory["Soul of Flame Vent"]++; world.inventory["Soul of Electricity"]++;
    assert(script_spawn_lives() && counts_during == 0x7ff && shot_during == 7);
    hazard_level(13); assert(script_spawn_lives() && counts_during == 0x7fd && posed == 0xf);

    shot = 13; hazard_level(8);
    assert(script_spawn_lives() && lasers == 0 && shot_during == 0);
    world.inventory["Soul of Zurg Aisle Lasers"]++;
    assert(script_spawn_lives() && lasers == 2 && shot_during == 0);
    hazard_level(8); world.options["enemy_souls"] = 0;
    assert(script_spawn_lives() && lasers == 2 && shot_during == 7);
}
} // namespace

int Game::file() const { return ap::file; }
bool save_binding_ready() { return bound; }
void moves_committed(const World&) {}

std::uintptr_t Game::address(std::string_view name) const {
    static const std::map<std::string_view, std::uintptr_t> symbols = {
        {"Toy2::Game::MainLoop", 1000}, {"Toy2::Game::UpdateActors", 2000}, {"Toy2::Actor::RotatingHint", 3000},
        {"Toy2::Camera::CullActors", reinterpret_cast<std::uintptr_t>(on_cull)},
        {"Toy2::HandleLevelInteractions", reinterpret_cast<std::uintptr_t>(on_stage)},
        {"Toy2::Cutscene::Update", reinterpret_cast<std::uintptr_t>(on_cutscene)},
        {"Toy2::Dialogue::Begin", reinterpret_cast<std::uintptr_t>(on_dialogue)},
        {"Toy2::g_levelActors", reinterpret_cast<std::uintptr_t>(slots)},
        {"Toy2::g_levelTransition", reinterpret_cast<std::uintptr_t>(&transition)},
        {"Toy2::g_buzzActor", reinterpret_cast<std::uintptr_t>(&buzz_pos)}, {"Toy2::Camera::g_inCutscene", reinterpret_cast<std::uintptr_t>(&in_cutscene)},
        {"Toy2::Levels::g_recordData", reinterpret_cast<std::uintptr_t>(paths)}, {"Renderer::g_enableCinematicBars", reinterpret_cast<std::uintptr_t>(&bars)},
        {"Toy2::Dialogue::g_unk50A518", reinterpret_cast<std::uintptr_t>(&subtitles)}, {"Toy2::Dialogue::g_dialogueScript", reinterpret_cast<std::uintptr_t>(script)},
        {"Toy2::Camera::g_unk50A294", reinterpret_cast<std::uintptr_t>(&cursor)}, {"Toy2::Gadget::g_unk830CA4", reinterpret_cast<std::uintptr_t>(&rex_timer)},
        {"Toy2::Camera::g_scriptedCameraState", reinterpret_cast<std::uintptr_t>(camera_targets.data())},
        {"Toy2::Gadget::g_unk830C98", reinterpret_cast<std::uintptr_t>(&hamm_timer)}, {"Toy2::Gadget::g_unk830D34", reinterpret_cast<std::uintptr_t>(&potato_timer)},
        {"Toy2::Gadget::g_periodicHintSoundTimer", reinterpret_cast<std::uintptr_t>(&shared_timer)}, {"Toy2::g_curSectorCopy1", reinterpret_cast<std::uintptr_t>(&sector)},
        {"RawLoader::g_creatureListRam", reinterpret_cast<std::uintptr_t>(creatures)}, {"Toy2::Collectables::g_pickupSlots", reinterpret_cast<std::uintptr_t>(tokens)},
        {"Toy2::Collectables::g_pickupTable", reinterpret_cast<std::uintptr_t>(&table)},
        {"Toy2::g_unk52F2F8", reinterpret_cast<std::uintptr_t>(&race_state)}, {"Toy2::g_unk52AD64", reinterpret_cast<std::uintptr_t>(&race_timer)},
        {"Nu3D::Link::SetPositionRawAndCommit", reinterpret_cast<std::uintptr_t>(on_move)},
        {"Toy2::Collision::g_collisionMeshInstances", reinterpret_cast<std::uintptr_t>(meshes)},
        {"Toy2::Platform::g_platformDescriptors", reinterpret_cast<std::uintptr_t>(platforms)},
        {"NGNLoader::g_ngnImage", reinterpret_cast<std::uintptr_t>(&image)},
        {"Nu3D::Particles::g_particleInstances", reinterpret_cast<std::uintptr_t>(particles)},
        {"AudioManager::g_soundEffectPresets", reinterpret_cast<std::uintptr_t>(presets)},
        {"Nu3D::Link::SetRotationRelative8bit", reinterpret_cast<std::uintptr_t>(on_pose)},
        {"Toy2::AlsSpaceLand::Interactions", 4000}, {"Toy2::AlsSpaceLand::FireLaser", reinterpret_cast<std::uintptr_t>(on_laser)},
        {"Toy2::AndysNeighborhood::g_unk52F664", reinterpret_cast<std::uintptr_t>(&arena)},
        {"Toy2::ElevatorHop::g_unk52FC4C", reinterpret_cast<std::uintptr_t>(&arena)},
        {"Toy2::AlsToyBarn::g_unk52FA14", reinterpret_cast<std::uintptr_t>(&arena)},
        {"Toy2::AlsSpaceLand::g_unk52FAE0", reinterpret_cast<std::uintptr_t>(&arena)},
    };
    return symbols.at(name);
}

bool register_game_call(std::uintptr_t site, std::uintptr_t original, std::uintptr_t replacement, std::string&) {
    if (original == reinterpret_cast<std::uintptr_t>(on_cull) && site == 2000 + 0xfc) cull = reinterpret_cast<decltype(cull)>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_stage) && site == 1000 + 0x1a1) stage = reinterpret_cast<decltype(stage)>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_cutscene) && site == 1000 + 0x152) cutscene = reinterpret_cast<decltype(cutscene)>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_dialogue) && site == 3000 + 0x180) dialogue = reinterpret_cast<decltype(dialogue)>(replacement);
    else if (original == reinterpret_cast<std::uintptr_t>(on_laser) && (site == 4000 + 0x3ba || site == 4000 + 0x3c1)) laser[site == 4000 + 0x3c1] = reinterpret_cast<decltype(&on_laser)>(replacement);
    else return false;
    return true;
}
} // namespace ap

int main() {
    std::string reason;
    assert(ap::install_soul_hooks(ap::game, reason));
    ap::actors_and_arenas(); ap::final_showdown(); ap::rex_checks(); ap::rex_hiding_spots();
    ap::arena_and_rex_dialogue(7, 5, 0, 5); ap::arena_and_rex_dialogue(8, 1, 40, 17);
    ap::arena_and_rex_dialogue(2, 3, 26, 9); // The waiting state of the Zurg Kite's arena is not the 200 that retracts its tail.
    ap::hamm_and_rex_swapped(); ap::npcs_on_hiding_spots(); ap::riding_spot(); ap::race_giver(); ap::race_course(); ap::nudged_talk_points(); ap::hazards();
}
