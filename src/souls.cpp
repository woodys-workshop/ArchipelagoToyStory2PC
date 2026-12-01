#include "souls.hpp"
#include "russian_subtitle.hpp"
#include "api.hpp"
#include "hooks.hpp"
#include "save_binding.hpp"

#include <bitset>
#include <cmath>
#include <cstddef>

namespace ap {
namespace {
struct Point { int x, y, z; };
Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Point fixed(Point p) { return {32 * p.x, 32 * p.y, 32 * p.z}; }

// The original executable is i386. Its actor pool always contains 64 of these records.
struct Actor {
    Point pos;
    std::int16_t pitch, yaw, roll, animation, creature;
    std::byte model[0x2a];
    std::uint16_t flags;
    std::int16_t visibility;
    int vx, gravity, vz;
    Point boundary, target;
    int target_yaw;
    std::int8_t area;
    std::byte ai[0x23];
    int floor;
    std::uint32_t behavior, spawn;
};
static_assert(sizeof(Actor) == 0x9c && offsetof(Actor, flags) == 0x40 && offsetof(Actor, area) == 0x6c && offsetof(Actor, floor) == 0x90);

struct TalkPath { std::uint16_t count, type; Point point[38]; }; // Point 0: where Buzz stands. Point 1: the speaker.
struct CameraTargets { Point pos, focus, eye; };
struct Mesh { Point origin; int platform; std::uint32_t tree; std::byte bounds[32]; };
struct Platform { Point origin; std::int16_t angles[3]; std::byte motion[30]; std::int16_t mesh, flags; };
static_assert(sizeof(Mesh) == 0x34 && sizeof(Platform) == 0x34 && offsetof(Platform, mesh) == 0x30);

struct Scaler { std::byte model[0x8c]; int flags; };
struct Link { std::byte transform[0x30]; Scaler* scaler; };
struct SceneImage { std::byte scene[0x4c]; Link* links; int link_count; };
static_assert(sizeof(void*) != 4 || (offsetof(SceneImage, links) == 0x4c && offsetof(SceneImage, link_count) == 0x50));

enum Group { NPC, Toy, Enemy, Lock, Mini, Boss };
constexpr const char* options[] = {"npc_souls", "missing_toy_souls", "enemy_souls", "lock_souls", "miniboss_souls", "boss_souls"};
struct Rule { Group group; const char* item; };
// Indexed by the PC creature field. Cot latches and the paint can are actors without an AP soul.
constexpr Rule creatures[] = {
    {}, {NPC,"Soul of Woody"}, {}, {Enemy,"Soul of Bouncer Zurg Robot"}, {Enemy,"Soul of Propeller Zurg Robot"},
    {Mini,"Soul of Tin Robot"}, {Toy,"Soul of Sheep"}, {NPC,"Soul of Bo Peep"}, {NPC,"Soul of RC Car"},
    {NPC,"Soul of Mr. Potato Head"}, {NPC,"Soul of Hamm"}, {}, {Enemy,"Soul of Lawnmower"}, {Toy,"Soul of Soldier"},
    {Enemy,"Soul of Zurg Car"}, {Mini,"Soul of Zurg Kite"}, {Boss,"Soul of Slime Time"}, {},
    {NPC,"Soul of Foreman Tike"}, {Toy,"Soul of Worker Tike"}, {Enemy,"Soul of Floating Zurg Robot"},
    {Enemy,"Soul of Zurg Soldier"}, {Mini,"Soul of Jackhammer"}, {Toy,"Soul of Mouse"},
    {Enemy,"Soul of Plane"}, {Enemy,"Soul of Plane"}, {Mini,"Soul of Dinosaur"}, {Enemy,"Soul of Zurg Boat"},
    {Toy,"Soul of Chick"}, {Enemy,"Soul of Hula Hoop"}, {Lock,"Soul of Lock"}, {Mini,"Soul of Spider Gunro"},
    {Mini,"Soul of Clown Top"}, {Enemy,"Soul of Snake"}, {NPC,"Soul of Mama Chicken"}, {NPC,"Soul of Papa Chicken"},
    {NPC,"Soul of Mothership"}, {NPC,"Soul of Flying Saucer"}, {Toy,"Soul of Alien"}, {NPC,"Soul of Jessie"},
    {Toy,"Soul of Critter"}, {Enemy,"Soul of Vulture"}, {NPC,"Soul of Bullseye"}, {Toy,"Soul of Duck"},
    {NPC,"Soul of Slinky"}, {Mini,"Soul of Gunslinger"}, {Enemy,"Soul of Gunman"}, {Mini,"Soul of Buzz Lightyear Buggy"},
    {Boss,"Soul of Bombs Away"}, {NPC,"Soul of Rocky Gibraltar"}, {Toy,"Soul of Passenger Tike"},
    {Toy,"Soul of Passenger Tike"}, {Toy,"Soul of Passenger Tike"}, {NPC,"Soul of Pilot Tike"},
    {Boss,"Soul of Toy Barn Encounter"}, {Boss,"Soul of Toy Barn Encounter"}, {}, {Boss,"Soul of Zurg"},
    {Mini,"Soul of Blacksmith"}, {Toy,"Soul of Luggage"}, {NPC,"Soul of Luggage Handler Tike"},
    {Mini,"Soul of Stinky Pete"}, {NPC,"Soul of Rex"}
};
static_assert(std::size(creatures) == 63);

Rule actor_rule(int file, int slot, int id) {
    if (file == 2 && slot == 6 && id == 13) return {NPC, "Soul of Sarge"};
    if (file == 5 && slot == 19 && id == 43) return {NPC, "Soul of Mother Duck"};
    if (file == 10 && id == 23) {
        if (slot == 0) return {NPC, "Soul of Mama Mouse"};
        if (slot == 22) return {NPC, "Soul of Papa Mouse"};
    }
    return id > 0 && id < static_cast<int>(std::size(creatures)) ? creatures[id] : Rule{};
}

struct Arena { int creature; const char* progress; };
constexpr Arena arenas[] = {
    {}, {5,nullptr}, {15,"Toy2::AndysNeighborhood::g_unk52F664"}, {16,nullptr},
    {22,"Toy2::ConstructionYard::g_unk52F804"}, {32,"Toy2::AlleysAndGullies::g_unk52F8E8"}, {48,nullptr},
    {26,"Toy2::AlsToyBarn::g_unk52FA14"}, {47,"Toy2::AlsSpaceLand::g_unk52FAE0"}, {54,nullptr},
    {31,"Toy2::ElevatorHop::g_unk52FC4C"}, {45,"Toy2::AlsPenthouse::g_unk52FD40"}, {57,nullptr},
    {61,"Toy2::AirportInfiltration::g_unk52FF1C"}, {58,"Toy2::TarmacTrouble::g_unk52FFAC"}, {}
};

bool missing_actor(const World& state, int file, Rule rule) {
    if (!rule.item) return false;
    if (file == 15 && rule.group == Mini) {
        if (!state.option("require_final_showdown_souls")) return false;
        if (!state.option("miniboss_souls"))
            return state.option("boss_souls") && !state.count("Soul of Stinky Pete");
    }
    return state.option(options[rule.group]) && !state.count(rule.item);
}

struct RexScene { int file, slot, record, points; Point spawn; };
// PC RAW creature 62 and the actor/record passed to Actor::RotatingHint in each level.
constexpr RexScene scenes[] = {
    {1,35,39,18,{17558,1876,-11068}}, {2,27,11,38,{8451,149,13949}},
    {4,17,35,16,{-8791,1,19497}}, {5,34,20,30,{7666,0,13697}},
    {7,31,11,30,{-13495,-2999,17117}}, {8,41,5,30,{12450,0,6655}},
    {10,23,38,18,{-5745,-10001,-115}}, {11,12,20,18,{2081,6001,1441}},
    {13,33,34,18,{10814,0,22764}}, {14,47,10,30,{-32077,-899,-6263}}
};

struct Spot {
    const char* area;
    Point offset, buzz, on_platform;
    int turn, mesh;
    double platform_yaw;
    bool place_buzz, always_visible_area;
};
#include "rex_placements.inc"
static_assert(std::size(rex_spots) == std::size(scenes));

constexpr double radians_per_unit = 6.2831853071795864769 / 4096;
struct Rotation {
    double c, s;
    explicit Rotation(double yaw) : c(std::cos(yaw * radians_per_unit)), s(std::sin(yaw * radians_per_unit)) {}
    Point apply(Point p) const {
        return {static_cast<int>(std::lround(p.x * c + p.z * s)), p.y,
                static_cast<int>(std::lround(p.z * c - p.x * s))};
    }
};

// State of the current native update; souls_frame clears it before and after.
struct Frame {
    int file = 0;
    std::bitset<64> hidden;
    bool blocked = false, relocated = false, show_rex = false;
    const Spot* ride = nullptr;
    double platform_turn = 0;
    const RexScene* rex = nullptr;
    TalkPath path{};
    int* hidden_lid = nullptr;
};
Frame tick;
constexpr const char* rex_lines[] = {
    "congratulations on finding me buzz! have an ^ap item^!",
    "sorry buzz, that was all i had! find me in another level!",
    "buzz can't you see i'm busy standing around shouting at you! go bother ^hamm^ or something...",
    "buzz are you ^bk'd^? is that why you keep talking to me?",
    "..."
};
constexpr const char16_t* russian_rex_lines[] = {
    u"ты нашёл меня, базз! возьми ^предмет ап^!",
    u"прости, базз, у меня больше ничего нет! ищи меня на другом уровне!",
    u"базз, я же занят: стою тут и кричу! лучше спроси ^хэмма^...",
    u"базз, ты ^застрял^? поэтому ты всё время говоришь со мной?",
    u"..."
};
static_assert(std::size(rex_lines) == std::size(russian_rex_lines));
int repeat_file = 0, next_rex_line = 1;
Game* current_game = nullptr;
void (*native_level)(int);
void (*native_cull)(void*);
void (*native_cutscene)();
void (*native_dialogue)(int, int, const char*, int, int, int);

Actor* actors(Game& game) { return reinterpret_cast<Actor*>(game.address("Toy2::g_levelActors")); }
TalkPath** records(Game& game) { return reinterpret_cast<TalkPath**>(game.address("Toy2::Levels::g_recordData")); }

bool gate_active() {
    if (!tick.file || !save_binding_ready()) return false;
    std::lock_guard lock(world_mutex);
    return world.ready && tick.file == current_game->file();
}

bool relocate_rex(Game& game, Actor& actor, const RexScene& scene, const Spot& spot) {
    const auto* path = records(game)[scene.record];
    if (!path || path->type != scene.record || path->count != scene.points || actor.creature != 62) return false;
    Point at = scene.spawn + spot.offset;
    double turn = spot.turn;
    double platform_turn = 0;
    if (spot.mesh >= 0) {
        const auto& mesh = reinterpret_cast<const Mesh*>(game.address("Toy2::Collision::g_collisionMeshInstances"))[spot.mesh];
        if (!mesh.tree || mesh.platform < 0 || mesh.platform >= 32) return false;
        const auto& platform = reinterpret_cast<const Platform*>(game.address("Toy2::Platform::g_platformDescriptors"))[mesh.platform];
        if (platform.mesh != spot.mesh) return false;
        // The elevator translates; the aircraft translates and turns about its Y axis.
        double yaw = platform.flags & 8 ? platform.angles[1] / 4.0 : 0.0;
        at = Point{mesh.origin.x / 32, mesh.origin.y / 32, mesh.origin.z / 32} + Rotation(yaw).apply(spot.on_platform);
        platform_turn = yaw - spot.platform_yaw;
        turn += platform_turn;
        tick.ride = &spot;
        tick.platform_turn = yaw;
    }
    const Rotation rotation(turn);
    tick.path.count = path->count;
    tick.path.type = path->type;
    for (int i = 0; i < scene.points; ++i) {
        auto delta = path->point[i] - path->point[1];
        tick.path.point[i] = at + rotation.apply(delta);
        tick.path.point[i].y = path->point[i].y + at.y - scene.spawn.y;
    }
    tick.path.point[1] = at;
    if (spot.place_buzz) tick.path.point[0] = at + Rotation(platform_turn).apply(spot.buzz);

    auto direction = tick.path.point[0] - at;
    int yaw = static_cast<int>(std::lround(std::atan2(direction.x, direction.z) / radians_per_unit)) & 4095;
    actor.pos = actor.boundary = actor.target = fixed(at);
    actor.floor = actor.pos.y;
    actor.target_yaw = actor.yaw = static_cast<std::int16_t>(yaw);
    tick.show_rex = spot.always_visible_area;
    return true;
}

class RexRecord {
    TalkPath*& entry;
    TalkPath* original;
public:
    RexRecord() : entry(records(*current_game)[tick.rex->record]), original(entry) { entry = &tick.path; }
    ~RexRecord() { entry = original; }
};

bool talking_to_rex() {
    auto script = current_game->address("Toy2::Dialogue::g_dialogueScript");
    auto cursor = current_game->at<std::uintptr_t>("Toy2::Camera::g_unk50A294");
    const auto* words = reinterpret_cast<const int*>(script);
    // The dialogue script has 23 words: word 1 is the record, words 6 and 12 the speaker's actor slot.
    return current_game->at<int>("Renderer::g_enableCinematicBars") == 1 &&
           current_game->at<int>("Toy2::Dialogue::g_unk50A518") && cursor >= script && cursor < script + 23 * sizeof(int) &&
           words[1] == tick.rex->record && words[6] == tick.rex->slot && words[12] == tick.rex->slot;
}

void cutscene() {
    static int last_file = 0;
    static Point last_position;
    static double last_turn;
    if (!tick.relocated || !gate_active() || !talking_to_rex()) {
        last_file = 0;
        native_cutscene();
        return;
    }
    if (tick.ride) {
        const Point position = fixed(tick.path.point[1]);
        if (last_file == tick.file) {
            // Cutscene::Update leaves the camera targets still when the path reaches its end.
            const Rotation turn(tick.platform_turn - last_turn);
            auto& camera = current_game->at<CameraTargets>("Toy2::Camera::g_scriptedCameraState");
            for (auto* p : {&camera.pos, &camera.focus, &camera.eye}) *p = position + turn.apply(*p - last_position);
        }
        last_position = position;
        last_turn = tick.platform_turn;
    }
    RexRecord use_placement;
    native_cutscene();
    // The dialogue's ground query can miss Rex's hiding spot or snap him to a different floor.
    auto& rex = actors(*current_game)[tick.rex->slot];
    rex.pos.y = rex.boundary.y;
    last_file = tick.ride && talking_to_rex() ? tick.file : 0;
}

void rex_dialogue(int actor, int record, const char* text, int angle, int camera, int reward) {
    bool eligible = tick.rex && tick.rex->slot == actor && tick.rex->record == record && gate_active();
    // Dialogue::Begin writes the shared camera script operands even when it rejects a busy conversation.
    if (eligible && current_game->at<int>("Renderer::g_enableCinematicBars")) return;
    std::string name, translated;
    int line = 0;
    if (eligible) {
        name = std::string(level_name(tick.file)) + " - Talk to Rex";
        std::lock_guard lock(world_mutex);
        eligible = world.ready && world.active(name);
        if (eligible) {
            line = world.checked(name) ? next_rex_line : 0;
            if (current_game->region == "russian") {
                translated = russian_subtitle(russian_rex_lines[line]);
                text = translated.c_str();
            } else text = rex_lines[line];
        }
    }
    if (eligible && tick.relocated) {
        RexRecord use_placement;
        native_dialogue(actor, record, text, angle, camera, reward);
    } else {
        native_dialogue(actor, record, text, angle, camera, reward);
    }
    if (eligible && talking_to_rex()) {
        std::lock_guard lock(world_mutex);
        if (world.ready && save_binding_ready()) {
            world.check(name);
            if (line > 0 && line + 1 < static_cast<int>(std::size(rex_lines))) next_rex_line = line + 1;
        }
    }
}

void cull(void* camera) {
    if ((!tick.hidden.any() && !tick.show_rex) || !gate_active()) {
        native_cull(camera);
        return;
    }
    auto* slots = actors(*current_game);
    // Buzz's gameplay update has advanced the moving floor since the camera script ran.
    if (tick.ride) relocate_rex(*current_game, slots[tick.rex->slot], *tick.rex, *tick.ride);
    if (tick.show_rex) {
        auto& area = slots[tick.rex->slot].area;
        const auto original = area;
        area = 0;
        native_cull(camera);
        area = original;
    } else {
        native_cull(camera);
    }
    // UpdateActors removes 0x2000 entries before AI, damage, collision and rendering.
    for (std::size_t i = 0; i < tick.hidden.size(); ++i) {
        if (tick.hidden[i]) slots[i].flags = (slots[i].flags & ~0x203u) | 0x2000u;
    }
}

void level_script(int file) {
    const auto* arena = file == tick.file ? arenas[file].progress : nullptr;
    // A relocated Rex can share a miniboss intro trigger. Keep the unstarted arena pending until Rex finishes.
    const bool wait_for_rex = tick.relocated && arena && current_game->at<int>(arena) == 0 &&
        ((actors(*current_game)[tick.rex->slot].flags & 0x200) || talking_to_rex());
    if ((!tick.blocked && !wait_for_rex) || file != tick.file || !gate_active()) {
        native_level(file);
        return;
    }
    if (file % 3 == 0) return;
    if (!arena) {
        native_level(file); // The Tin Robot starts its own fight in its AI callback.
        return;
    }
    auto& stage = current_game->at<int>(arena);
    const int original = stage;
    // The kite's terminal state also retracts its separate tail without awarding its token.
    stage = file == 2 ? 200 : -1;
    native_level(file);
    stage = original;
}

} // namespace

int missing_final_souls(const World& state) {
    int missing = 0;
    if (state.option("require_final_showdown_souls")) {
        if (state.option("miniboss_souls")) {
            for (int id : {61, 45, 58}) missing += !state.count(creatures[id].item); // Stinky Pete, Gunslinger, Blacksmith
        } else if (state.option("boss_souls")) {
            missing += !state.count("Soul of Stinky Pete");
        }
    }
    const int pair = state.option("require_woody_jessie_souls");
    if (pair & 1) missing += !state.count("Soul of Woody");
    if (pair & 2) missing += !state.count("Soul of Jessie");
    return missing;
}

bool boss_souls_ready(const World& state, int file) {
    if (file < 1 || file > 15) return false;
    if (file == 15) return !missing_final_souls(state);
    if (missing_actor(state, file, creatures[arenas[file].creature])) return false;
    // The saucer can start without its reinforcements, but each wave ends only when both of its actors reach phase 0.
    if (file == 9 && state.option("enemy_souls")) {
        for (int id : {3, 4, 14, 20, 21}) if (!state.count(creatures[id].item)) return false; // Bouncer, Propeller, Car, Floating, Soldier
    }
    return true;
}

std::string rex_spot_area(std::string_view level, int spot) {
    if (spot >= 1 && spot <= 5) {
        for (std::size_t i = 0; i < std::size(scenes); ++i) {
            if (level == level_name(scenes[i].file)) return rex_spots[i][spot - 1].area;
        }
    }
    return {};
}

void souls_frame(Game& game, World& state, bool after) {
    if (tick.hidden_lid) *tick.hidden_lid &= ~1;
    tick = {};
    if (after) return;
    const int file = game.file();
    if (file != repeat_file || game.at<std::int16_t>("Toy2::g_levelTransition")) {
        repeat_file = file;
        next_rex_line = 1;
    }
    tick.file = file;
    tick.blocked = file == 15 ? missing_final_souls(state) > 0 : missing_actor(state, file, creatures[arenas[file].creature]);
    if (file == 3 && tick.blocked) {
        // Slime Time's trash can lid is scenery at link 0, independent of the boss actor.
        auto* image = game.at<SceneImage*>("NGNLoader::g_ngnImage");
        if (image && image->links && image->link_count > 0 && image->links[0].scaler) {
            auto& flags = image->links[0].scaler->flags;
            if (!(flags & 1)) {
                flags |= 1;
                tick.hidden_lid = &flags;
            }
        }
    }
    auto* slots = actors(game);
    for (int i = 0; i < 64; ++i) {
        if (missing_actor(state, file, actor_rule(file, i, slots[i].creature))) {
            tick.hidden.set(i);
            slots[i].flags &= ~0x203u;
        }
    }
    const int mode = state.option("rexsanity");
    if (!mode) return;
    for (std::size_t i = 0; i < std::size(scenes); ++i) {
        const auto& scene = scenes[i];
        if (scene.file != file || slots[scene.slot].creature != 62 || tick.hidden[scene.slot]) continue;
        if (mode == 2) {
            const int spot = state.options.at("rex_spots").at(level_name(file)).get<int>();
            if (!relocate_rex(game, slots[scene.slot], scene, rex_spots[i][spot - 1])) {
                tick.hidden.set(scene.slot);
                slots[scene.slot].flags &= ~0x203u;
                return;
            }
            tick.relocated = true;
            game.at<int>("Toy2::Gadget::g_unk830CA4") = 600; // Reset only Rex's idle call timer.
        }
        tick.rex = &scene;
        return;
    }
}

bool install_soul_hooks(Game& game, std::string& reason) {
    current_game = &game;
    const auto main = game.address("Toy2::Game::MainLoop");
    const auto update = game.address("Toy2::Game::UpdateActors");
    const auto hint = game.address("Toy2::Actor::RotatingHint");
    native_cull = reinterpret_cast<decltype(native_cull)>(game.address("Toy2::Camera::CullActors"));
    native_level = reinterpret_cast<decltype(native_level)>(game.address("Toy2::HandleLevelInteractions"));
    native_cutscene = reinterpret_cast<decltype(native_cutscene)>(game.address("Toy2::Cutscene::Update"));
    native_dialogue = reinterpret_cast<decltype(native_dialogue)>(game.address("Toy2::Dialogue::Begin"));
    return register_game_call(update + 0xfc, native_cull, &cull, reason) &&
           register_game_call(main + 0x1a1, native_level, &level_script, reason) &&
           register_game_call(main + 0x152, native_cutscene, &cutscene, reason) &&
           register_game_call(hint + 0x180, native_dialogue, &rex_dialogue, reason);
}
}
