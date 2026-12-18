#include "souls.hpp"
#include "russian_subtitle.hpp"
#include "hooks.hpp"
#include "level_records.hpp"
#include "npcs.hpp"

#include <bitset>
#include <cmath>
#include <cstddef>
#include <optional>

namespace ap {
namespace {
Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Point fixed(Point p) { return {32 * p.x, 32 * p.y, 32 * p.z}; }
Point units(Point p) { return {p.x / 32, p.y / 32, p.z / 32}; }

struct TalkPath { std::uint16_t count, type; Point point[64]; }; // Point 0: where Buzz stands. Point 1: the speaker.
struct CameraTargets { Point pos, focus, eye; };
struct Mesh { Point origin; int platform; std::uint32_t tree; std::byte bounds[32]; };
struct Platform { Point origin; std::int16_t angles[3]; std::byte motion[30]; std::int16_t mesh, flags; };
static_assert(sizeof(Mesh) == 0x34 && sizeof(Platform) == 0x34 && offsetof(Platform, mesh) == 0x30);

struct Scaler { std::byte model[0x84]; int area, packed, flags; };
struct Link { float pos[3]; std::byte transform[0x24]; Scaler* scaler; std::byte matrix[0x40]; };
struct AreaEntry { AreaEntry* next; Scaler* scaler; };
struct Area { AreaEntry* scalers; void* portals; };
struct SceneImage { std::byte scene[0x4c]; Link* links; int link_count; std::byte paths[0x200]; Area* areas; };
static_assert(sizeof(void*) != 4 || (sizeof(Link) == 0x74 && offsetof(SceneImage, links) == 0x4c && offsetof(SceneImage, areas) == 0x254));
struct TokenSlot { int link, state; std::int32_t* y; int timer; }; // Toy2::Collectables::g_pickupSlots: Hamm, Missing Toys, race.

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

constexpr int token_slots[] = {0, 1, -1, -1, 2}; // A role's entry of g_pickupSlots, or -1: Mr. Potato Head and Rex give no token.
// Countdowns of the idle calls. The Missing Toys givers and the race givers share one.
constexpr const char* call_timers[] = {"Toy2::Gadget::g_unk830C98", "Toy2::Gadget::g_periodicHintSoundTimer",
    "Toy2::Gadget::g_unk830D34", "Toy2::Gadget::g_unk830CA4", "Toy2::Gadget::g_periodicHintSoundTimer"};

// A spot is 0-4 for the home of that role and 5-9 for Rex's hiding spots.
struct HidingSpot { Point offset, buzz, on_platform; int mesh; double platform_yaw; }; // offset: from Rex's home.
struct Nudge { int file, creature, spot; Point shift; int turn; bool place_buzz; Point buzz; };
struct TokenPoint { int file, spot; Point offset; };
struct Course { int file, spot, time; Point item[5]; }; // Item offsets from the spot.
#include "npc_placements.inc"
static_assert(std::size(hiding_spots) == std::size(casts));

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
    std::bitset<256> gone; // Particle kinds of the missing hazards, then their other parts.
    unsigned sound = 0, records = 0, links = 0;
    bool lasers = false, blocked = false;
    std::bitset<64> hidden;
    const Speaker* rex = nullptr;
    int* hidden_lid = nullptr;
};
Frame tick;

// An NPC who stands away from his home during this visit. Positions are in talk record units, 1/32 of an actor's.
struct Mover {
    int slot = -1;
    PickupRecord* token = nullptr;
    Point home, spot, shift, buzz, token_offset; // spot: the place without his nudge. buzz: Buzz's talk point from him.
    const HidingSpot* ride = nullptr;
    const Course* course = nullptr;
    Point at, to_buzz; // With the platform's motion.
    double platform_yaw = 0;
    bool holds_buzz = false; // A rider, from the start of his conversation to the end of the camera cut that follows it.
};
Mover movers[5];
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
int next_rex_line = 1;
Game* current_game = nullptr;
void (*native_level)(int);
void (*native_laser)(int);
void (*native_cull)(void*);
void (*native_cutscene)();
void (*native_dialogue)(int, int, const char*, int, int, int);

Actor* actors(Game& game) { return reinterpret_cast<Actor*>(game.address("Toy2::g_levelActors")); }
TalkPath** records(Game& game) { return reinterpret_cast<TalkPath**>(game.address("Toy2::Levels::g_recordData")); }

int yaw_of(Point direction) {
    return static_cast<int>(std::lround(std::atan2(direction.x, direction.z) / radians_per_unit)) & 4095;
}

// The scene draws a model with the sector of its area. Area 0 is drawn in every sector.
void draw_everywhere(Game& game, int link) {
    auto& image = *game.at<SceneImage*>("NGNLoader::g_ngnImage");
    auto* scaler = image.links[link].scaler;
    if (!image.areas) return; // Tarmac Trouble has no areas.
    for (auto** entry = &image.areas[scaler->area].scalers; *entry; entry = &(*entry)->next) {
        if ((*entry)->scaler != scaler) continue;
        auto* moved = *entry;
        *entry = moved->next;
        moved->next = image.areas[0].scalers;
        image.areas[0].scalers = moved;
        return;
    }
}

bool talking_to(int slot) {
    auto script = current_game->address("Toy2::Dialogue::g_dialogueScript");
    auto cursor = current_game->at<std::uintptr_t>("Toy2::Camera::g_unk50A294");
    const auto* words = reinterpret_cast<const int*>(script);
    // The dialogue script has 23 words: word 1 is the record, words 6 and 12 the speaker's actor slot.
    return current_game->at<int>("Renderer::g_enableCinematicBars") && current_game->at<int>("Toy2::Dialogue::g_unk50A518") &&
           cursor >= script && cursor < script + 23 * sizeof(int) && words[6] == slot && words[12] == slot;
}

// Puts a mover and his token on his spot. A riding spot moves with its platform.
void stand(Game& game, Mover& mover) {
    Point spot = mover.spot;
    double turn = 0;
    if (const auto* ride = mover.ride) {
        const auto& mesh = reinterpret_cast<const Mesh*>(game.address("Toy2::Collision::g_collisionMeshInstances"))[ride->mesh];
        const auto& platform = reinterpret_cast<const Platform*>(game.address("Toy2::Platform::g_platformDescriptors"))[mesh.platform];
        // The elevator translates; the aircraft translates and turns about its Y axis.
        mover.platform_yaw = platform.flags & 8 ? platform.angles[1] / 4.0 : 0.0;
        spot = units(mesh.origin) + Rotation(mover.platform_yaw).apply(ride->on_platform);
        turn = mover.platform_yaw - ride->platform_yaw;
    }
    mover.at = spot + mover.shift;
    mover.to_buzz = Rotation(turn).apply(mover.buzz);
    // The game lets a standing Buzz drift on a moving floor. Beside a rider he keeps his talk point; his height stays the game's.
    mover.holds_buzz = mover.ride && (mover.holds_buzz || talking_to(mover.slot)) && (game.at<std::int16_t>("Toy2::Camera::g_inCutscene") & 1);
    auto& buzz = game.at<Point>("Toy2::g_buzzActor");
    if (mover.holds_buzz) buzz = {fixed(mover.at + mover.to_buzz).x, buzz.y, fixed(mover.at + mover.to_buzz).z};
    auto& actor = actors(game)[mover.slot];
    actor.pos = actor.boundary = actor.target = fixed(mover.at);
    actor.flags |= 0x20; // The target's height is his ground, also where the game finds no floor.
    actor.target_yaw = actor.yaw = static_cast<std::int16_t>(yaw_of(mover.to_buzz));
    auto* spawn = reinterpret_cast<std::uint8_t*>(game.address("RawLoader::g_creatureListRam")) + mover.slot * 0x20;
    spawn[0xf] = actor.yaw >> 4; // An NPC with a turn speed turns back to the facing byte of his spawn record.
    spawn[0x1f] = 0; // With a movement speed, as Hamm of Construction Yard has, Buzz's touch pushes him off the spot.
    if (mover.token) move_pickup(game, *mover.token, spot + Rotation(turn).apply(mover.token_offset));
}

const Mover* talker() {
    for (const auto& mover : movers) if (mover.slot >= 0 && talking_to(mover.slot)) return &mover;
    return nullptr;
}

void cutscene() {
    static const Mover* last = nullptr;
    static Point last_position;
    static double last_turn;
    const Mover* mover = talker();
    if (!mover) {
        last = nullptr;
        native_cutscene();
        return;
    }
    // The talk record goes with the speaker: point 1 is his place, point 0 Buzz's, the rest the camera path.
    auto* words = reinterpret_cast<int*>(current_game->address("Toy2::Dialogue::g_dialogueScript"));
    auto& record = records(*current_game)[words[1]];
    TalkPath path{};
    const Rotation rotation(yaw_of(mover->to_buzz) - yaw_of(record->point[0] - record->point[1]));
    path.count = std::min<std::uint16_t>(record->count, std::size(path.point));
    path.type = record->type;
    for (int i = 0; i < path.count; ++i) {
        path.point[i] = mover->at + rotation.apply(record->point[i] - record->point[1]);
        path.point[i].y = record->point[i].y + mover->at.y - mover->home.y;
    }
    path.point[1] = mover->at;
    path.point[0] = mover->at + mover->to_buzz;
    // The level script's angles suit the home spot. Word 13 turns the speaker, word 10 Buzz.
    words[13] = yaw_of(mover->to_buzz);
    words[10] = (words[13] - 2048) & 4095;
    if (mover->ride) {
        const Point position = fixed(mover->at);
        if (last == mover) {
            // Cutscene::Update leaves the camera targets still when the path reaches its end.
            const Rotation turn(mover->platform_yaw - last_turn);
            auto& camera = current_game->at<CameraTargets>("Toy2::Camera::g_scriptedCameraState");
            for (auto* p : {&camera.pos, &camera.focus, &camera.eye}) *p = position + turn.apply(*p - last_position);
        }
        last_position = position;
        last_turn = mover->platform_yaw;
    }
    ScopedValue use_placement(record, &path);
    native_cutscene();
    // The dialogue's ground query can miss the spot or snap the speaker to a different floor.
    auto& actor = actors(*current_game)[mover->slot];
    actor.pos.y = actor.boundary.y;
    last = mover->ride && talker() == mover ? mover : nullptr;
}

void rex_dialogue(int actor, int record, const char* text, int angle, int camera, int reward) {
    bool eligible = tick.rex && tick.rex->slot == actor && tick.rex->record == record;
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
            translated = localized(current_game->region == "russian", rex_lines[line], russian_rex_lines[line]);
            text = translated.c_str();
        }
    }
    native_dialogue(actor, record, text, angle, camera, reward);
    if (eligible && talking_to(actor)) {
        std::lock_guard lock(world_mutex);
        if (world.ready && save_binding_ready()) {
            world.check(name);
            if (line > 0 && line + 1 < static_cast<int>(std::size(rex_lines))) next_rex_line = line + 1;
        }
    }
}

void cull(void* camera) {
    auto* slots = actors(*current_game);
    // Buzz's gameplay update has advanced the moving floor since the camera script ran.
    for (auto& mover : movers) if (mover.ride) stand(*current_game, mover);
    native_cull(camera);
    // UpdateActors removes 0x2000 entries before AI, damage, collision and rendering.
    for (std::size_t i = 0; i < tick.hidden.size(); ++i) {
        if (tick.hidden[i]) slots[i].flags = (slots[i].flags & ~0x203u) | 0x2000u;
    }
}

// A moved race giver's five items and his time. The game's offer shows the items at their own heights, so each offer places them.
void run_course(Game& game, int file, int racing) {
    const auto& racer = movers[RaceGiver];
    if (!racer.course) return;
    if (racing == 2) game.at<int>("Toy2::g_unk52AD64") = 100 + racer.course->time; // The game's word is 100 plus the time left.
    if (racing != 1) return;
    const int first = file == 4 ? 110 : file == 5 ? 97 : file == 11 ? 101 : 56; // The five items have successive scene links.
    auto& table = game.at<PickupTable>("Toy2::Collectables::g_pickupTable");
    for (unsigned i = 0; i < table.count && i < std::size(table.records); ++i) {
        auto& record = table.records[i];
        const unsigned item = record.link - first;
        if (item >= 5) continue;
        move_pickup(game, record, racer.spot + racer.course->item[item]);
        draw_everywhere(game, record.link);
    }
}

void level_script(int file) {
    const auto* arena = file == tick.file ? arenas[file].progress : nullptr;
    static bool busy = false; // A mover is touched or talks, or the camera cut that follows his conversation runs.
    busy = busy && (current_game->at<std::int16_t>("Toy2::Camera::g_inCutscene") & 1);
    std::optional<ScopedValue<int>> sector;
    for (int role = 0; role < 5; ++role) {
        if (movers[role].slot < 0) continue;
        const bool touched = actors(*current_game)[movers[role].slot].flags & 0x200;
        busy |= touched || talking_to(movers[role].slot);
        // Andy's House runs the scripts of Hamm, Bo Peep and Mr. Potato Head only in the sectors of their homes.
        constexpr int home_sectors[] = {3, 4, 6};
        if (touched && file == 1 && role <= Potato && !sector)
            sector.emplace(current_game->at<int>("Toy2::g_curSectorCopy1"), home_sectors[role]);
    }
    // A mover can share a miniboss intro trigger. Keep the unstarted arena pending while he is busy.
    const bool wait_for_talk = busy && arena && current_game->at<int>(arena) == 0;
    const bool blocked = (tick.blocked || wait_for_talk) && file == tick.file;
    if (blocked && file % 3 == 0) return;
    std::optional<ScopedValue<int>> pending;
    // The kite's terminal state also retracts its separate tail without awarding its token.
    if (blocked && arena) pending.emplace(current_game->at<int>(arena), file == 2 && tick.blocked ? 200 : -1);
    const int& racing = current_game->at<int>("Toy2::g_unk52F2F8");
    const int before = racing;
    native_level(file); // Without an arena state, the Tin Robot starts its own fight in its AI callback.
    if (racing != before) run_course(*current_game, file, racing);
}

struct Particle { std::byte motion[0x24]; std::int16_t life; std::byte sprite[7]; std::uint8_t kind; std::byte draw[14]; };
struct Sound { std::int16_t preset[8]; };
static_assert(sizeof(Particle) == 0x3c && offsetof(Particle, life) == 0x24 && offsetof(Particle, kind) == 0x2d);

// A level hazard: particle kinds, spawn sound, point records and model links of its script loops (bit n is number n), lasers.
struct Hazard { const char* item; int file; std::uint8_t kinds[2]; unsigned sound = 0, records = 0, links = 0; bool lasers = false; };
constexpr Hazard hazards[] = {
    {"Soul of Boiling Water", 1, {12}}, {"Soul of Stove Top Burner", 1, {34, 16}}, {"Soul of Stove Top Burner", 11, {116}},
    {"Soul of Tree Debris", 2, {55, 56}}, {"Soul of Hot Nails", 4, {84, 67}},
    {"Soul of Electricity", 5, {76, 93}, 164}, {"Soul of Electricity", 10, {76}, 141},
    {"Soul of Toy Aisle Power Shot Balls", 7, {86}, 116}, {"Soul of Basketballs", 7, {80}},
    {"Soul of Zurg Aisle Power Shot Balls", 8, {96}, 13}, {"Soul of Zurg Aisle Lasers", 8, {}, 0, 0, 0, true},
    {"Soul of Cannonballs", 11, {92}, 146}, {"Soul of Flame Vent", 10, {}, 0, 0x70},
    {"Soul of Fans", 10, {}, 0, 0x507, 0xffff}, {"Soul of Fans", 13, {}, 0, 0x2, 0xf}
};

void laser(int index) { if (!tick.lasers) native_laser(index); }

// The level script without the hazards whose souls are missing.
void hazard_script(int file) {
    std::optional<ScopedValue<std::uint16_t>> empty[32];
    for (int i = 0; i < 32; ++i) if (tick.records >> i & 1) empty[i].emplace(records(*current_game)[i]->count, 0);
    std::optional<ScopedValue<Sound>> silent;
    if (tick.sound) silent.emplace(current_game->at<Sound[218]>("AudioManager::g_soundEffectPresets")[tick.sound], Sound{});
    level_script(file);
    auto& particles = current_game->at<Particle[64]>("Nu3D::Particles::g_particleInstances");
    for (auto& particle : particles) if (tick.gone[particle.kind]) particle.life = 0; // The script's spawns never update, draw or touch.
    auto pose = reinterpret_cast<void (*)(int, int, int, int)>(current_game->address("Nu3D::Link::SetRotationRelative8bit"));
    for (int i = 0; i < 32; ++i) if (tick.links >> i & 1) pose(i, 0, 0, 0); // The script has turned the blades.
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

void souls_frame(Game& game, World& state, bool after) {
    if (tick.hidden_lid) *tick.hidden_lid &= ~1;
    tick = {};
    if (after) return;
    const int file = game.file();
    if (game.at<std::int16_t>("Toy2::g_levelTransition")) next_rex_line = 1; // Every death and level exit runs such frames.
    tick.file = file;
    for (const auto& hazard : hazards) {
        if (hazard.file != file || !missing_actor(state, file, {Enemy, hazard.item})) continue;
        for (auto kind : hazard.kinds) if (kind) tick.gone.set(kind);
        tick.sound |= hazard.sound; // At most one row of a file has a sound.
        tick.records |= hazard.records;
        tick.links |= hazard.links;
        tick.lasers |= hazard.lasers;
    }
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
    for (auto& mover : movers) if (mover.ride) stand(game, mover);
    const auto* cast = cast_of(file);
    if (!cast || !state.option("rexsanity")) return;
    const auto& rex = cast->role[Rex];
    if (slots[rex.slot].creature == 62 && !tick.hidden[rex.slot]) tick.rex = &rex;
}

void move_pickup(Game& game, PickupRecord& record, Point to) {
    record.x = to.x;
    record.z = to.z;
    if (record.y != hidden) record.y = to.y;
    reinterpret_cast<void (*)(int, int, int, int)>(game.address("Nu3D::Link::SetPositionRawAndCommit"))(record.link, to.x, to.y, to.z);
}

void forget_npcs() { for (auto& mover : movers) mover = {}; }

void place_npcs(Game& game, const World& state) {
    const int file = game.file();
    const auto* cast = cast_of(file);
    if (!cast || !state.option("npc_shuffle")) return;
    const auto& spots = state.options.at("npc_spots").at(level_name(file));
    const auto& tokens = game.at<TokenSlot[5]>("Toy2::Collectables::g_pickupSlots");
    const auto* links = game.at<SceneImage*>("NGNLoader::g_ngnImage")->links;
    // The homes, Buzz's talk points and the tokens of the shuffled NPCs, before anything moves.
    Point home[5]{}, buzz[5]{}, token[5]{};
    for (int role = 0; role < 5; ++role) {
        const auto& speaker = cast->role[role];
        if (!spots.contains(role_names[role])) continue;
        home[role] = units(actors(game)[speaker.slot].boundary);
        buzz[role] = records(game)[speaker.record]->point[0] - home[role];
        if (token_slots[role] < 0) continue;
        const float* pos = links[tokens[token_slots[role]].link].pos;
        token[role] = Point{static_cast<int>(pos[0]), static_cast<int>(pos[1]), static_cast<int>(pos[2])} - home[role];
    }
    for (int role = 0; role < 5; ++role) {
        const int spot = spot_index(spots.value(role_names[role], role_names[role]));
        if (spot == role) continue;
        auto& mover = movers[role];
        mover.slot = cast->role[role].slot;
        mover.home = home[role];
        if (spot < 5) {
            mover.spot = home[spot];
            mover.buzz = buzz[spot];
        } else {
            const auto& hide = hiding_spots[cast - casts][spot - 5];
            mover.spot = home[Rex] + hide.offset;
            mover.buzz = hide.buzz;
            if (hide.mesh >= 0) mover.ride = &hide;
            // A countdown this long keeps his idle call silent for the visit. Of the two who share one, the role that does not
            // own it leaves it alone: the race giver beside Bo Peep, Sarge and Jessie, the Missing Toys giver in the other levels.
            if (role != (file == 1 || file == 2 || file == 11 ? RaceGiver : ToyOwner))
                game.at<int>(call_timers[role]) = std::numeric_limits<int>::max();
        }
        // His token: the spot's own point, else the owner's offset on a home, else 400 units toward Buzz and 750 up.
        const double scale = 400 / std::max(1.0, std::hypot(mover.buzz.x, mover.buzz.z));
        mover.token_offset = {static_cast<int>(std::lround(scale * mover.buzz.x)), -750,
                              static_cast<int>(std::lround(scale * mover.buzz.z))};
        if (spot < 5 && token_slots[spot] >= 0) mover.token_offset = token[spot];
        for (const auto& point : token_points) if (point.file == file && point.spot == spot) mover.token_offset = point.offset;
        for (const auto& nudge : nudges) {
            if (nudge.file != file || nudge.creature != actors(game)[mover.slot].creature || nudge.spot != spot) continue;
            mover.shift = nudge.shift;
            mover.buzz = nudge.place_buzz ? nudge.buzz : Rotation(nudge.turn).apply(mover.buzz);
        }
        for (const auto& course : courses) if (role == RaceGiver && course.file == file && course.spot == spot) mover.course = &course;
        if (token_slots[role] >= 0) {
            mover.token = reinterpret_cast<PickupRecord*>(tokens[token_slots[role]].y - 1); // The slot points at its record's y.
            draw_everywhere(game, mover.token->link);
        }
        stand(game, mover);
    }
}

bool install_soul_hooks(Game& game, std::string& reason) {
    current_game = &game;
    const auto main = game.address("Toy2::Game::MainLoop");
    const auto update = game.address("Toy2::Game::UpdateActors");
    const auto hint = game.address("Toy2::Actor::RotatingHint");
    const auto space = game.address("Toy2::AlsSpaceLand::Interactions");
    native_cull = reinterpret_cast<decltype(native_cull)>(game.address("Toy2::Camera::CullActors"));
    native_level = reinterpret_cast<decltype(native_level)>(game.address("Toy2::HandleLevelInteractions"));
    native_laser = reinterpret_cast<decltype(native_laser)>(game.address("Toy2::AlsSpaceLand::FireLaser"));
    native_cutscene = reinterpret_cast<decltype(native_cutscene)>(game.address("Toy2::Cutscene::Update"));
    native_dialogue = reinterpret_cast<decltype(native_dialogue)>(game.address("Toy2::Dialogue::Begin"));
    return register_game_call(update + 0xfc, native_cull, &cull, reason) &&
           register_game_call(main + 0x1a1, native_level, &hazard_script, reason) &&
           register_game_call(space + 0x3ba, native_laser, &laser, reason) &&
           register_game_call(space + 0x3c1, native_laser, &laser, reason) &&
           register_game_call(main + 0x152, native_cutscene, &cutscene, reason) &&
           register_game_call(hint + 0x180, native_dialogue, &rex_dialogue, reason);
}
}
