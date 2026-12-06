#include "../src/extras.cpp"

#include <cassert>

namespace ap {
World world;
std::mutex world_mutex;
static Game game;
static std::uint16_t buttons, previous;
static int cue, looping_cue;
constexpr int select_button = 1;
static int current_file = 1;
static std::int16_t level_index;
static std::uintptr_t buffer = 1;
static std::vector<int> songs;
static ControlProfile profile;
static bool focused = true, pad = true, back = false, acquired = true;
static std::int16_t pause, transition;

std::uintptr_t Game::address(std::string_view name) const {
    if (name == "InputManager::g_curButtonsPressed") return reinterpret_cast<std::uintptr_t>(&buttons);
    if (name == "InputManager::g_prevButtonsPressed") return reinterpret_cast<std::uintptr_t>(&previous);
    if (name == "SaveManager::g_save99Data") return reinterpret_cast<std::uintptr_t>(&profile);
    if (name == "Toy2::g_isPaused") return reinterpret_cast<std::uintptr_t>(&pause);
    if (name == "Toy2::g_levelTransition") return reinterpret_cast<std::uintptr_t>(&transition);
    if (name == "Toy2::g_levelIndex") return reinterpret_cast<std::uintptr_t>(&level_index);
    if (name == "AudioManager::g_curTrackIndex") return reinterpret_cast<std::uintptr_t>(&cue);
    if (name == "AudioManager::g_curLoopingTrack") return reinterpret_cast<std::uintptr_t>(&looping_cue);
    if (name == "AudioManager::g_musicSoundBuffer") return reinterpret_cast<std::uintptr_t>(&buffer);
    throw std::logic_error(std::string(name));
}
int Game::file() const { return current_file; }
bool Game::focused() const { return ap::focused; }
bool Game::back_button_is(bool down) const { return pad && acquired && back == down; }
int World::option(std::string_view name) const { return options.value(std::string(name), 0); }
bool save_binding_ready() { return true; }
bool quick_loads_enabled(const World&) { return false; }
bool movie_trap_pending(World&) { return false; }
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { return false; }
void publish_tracker_tab(World&, int) {}
bool queue_overlay(const World&, OverlayCategory, const HudLine&) { return true; }
static int play(int song, int loop) {
    assert(loop == 1);
    songs.push_back(song);
    cue = song;
    return 1;
}

static void sample(int mask) {
    previous = buttons;
    buttons = mask;
    extra_buttons(game, world, game.file());
}

static void check_level_music(int file, std::int16_t stage, int natural_cue, int expected_song) {
    current_file = file;
    level_index = stage;
    songs.clear();
    assert(level_intro(file, 0) == 1);
    assert(play_track(natural_cue, 1) == 1);
    looping_cue = natural_cue; // PlayMusicLooping records its request after PlayTrackByIndex returns.
    assert(cue == natural_cue && songs == std::vector<int>{expected_song});
}

static void check_bombs_away_skips(const std::vector<int>& after_next, const std::vector<int>& after_previous) {
    sample(0);
    sample(0);
    sample(select_button | cancel | right);
    assert(songs == after_next && cue == 2 && looping_cue == 2);
    sample(0);
    sample(select_button | cancel | left);
    assert(songs == after_previous && cue == 2 && looping_cue == 2);
    sample(0);
}

static void boss_music() {
    pc = &game;
    native_intro = [](int, int) { return 1; };
    world.ready = true;
    world.options = {{"music_randomizer_mode", 1}, {"skip_song", 1}, {"music_normal_map",
        {4, 18, 12, 2, 14, 6, 1, 13, 0, 19, 11, 7, 9, 3, 5, 8, 15, 17, 10, 16, 20, 21}}};

    // The four nonfinal boss intros request their own stage cue. Bombs Away does not request it again mid-fight.
    check_level_music(6, 2, 2, 12);
    check_bombs_away_skips({12, 13}, {12, 13, 12});
    check_level_music(3, 5, 5, 6);
    check_level_music(9, 8, 8, 0);
    check_level_music(12, 11, 11, 7);
    check_level_music(10, 9, 15, 8); // Spider Gunro in Elevator Hop uses the miniboss cue.

    current_file = 16; // The map loops cue 19 outside any level's playlist.
    songs.clear();
    assert(play_track(19, 1) == 1 && songs == std::vector<int>{16} && cue == 19);
    assert(play_track(18, 1) == 1 && songs.back() == 18);

    world.options["music_randomizer_mode"] = 0;
    check_level_music(6, 2, 2, 2);

    world.options = {{"music_randomizer_mode", 3}, {"oops_all_bangers_song", 18}, {"skip_song", 1}};
    check_level_music(6, 2, 2, 18);
    check_bombs_away_skips({18}, {18});
}

// Press and release a modifier (the Back button when its mask is zero) and a shoulder in every order.
static void chords(int modifier, bool skips) {
    for (int shoulder : {right, left}) {
        for (int first : {1, 2, 3}) {
            for (int remaining : {0, 1, 2}) {
                songs.clear();
                playlist[cue] = 0;
                for (int held : {first, 3, 3, remaining, 0}) {
                    back = !modifier && (held & 1);
                    sample(((held & 1) ? modifier : 0) | ((held & 2) ? shoulder : 0));
                }
                std::vector<int> expected;
                if (skips) expected.push_back(shoulder == right ? 1 : 21);
                assert(songs == expected);
            }
        }
    }
}

static void gestures(bool can_skip) {
    chords(select_button | cancel, can_skip);
    chords(cancel, can_skip);
    chords(select_button, false); // A separate Select key is not a modifier.
}

static void enhanced_pad(bool can_skip) {
    profile.bindings[2] = {0x401, fire};
    profile.bindings[37] = {0x401, cancel}; // The last active entry is included.
    chords(0, can_skip);
    chords(fire | cancel, false);
    back = true;
    songs.clear();
    playlist[cue] = 0;
    for (int mask : {fire | cancel | right, right, right | left, left, right, 0, right, left, 0}) sample(mask);
    assert(songs == (can_skip ? std::vector<int>{1, 2, 1} : std::vector<int>{}));
    songs.clear();
    for (Binding binding : {Binding{0x406, 0x2000}, Binding{0x426, cancel}}) {
        profile.bindings[36] = binding;
        sample(left);
        sample(0);
    }
    profile.bindings[36] = {};
    pad = false;
    sample(right);
    sample(0);
    assert(songs.empty());
    pad = true;
    back = false;
}

static void interrupted_input() {
    world.ready = true;
    for (int reason = 0; reason < 4; ++reason) {
        songs.clear();
        sample(select_button | cancel);
        focused = reason != 0;
        pause = reason == 1;
        transition = reason == 2;
        world.ready = reason != 3;
        extras_frame(game, world, true);
        focused = world.ready = true;
        pause = transition = 0;
        acquired = false;
        sample(0);
        sample(0);
        back = true;
        acquired = true;
        sample(right);
        sample(0);
        sample(left);
        back = false;
        sample(0);
        assert(songs.empty());
    }
    pad = false;
    reset_extra_buttons();
    sample(0);
    sample(0);
    sample(select_button | cancel | right);
    sample(0);
    assert(songs.size() == 1);
}
} // namespace ap

int main() {
    using namespace ap;
    native_track = play;
    music_file = 1;
    sample(0);
    sample(0);
    world.options = {{"skip_song", 1}, {"music_randomizer_mode", 3}};
    gestures(false);
    enhanced_pad(false);
    world.options = {{"skip_song", 0}, {"music_randomizer_mode", 0}};
    gestures(false);
    enhanced_pad(false);
    world.options["skip_song"] = 1;
    gestures(true);
    enhanced_pad(true);
    interrupted_input();
    boss_music();
}
