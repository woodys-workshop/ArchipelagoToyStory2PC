#include "extras.hpp"
#include "api.hpp"
#include "commands.hpp"
#include "hooks.hpp"
#include "missions.hpp"
#include "moves.hpp"
#include "overlay.hpp"
#include "save_binding.hpp"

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
void (*native_loop)(std::int16_t);

struct Point { std::int32_t x, y, z; };
struct RopeRecord { std::uint16_t count, type; Point base; std::int32_t mode, height; };
static_assert(offsetof(RopeRecord, mode) == 0x10);
struct MoveableObject { char position_and_segment[0x16]; std::int16_t push_state; char progress_and_path[0x10]; };
static_assert(offsetof(MoveableObject, push_state) == 0x16 && sizeof(MoveableObject) == 0x28);

struct Switch {
    int platform, model, arrow;
    std::int16_t pitch, roll;
};

constexpr Switch yard_switches[] = {{22, 65, 4, -384, 0}, {23, 66, 5, -384, 0}, {24, 67, 6, -384, 0}};
constexpr Switch hop_switches[] = {{4, 17, 0, 384, 0}, {5, 16, 4, 0, 384}};
constexpr int cannon_arrows[] = {9, 7, 8, 4, 6, 5};

void hide_arrow(const Game& game, int marker) {
    auto hide = reinterpret_cast<void (*)(int, int)>(game.address("Toy2::Levels::Method3"));
    hide(marker, 1);
}

void restore_switch(const Game& game, const Switch& lever) {
    auto platform = reinterpret_cast<void (*)(int, std::int16_t, std::int16_t, std::int16_t)>(game.address("Toy2::Platform::SetRotationAngles"));
    auto model = reinterpret_cast<void (*)(int, int, int, int)>(game.address("Nu3D::Link::SetRotationRelative8bit"));
    platform(lever.platform, lever.pitch, 0, lever.roll);
    model(lever.model, lever.pitch, 0, lever.roll);
    hide_arrow(game, lever.arrow);
}

void shortcuts(const Game& game, World& state, int file) {
    if ((file != 2 && file != 4 && file != 8 && file != 10 && file != 11) || !state.option("remembered_shortcuts")) return;
    const int saved = state.local.value("shortcuts", 0);
    int observed;
    if (file == 2) {
        auto& drop_speed = game.at<int>("Toy2::AndysNeighborhood::g_unk52F6A8");
        observed = drop_speed != 0;
        if ((saved & 1) && !observed) {
            auto* rope = game.at<RopeRecord*[96]>("Toy2::Levels::g_recordData")[61];
            if (!rope || rope->type != 61 || rope->count < 2) throw std::runtime_error("Missing Neighborhood rope");
            // The level extends the climbable pole and positions both model links during the drop.
            rope->mode = 2;
            drop_speed = 2;
        }
    } else if (file == 8) {
        auto& fallen = game.at<int>("Toy2::AlsSpaceLand::g_unk52FB8C");
        observed = fallen ? 128 : 0;
        if ((saved & 128) && !fallen) {
            // The level's own writes when Buzz stands on the arcade cabinet. The cup then slides off and falls to the floor.
            game.at<MoveableObject[3]>("Toy2::MoveableObject::g_moveableObjects")[2].push_state = -1;
            fallen = 1;
        }
    } else if (file == 11) {
        // A fuse per cannon: 0 intact, 60 down to 1 after a stomp on its button, -1 blown up by the level when it runs out.
        auto& fuses = game.at<int[6]>("Toy2::AlsPenthouse::g_unk52FD58");
        observed = 0;
        for (int i = 0; i < 6; ++i) {
            if (fuses[i]) observed |= 256 << i;
            else if (saved & (256 << i)) {
                fuses[i] = 1;
                hide_arrow(game, cannon_arrows[i]);
            }
        }
    } else {
        const bool yard = file == 4;
        const int shift = yard ? 1 : 4;
        auto& flags = yard ? game.at<int>("Toy2::ConstructionYard::g_unk52F784") : game.at<int>("Toy2::ElevatorHop::g_unk52FC14");
        observed = (flags & 7) << shift;
        const int missing = ((saved >> shift) & 7) & ~flags;
        for (int i = 0; i < (yard ? 3 : 2); ++i) {
            if (missing & (1 << i)) restore_switch(game, yard ? yard_switches[i] : hop_switches[i]);
        }
        if (!yard && (missing & 4)) {
            game.at<int>("Toy2::ElevatorHop::g_unk52FC50") = 1;
            game.at<int>("Toy2::ElevatorHop::g_unk52FC30") = 1;
            game.at<int>("Toy2::ElevatorHop::g_unk52FCD8") = 1;
            auto open_door = reinterpret_cast<void (*)(int)>(game.address("Toy2::Platform::DisableCollision"));
            open_door(19);
            for (int marker : {1, 2, 3}) hide_arrow(game, marker);
        }
        flags |= missing;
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
bool pending_feed_tap = false;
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
    if (file == 16) {
        playlist[19] = choose_song(state, 19);
    } else {
        int stage = pc->at<std::int16_t>("Toy2::g_levelIndex");
        if (stage >= 0 && stage < 15) playlist[stage] = choose_song(state, stage);
        playlist[15] = choose_song(state, 15);
        playlist[16] = choose_song(state, 16);
    }
}

int play_track(int cue, int loop) {
    int song = cue;
    if (cue >= 0 && cue < track_count && music_file > 0 && music_file == pc->file() && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        if (world.ready) song = playlist[cue];
    }
    const int result = native_track(song, loop);
    // Pause resumes by the natural track index. PlayLevelMusic also compares the original looping cue.
    if (result && song != cue) pc->at<int>("AudioManager::g_curTrackIndex") = cue;
    return result;
}

void map_song(std::int16_t cue) {
    music_file = -1;
    if (pc->file() == 16 && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        if (world.ready) prepare_music(world, 16);
    }
    native_loop(cue);
    music_file = -1;
}

int level_intro(int file, int demo) {
    music_file = -1;
    reset_extra_buttons();
    if (!demo && file >= 1 && file <= 15 && file == pc->file() && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        if (world.ready) {
            publish_tracker_tab(world, file); // The entry prompt comes before the first gameplay frame.
            prepare_music(world, file);
            // The intro's noninteractive branch performs its normal backdrop and tint cleanup without a confirm.
            if (quick_loads_enabled(world) && (file == 15 || !movie_trap_pending(world))) demo = 1;
        }
    }
    return native_intro(file, demo);
}

// Quick Loads skips the regular-level recap (screen 4).
int recap_screen(int screen) {
    if (screen == 4 && pc->file() == 0 && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        const int stage = pc->at<std::int16_t>("Toy2::g_levelIndex");
        if (world.ready && stage >= 0 && stage < 15 && quick_loads_enabled(world)) {
            const int file = pc->at<int[16]>("Toy2::g_levelFileConversion")[stage];
            if (file > 0 && file <= 15 && file % 3 && !movie_trap_pending(world)) return 1;
        }
    }
    const int result = native_dispatch(screen);
    pc->at<int>("Toy2::g_savePromptPending") = 0; // The recap requests the save prompt for a new token.
    return result;
}

constexpr int select_button = 1, cancel = 0x1000, fire = 0x8000, left = 0x100, right = 0x200;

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
        if (!(now & (select_button | cancel | fire | left | right))) previous_song_chord = 0;
        return;
    }
    if (!back_released) back_released = game.back_button_is(false);
    if (now & ~before & select_button) {
        // The original X key and joystick button 10 bind both Select and Cancel. A song chord must not cycle the feed.
        pending_feed_tap = now & cancel;
        if (!pending_feed_tap) cycle_item_feed(state);
    }
    if (shoulder && (now & cancel)) pending_feed_tap = false;
    if (!(now & select_button) && pending_feed_tap) {
        pending_feed_tap = false;
        cycle_item_feed(state);
    }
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
        queue_overlay(state, OverlayCategory::system, std::string("Now Playing: ") + tracks[song]);
    }
}

} // namespace

void reset_extra_buttons() {
    pending_feed_tap = false;
    previous_song_chord = wait_for_poll;
    back_released = false;
}

bool install_extras(const Game& game, std::string& reason) {
    pc = &game;
    const auto loop = game.address("AudioManager::PlayMusicLooping");
    native_intro = reinterpret_cast<decltype(native_intro)>(game.address("Toy2::ShowLevelIntroScreen"));
    native_dispatch = reinterpret_cast<decltype(native_dispatch)>(game.address("Toy2::ScreenDispatcher"));
    native_loop = reinterpret_cast<decltype(native_loop)>(loop);
    native_track = reinterpret_cast<decltype(native_track)>(game.address("AudioManager::PlayTrackByIndex"));
    return register_game_call(game.address("Toy2::EnterLevel") + 0xd8, native_intro, level_intro, reason) &&
           register_game_call(game.address("Toy2::Run") + 0x4a6, native_dispatch, recap_screen, reason) &&
           register_game_call(game.address("Toy2::LevelSelect::Tick") + 0x308, loop, map_song, reason) &&
           register_game_call(loop + 0x3c, native_track, play_track, reason);
}

bool extras_skip_boss_clear(const Game& game) {
    const int file = game.file();
    if (file <= 0 || file >= 15 || file % 3 || !save_binding_ready()) return false;
    std::lock_guard lock(world_mutex);
    // Run still records the victory and handles the boss movie.
    return world.ready && quick_loads_enabled(world) && !movie_trap_pending(world);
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
