#include "api.hpp"
#include "commands.hpp"
#include "hooks.hpp"
#include "level_records.hpp"
#include "missions.hpp"
#include "moves.hpp"
#include "overlay.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <random>
#include <stdexcept>

namespace ap {
namespace {

const Game* pc;
int (*native_intro)(int, int);
int (*native_dispatch)(int);
int (*native_track)(int, int);

struct RopeRecord { std::uint16_t count, type; std::int32_t base[3], mode, height; };
static_assert(offsetof(RopeRecord, mode) == 0x10);
struct MoveableObject {
    Point at;
    std::int32_t direction[2];
    std::int16_t fall, push_state, progress, length, heading, node, first_node, path, platform, model;
};
static_assert(offsetof(MoveableObject, push_state) == 0x16 && sizeof(MoveableObject) == 0x28);
struct Path { std::uint16_t count, type; Point nodes[6]; };

// The remembered boxes as {level file, box}. The room has them as "b0" to "b17" in this order.
constexpr int boxes[][2] = {{1, 3}, {1, 4}, {1, 5}, {1, 6}, {2, 0}, {2, 1}, {4, 1}, {5, 0}, {5, 1}, {5, 2}, {5, 3},
                            {7, 0}, {7, 1}, {8, 0}, {8, 1}, {11, 1}, {11, 2}, {13, 0}};
// This visit: its frames so far, and its boxes as {node, progress, x, y, z}, as put back or last recorded and as in the previous frame.
struct { unsigned frames = 0; Json placed, previous; } visit;

// Set an entry of the room's record of boxes and level shortcuts.
void remember(World& state, const std::string& key, Json value) {
    state.boxes[key] = value;
    state.outgoing.push_back({{"cmd", "Remember"}, {"value", {{key, std::move(value)}}}});
}

bool valid_box(const Json& saved, int nodes) {
    return saved.is_array() && saved.size() == 5 && in_range(saved[0], 0, nodes - 1) && in_range(saved[1], 0, INT16_MAX) &&
           in_range(saved[2], INT32_MIN, INT32_MAX) && in_range(saved[3], INT32_MIN, INT32_MAX) && in_range(saved[4], INT32_MIN, INT32_MAX);
}

// The foot of the last drop at or before a node, else node 0: how far back the game lets a box be pushed.
int last_drop(const Path& path, int node) {
    while (node > 0 && (path.nodes[node - 1].x != path.nodes[node].x || path.nodes[node - 1].z != path.nodes[node].z)) --node;
    return node;
}

void remembered_boxes(const Game& game, World& state, int file) {
    // Put back in both of a visit's first two frames: Alleys and Gullies clears box 1's progress in the frame in which box 2 starts its board's fall.
    const bool put_back = visit.frames++ < 2;
    for (std::size_t i = 0; i < std::size(boxes); ++i) {
        if (boxes[i][0] != file) continue;
        auto& box = game.at<MoveableObject[10]>("Toy2::MoveableObject::g_moveableObjects")[boxes[i][1]];
        const auto* path = game.at<Path*[96]>("Toy2::Levels::g_recordData")[box.path];
        // A put-back's landing made the node itself the back limit. On the path's last node that stays: nothing leads on from there.
        if (!box.fall && box.node < path->count - 1) box.first_node = last_drop(*path, box.node);
        const auto key = "b" + std::to_string(i);
        Json now = {box.node, box.progress, box.at.x, box.at.y, box.at.z};
        auto& last = visit.placed[key];
        if (!put_back) {
            // Left alone: at rest and where it was a frame ago.
            if (state.online && !box.fall && box.push_state >= 0 && now == visit.previous[key] && now != last) remember(state, key, last = now);
            visit.previous[key] = std::move(now);
            continue;
        }
        last = now;
        const auto saved = state.boxes.find(key);
        if (saved == state.boxes.end() || *saved == now || !valid_box(*saved, path->count)) continue;
        box.node = (*saved)[0];
        box.progress = (*saved)[1];
        box.push_state = 0; // /shortcuts on can put back a box that is sliding to a drop.
        // A box resting at the foot of a drop starts at its top. The level reacts to the fall: Andy's House tips box 3 over.
        const bool dropped = !box.progress && box.node > 0 && last_drop(*path, box.node) == box.node;
        box.at = {(*saved)[2], 32 * path->nodes[box.node - dropped].y, (*saved)[4]};
        box.fall = 2; // The game's landing sets the segment up and moves the model and the collision.
        reinterpret_cast<void (*)(int, int)>(game.address("Toy2::Levels::Method3"))(boxes[i][1], 0); // Hides its push icon.
        last = *saved;
    }
}

// What a level does when a shortcut opens, for the client to do again on a later visit.
enum Step { none, set, raise, turn, hide, solid, pass, scale, lower, slide, pole };
struct Action {
    Step step;
    int a = 0, b = 0, c = 0, d = 0;
    const char* word = nullptr; // set: a word other than the shortcut's own
};
struct Shortcut {
    int file, bit; // Bits 0-13 are the room's mask, 14-18 its entries "s0" to "s4".
    const char* word;
    int index;
    unsigned mask; // The bits of word[index] that tell whether the shortcut is closed.
    Action actions[8];
    unsigned closed = 0; // Their value while it is closed.
};

constexpr char yard[] = "Toy2::ConstructionYard::g_unk52F784", hop[] = "Toy2::ElevatorHop::g_unk52FC14", fuses[] = "Toy2::AlsPenthouse::g_unk52FD58";
constexpr Shortcut rows[] = {
    // The Neighborhood rope: the level extends the climbable pole and positions both model links during the drop.
    {2, 0, "Toy2::AndysNeighborhood::g_unk52F6A8", 0, ~0u, {{pole}, {set, 2}}},
    // Switches: turn {platform, model, pitch, roll}, then its arrow and its flag.
    {4, 1, yard, 0, 1, {{turn, 22, 65, -384, 0}, {hide, 4}, {raise}}},
    {4, 2, yard, 0, 2, {{turn, 23, 66, -384, 0}, {hide, 5}, {raise}}},
    {4, 3, yard, 0, 4, {{turn, 24, 67, -384, 0}, {hide, 6}, {raise}}},
    {10, 4, hop, 0, 1, {{turn, 4, 17, 384, 0}, {hide, 0}, {raise}}},
    {10, 5, hop, 0, 2, {{turn, 5, 16, 0, 384}, {hide, 4}, {raise}}},
    {10, 6, hop, 0, 4, {{set, 1, 0, 0, 0, "Toy2::ElevatorHop::g_unk52FC50"}, {set, 1, 0, 0, 0, "Toy2::ElevatorHop::g_unk52FC30"},
                        {set, 1, 0, 0, 0, "Toy2::ElevatorHop::g_unk52FCD8"}, {pass, 19}, {hide, 1}, {hide, 2}, {hide, 3}, {raise}}},
    // The level's own writes when Buzz stands on the arcade cabinet. The cup then slides off and falls to the floor.
    {8, 7, "Toy2::AlsSpaceLand::g_unk52FB8C", 0, ~0u, {{slide, 2}, {set, 1}}},
    // A fuse per cannon: 0 intact, 60 down to 1 after a stomp on its button, -1 blown up by the level when it runs out.
    {11, 8, fuses, 0, ~0u, {{set, 1}, {hide, 9}}},
    {11, 9, fuses, 1, ~0u, {{set, 1}, {hide, 7}}},
    {11, 10, fuses, 2, ~0u, {{set, 1}, {hide, 8}}},
    {11, 11, fuses, 3, ~0u, {{set, 1}, {hide, 4}}},
    {11, 12, fuses, 4, ~0u, {{set, 1}, {hide, 6}}},
    {11, 13, fuses, 5, ~0u, {{set, 1}, {hide, 5}}},
    // Andy's Room drawer, one step before open. The level opens the last step and draws it.
    {1, 14, "Toy2::AndysHouse::g_link21Scale", 0, ~0u, {{solid, 8}, {set, 4095}}},
    // The Neighborhood's first board by its angle: 750 upright, less once a push has leaned it. Flat, the level settles it and turns both models.
    {2, 15, "Toy2::AndysNeighborhood::g_unk52F5F0", 0, ~0u, {{pass, 2}, {pass, 3}, {solid, 4}, {set, 0}}, 750},
    // Its second board, one step before flat. The level finishes the fall and turns both models.
    {2, 16, "Toy2::AndysNeighborhood::g_unk52F5EC", 0, ~0u, {{pass, 11}, {solid, 12}, {set, 580}}},
    // The car's two buttons as a stomp leaves them, one step before fully pressed. The level then tilts the car.
    {2, 17, "Toy2::AndysNeighborhood::g_unk52F610", 0, ~0u,
     {{set, 1, 0, 0, 0, "Toy2::AndysNeighborhood::g_unk52F6C8"}, {set, 1, 0, 0, 0, "Toy2::AndysNeighborhood::g_unk52F6CC"}, {hide, 0}, {hide, 1},
      {scale, 32, 4096, 4096, 4096}, {scale, 33, 4096, 4096, 4096}, {scale, 34}, {scale, 35}}},
    // The fan button as a stomp leaves it. The level spins the fan up.
    {5, 18, "Toy2::AlleysAndGullies::g_unk52F938", 0, 1,
     {{lower, 4, 3600}, {scale, 16, 4096, 2400, 4096}, {scale, 17, 4096, 2400, 4096}, {hide, 0}, {raise}}},
};

void reopen(const Game& game, const Shortcut& shortcut, int& word) {
    for (const auto& [step, a, b, c, d, other] : shortcut.actions) {
        if (step == set) (other ? game.at<int>(other) : word) = a;
        else if (step == raise) word |= shortcut.mask;
        else if (step == turn) {
            reinterpret_cast<void (*)(int, std::int16_t, std::int16_t, std::int16_t)>(game.address("Toy2::Platform::SetRotationAngles"))(a, c, 0, d);
            reinterpret_cast<void (*)(int, int, int, int)>(game.address("Nu3D::Link::SetRotationRelative8bit"))(b, c, 0, d);
        } else if (step == hide) reinterpret_cast<void (*)(int, int)>(game.address("Toy2::Levels::Method3"))(a, 1);
        else if (step == solid) reinterpret_cast<void (*)(int)>(game.address("Toy2::Collision::MarkPlatformAsMoving"))(a);
        else if (step == pass) reinterpret_cast<void (*)(int)>(game.address("Toy2::Platform::DisableCollision"))(a);
        else if (step == scale) reinterpret_cast<void (*)(int, int, int, int)>(game.address("Nu3D::Link::SetScaleFromFixedOffsets"))(a, b, c, d);
        else if (step == lower) {
            int origin[3];
            reinterpret_cast<void (*)(int, int*)>(game.address("Toy2::Platform::GetOrigin"))(a, origin);
            reinterpret_cast<void (*)(int, int, int, int)>(game.address("Toy2::Platform::SetOrigin"))(a, origin[0], origin[1] + b, origin[2]);
        } else if (step == slide) game.at<MoveableObject[3]>("Toy2::MoveableObject::g_moveableObjects")[a].push_state = -1;
        else if (step == pole) {
            auto* rope = game.at<RopeRecord*[96]>("Toy2::Levels::g_recordData")[61];
            if (!rope || rope->type != 61 || rope->count < 2) throw std::runtime_error("Missing Neighborhood rope");
            rope->mode = 2;
        }
    }
}

void shortcuts(const Game& game, World& state, int file) {
    if (state.local.contains("shortcuts_off")) return; // /shortcuts off
    remembered_boxes(game, state, file);
    const int saved = state.local.value("shortcuts", 0);
    int observed = 0;
    for (const auto& shortcut : rows) {
        if (shortcut.file != file) continue;
        auto& word = (&game.at<int>(shortcut.word))[shortcut.index];
        const auto key = "s" + std::to_string(shortcut.bit - 14);
        const bool remembered = shortcut.bit < 14 ? saved >> shortcut.bit & 1 : state.boxes.contains(key);
        if ((word & shortcut.mask) == shortcut.closed) {
            if (remembered) reopen(game, shortcut, word);
        } else if (shortcut.bit < 14) observed |= 1 << shortcut.bit;
        else if (!remembered && state.online) remember(state, key, 1);
    }
    if (observed & ~saved) state.local["shortcuts"] = saved | observed;
}

constexpr int track_count = 22;
constexpr const char* tracks[track_count] = {
    "Andy's House", "Andy's Neighborhood", "Bombs Away!", "Construction Yard", "Alleys and Gullies", "Slime Time",
    "Al's Toy Barn", "Al's Space Land", "Toy Barn Encounter", "Elevator Hop", "Al's Penthouse", "The Evil Emperor Zurg",
    "Airport Infiltration", "Tarmac Trouble", "Prospector Showdown", "Miniboss Theme", "Minigame Theme", "Game Over",
    "Credits", "You've Got a Friend in Me", "Title Screen", "Level Complete"
};

// The game chooses its own cue. Only the WAV opened for that cue changes.
std::array<int, track_count> playlist{};
int music_file = -1;
int discs_before = -1;
constexpr int wait_for_poll = -2, wait_for_neutral = -1;
int previous_song_chord = wait_for_poll;
bool back_released = false;

int choose_song(const World& state, int original) {
    switch (state.option("music_randomizer_mode")) {
    case 1: return state.options.at("music_normal_map").at(original).get<int>();
    case 2: {
        static std::minstd_rand rng(static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()));
        return std::uniform_int_distribution<int>(0, track_count - 1)(rng);
    }
    case 3: return state.option("oops_all_bangers_song");
    default: return original;
    }
}

void prepare_music(const World& state, int file) {
    for (int i = 0; i < track_count; ++i) playlist[i] = i;
    music_file = file;
    int stage = pc->at<std::int16_t>("Toy2::g_levelIndex");
    if (stage >= 0 && stage < 15) playlist[stage] = choose_song(state, stage);
    playlist[15] = choose_song(state, 15);
    playlist[16] = choose_song(state, 16);
}

int play_track(int cue, int loop) {
    int song = cue;
    if (cue >= 0 && cue < track_count && save_binding_ready()) {
        const int file = pc->file();
        std::lock_guard lock(world_mutex);
        // The map and the other file 16 scenes loop "You've Got a Friend in Me".
        if (world.ready && file == 16 && cue == 19) song = choose_song(world, 19);
        else if (world.ready && music_file > 0 && file == music_file) song = playlist[cue];
    }
    const int result = native_track(song, loop);
    // Pause resumes by the natural track index. PlayLevelMusic also compares the original looping cue.
    if (result && song != cue) pc->at<int>("AudioManager::g_curTrackIndex") = cue;
    return result;
}

int level_intro(int file, int demo) {
    music_file = -1;
    reset_extra_buttons();
    visit = {};
    pc->at<int>("Toy2::AndysHouse::g_link21Scale") = 0; // Andy's House shuts its drawer on entry and keeps this word.
    if (!demo && file >= 1 && file <= 15 && file == pc->file() && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        if (world.ready) {
            record_scene(world, file); // The entry prompt comes before the first gameplay frame.
            prepare_music(world, file);
            // The intro's noninteractive branch performs its normal backdrop and tint cleanup without a confirm.
            if (quick_loads_enabled(world) && (file == 15 || !movie_trap_pending(world))) demo = 1;
        }
    }
    return native_intro(file, demo);
}

// Quick Loads skips the regular-level recap, the only screen Run requests at this call.
int recap_screen(int screen) {
    if (pc->file() == 0 && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        if (world.ready && quick_loads_enabled(world) && !movie_trap_pending(world)) return 1;
    }
    const int result = native_dispatch(screen);
    pc->at<int>("Toy2::g_savePromptPending") = 0; // The recap requests the save prompt for a new token.
    return result;
}

constexpr int cancel = 0x1000, fire = 0x8000, left = 0x100, right = 0x200;

struct Binding { int key; std::uint32_t actions; };
struct ControlProfile { int header[2]; Binding bindings[38]; };
static_assert(offsetof(ControlProfile, bindings) == 8 && sizeof(Binding) == 8);

bool back_available(const Game& game) {
    unsigned b_actions = 0;
    for (const auto& binding : game.at<ControlProfile>("SaveManager::g_save99Data").bindings) {
        if (binding.key == 0x406 && binding.actions) return false; // Back has a game action.
        if (binding.key == 0x401) b_actions |= binding.actions;
        else if (binding.key >= 0x400 && (binding.actions & cancel)) return false;
    }
    return (b_actions & (fire | cancel)) == (fire | cancel);
}

void extra_buttons(const Game& game, World& state, int file) {
    const auto now = game.at<std::uint16_t>("InputManager::g_curButtonsPressed");
    const auto before = game.at<std::uint16_t>("InputManager::g_prevButtonsPressed");
    const int shoulder = now & (left | right);
    // The first pre-update on return still has the preceding frame's input. Let the game poll once.
    if (previous_song_chord == wait_for_poll) {
        previous_song_chord = wait_for_neutral;
        return;
    }
    if (previous_song_chord == wait_for_neutral) {
        if (!(now & (cancel | fire | left | right))) previous_song_chord = 0;
        return;
    }
    if (!back_released) back_released = game.back_button_is(false);
    const bool modifier = (now & cancel) || (shoulder && back_released && game.back_button_is(true) && back_available(game));
    const int chord = modifier ? shoulder : 0;
    const int pressed = chord & ~previous_song_chord;
    previous_song_chord = chord;
    if (!pressed || chord == (left | right) || ((now | before) & fire)) return;
    if (!state.option("skip_song") || state.option("music_randomizer_mode") == 3 || music_file != file) return;
    const int cue = game.at<int>("AudioManager::g_curTrackIndex");
    if (cue < 0 || cue > 16 || cue != game.at<int>("AudioManager::g_curLoopingTrack") ||
        !game.at<std::uintptr_t>("AudioManager::g_musicSoundBuffer")) return;
    const int song = (playlist[cue] + (shoulder == right ? 1 : track_count - 1)) % track_count;
    if (native_track(song, 1)) {
        game.at<int>("AudioManager::g_curTrackIndex") = cue;
        playlist[cue] = song;
        queue_overlay(state, OverlayCategory::system, {{std::string("Now Playing: ") + tracks[song]}});
    }
}

} // namespace

void reset_extra_buttons() {
    previous_song_chord = wait_for_poll;
    back_released = false;
}

bool install_extras(const Game& game, std::string& reason) {
    pc = &game;
    native_intro = reinterpret_cast<decltype(native_intro)>(game.address("Toy2::ShowLevelIntroScreen"));
    native_dispatch = reinterpret_cast<decltype(native_dispatch)>(game.address("Toy2::ScreenDispatcher"));
    native_track = reinterpret_cast<decltype(native_track)>(game.address("AudioManager::PlayTrackByIndex"));
    return register_game_call(game.address("Toy2::EnterLevel") + 0xd8, native_intro, level_intro, reason) &&
           register_game_call(game.address("Toy2::Run") + 0x4a6, native_dispatch, recap_screen, reason) &&
           register_game_call(game.address("AudioManager::PlayMusicLooping") + 0x3c, native_track, play_track, reason);
}

void extras_frame(Game& game, World& state, bool after) {
    const int file = game.file();
    if (!state.ready) {
        reset_extra_buttons();
        return;
    }
    const bool interrupted = game.at<std::int16_t>("Toy2::g_levelTransition") || game.at<std::int16_t>("Toy2::g_isPaused");
    const bool accept_buttons = !interrupted && game.focused();
    if (!accept_buttons) reset_extra_buttons();
    if (!after) {
        discs_before = -1;
        if (interrupted) return;
        if ((file == 4 || file == 5 || file == 7) && state.option("disc_launcher_fill_pockets"))
            discs_before = game.at<int>("Toy2::g_discLauncherTimer");
        if (state.option("disable_falling_animation")) {
            auto& fall = game.at<int>("Toy2::Buzz::g_unk53C838");
            if (fall > 0) fall = 0;
        }
        if (accept_buttons) extra_buttons(game, state, file);
    } else {
        if (discs_before >= 0) {
            auto& discs = game.at<int>("Toy2::g_discLauncherTimer");
            if (discs > discs_before) discs = 30;
        }
        shortcuts(game, state, file);
    }
}
} // namespace ap
