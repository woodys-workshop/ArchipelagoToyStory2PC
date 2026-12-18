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
static std::map<std::string, std::vector<char>> memory; // The levels' data by symbol, zeroed.
static std::vector<std::string> calls;
static RopeRecord rope;
static Path paths[4];

template<class... Numbers> static void call(const char* name, Numbers... numbers) { calls.push_back(name + (... + (" " + std::to_string(numbers)))); }
static void marker(int index, int stomp) { call(stomp ? "hide" : "icon", index); }
static void solid_platform(int platform) { call("solid", platform); }
static void open_platform(int platform) { call("pass", platform); }
static void turn_platform(int platform, std::int16_t pitch, std::int16_t yaw, std::int16_t roll) { call("platform", platform, pitch, yaw, roll); }
static void turn_link(int link, int pitch, int yaw, int roll) { call("link", link, pitch, yaw, roll); }
static void scale_link(int link, int x, int y, int z) { call("scale", link, x, y, z); }
static void get_origin(int, int* origin) { origin[0] = origin[1] = origin[2] = 7; }
static void set_origin(int platform, int x, int y, int z) { call("origin", platform, x, y, z); }

template<class Function> static std::uintptr_t code(Function* function) { return reinterpret_cast<std::uintptr_t>(function); }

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
    const std::pair<std::string_view, std::uintptr_t> functions[] = {
        {"Toy2::Levels::Method3", code(marker)}, {"Toy2::Collision::MarkPlatformAsMoving", code(solid_platform)},
        {"Toy2::Platform::DisableCollision", code(open_platform)}, {"Toy2::Platform::SetRotationAngles", code(turn_platform)},
        {"Nu3D::Link::SetRotationRelative8bit", code(turn_link)}, {"Nu3D::Link::SetScaleFromFixedOffsets", code(scale_link)},
        {"Toy2::Platform::GetOrigin", code(get_origin)}, {"Toy2::Platform::SetOrigin", code(set_origin)}};
    for (const auto& [symbol, function] : functions) if (name == symbol) return function;
    return reinterpret_cast<std::uintptr_t>(memory.try_emplace(std::string(name), 4096).first->second.data());
}
int Game::file() const { return current_file; }
bool Game::focused() const { return ap::focused; }
bool Game::back_button_is(bool down) const { return pad && acquired && back == down; }
int World::option(std::string_view name) const { return options.value(std::string(name), 0); }
bool save_binding_ready() { return true; }
bool quick_loads_enabled(const World&) { return false; }
bool movie_trap_pending(World&) { return false; }
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { return false; }
void record_scene(World&, int) {}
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

static int& word(const char* name, int index = 0) { return (&game.at<int>(name))[index]; }
static auto& box(int index) { return game.at<MoveableObject[10]>("Toy2::MoveableObject::g_moveableObjects")[index]; }
static int called(const char* line) { return std::count(calls.begin(), calls.end(), line); }

// A game with the room's record and mask whose words are at their start values, and the entry of a level.
static void enter(Json record, int mask = 0) {
    static Path flat = {2, 0, {{0, 0, 0}, {100, 0, 0}}};
    memory.clear();
    calls.clear();
    world = {};
    world.ready = world.online = true;
    world.boxes = std::move(record);
    world.local = {{"shortcuts", mask}};
    for (auto& path : game.at<Path*[96]>("Toy2::Levels::g_recordData")) path = &flat;
    rope = {2, 61, {}, 0, 0};
    game.at<RopeRecord*[96]>("Toy2::Levels::g_recordData")[61] = &rope;
    word("Toy2::AndysNeighborhood::g_unk52F5F0") = 750;
    level_intro(1, 0);
}

static void frames(int file, int count = 1) { while (count--) shortcuts(game, world, file); }

// Every later level once: its entry, what the player opens there, and three frames.
static void visit_levels(void (*open)() = nullptr) {
    for (int file = 2; file <= 15; ++file) {
        level_intro(file, 0);
        if (open) open();
        frames(file, 3);
    }
}

// The entries queued for the room since the last call. A packet that is not one stays whole and equals no expected entry.
static Json sent() {
    Json entries = Json::array();
    for (const auto& packet : world.outgoing) entries.push_back(packet.at("cmd") == "Remember" ? packet.at("value") : packet);
    world.outgoing.clear();
    return entries;
}

static void reopened() {
    enter({{"s0", 1}, {"s1", 1}, {"s2", 1}, {"s3", 1}, {"s4", 1}}, 16383);
    world.online = false; // The copy of the last connection is enough.
    frames(1, 3);
    assert(word("Toy2::AndysHouse::g_link21Scale") == 4095 && called("solid 8") && calls.size() == 1);
    visit_levels();
    // The car's flag is the level's to set. Until then the client presses its buttons in every frame.
    assert(calls.size() == 41 + 2 * 6 && world.local.at("shortcuts") == 16383);
    assert(rope.mode == 2 && word("Toy2::AndysNeighborhood::g_unk52F6A8") == 2 && word("Toy2::AlsSpaceLand::g_unk52FB8C") == 1 && box(2).push_state == -1);
    assert(word("Toy2::ConstructionYard::g_unk52F784") == 7 && word("Toy2::ElevatorHop::g_unk52FC14") == 7 && called("platform 5 0 0 384") && called("link 16 0 0 384"));
    assert(word("Toy2::ElevatorHop::g_unk52FC50") == 1 && word("Toy2::ElevatorHop::g_unk52FC30") == 1 && word("Toy2::ElevatorHop::g_unk52FCD8") == 1 && called("pass 19"));
    for (int fuse = 0; fuse < 6; ++fuse) assert(word("Toy2::AlsPenthouse::g_unk52FD58", fuse) == 1 && called("hide 9"));
    assert(word("Toy2::AndysNeighborhood::g_unk52F5F0") == 0 && called("pass 2") && called("pass 3") && called("solid 4"));
    assert(word("Toy2::AndysNeighborhood::g_unk52F5EC") == 580 && called("pass 11") && called("solid 12"));
    assert(word("Toy2::AndysNeighborhood::g_unk52F6C8") == 1 && word("Toy2::AndysNeighborhood::g_unk52F6CC") == 1 && called("scale 35 0 0 0"));
    assert(word("Toy2::AlleysAndGullies::g_unk52F938") == 1 && called("origin 4 7 3607 7") && called("scale 17 4096 2400 4096"));
}

// What the player opens in a level, as its words are a moment later.
static void open_all() {
    word("Toy2::AndysNeighborhood::g_unk52F6A8") = 5;
    word("Toy2::ConstructionYard::g_unk52F784") = 4;
    word("Toy2::ElevatorHop::g_unk52FC14") = 5;
    word("Toy2::AlsSpaceLand::g_unk52FB8C") = 1;
    word("Toy2::AlsPenthouse::g_unk52FD58", 5) = -1;
    word("Toy2::AndysHouse::g_link21Scale") = 8;
    word("Toy2::AndysNeighborhood::g_unk52F5F0") = 746;
    word("Toy2::AndysNeighborhood::g_unk52F610") = 1;
    word("Toy2::AlleysAndGullies::g_unk52F938") |= 1;
}

static void recorded() {
    enter(Json::object());
    word("Toy2::AlleysAndGullies::g_unk52F938") = 2; // The direction of the fan's swing. Its button is bit 0.
    visit_levels();
    assert(calls.empty() && sent().empty() && world.local.at("shortcuts") == 0); // Start states.
    world.local["shortcuts_off"] = true; // /shortcuts off
    visit_levels(open_all);
    assert(calls.empty() && sent().empty() && world.local.at("shortcuts") == 0);
    level_intro(1, 0);
    assert(word("Toy2::AndysHouse::g_link21Scale") == 0); // The last visit left 8.
    world.local.erase("shortcuts_off");
    world.online = false;
    visit_levels(open_all);
    assert(calls.empty() && sent().empty() && world.local.at("shortcuts") == (1 | 8 | 16 | 64 | 128 | 8192));
    world.online = true; // The room's entries are sent once it is back.
    visit_levels(open_all);
    assert(sent() == Json::array({{{"s1", 1}}, {{"s3", 1}}, {{"s4", 1}}}) && calls.empty());
    level_intro(1, 0);
    open_all();
    frames(1, 3);
    assert(sent() == Json::array({{{"s0", 1}}}));
    // A partner's entry opens a shortcut that is closed here and leaves a board that leans.
    world.boxes["s2"] = 1;
    frames(2);
    assert(word("Toy2::AndysNeighborhood::g_unk52F5EC") == 580 && word("Toy2::AndysNeighborhood::g_unk52F5F0") == 746 && calls.size() == 2);
}

// The game's landing, and the rule of Alleys and Gullies: box 1 has no progress until box 2 has dropped the board.
static bool board;
static void game_frame() {
    if (!board) {
        board = box(2).progress;
        box(1).progress = 0;
    }
    for (int i = 0; i < 4; ++i) {
        if (!box(i).fall) continue;
        box(i).at.y += 2048;
        if (box(i).at.y < 32 * paths[i].nodes[box(i).node].y) continue;
        box(i).at.y = 32 * paths[i].nodes[box(i).node].y;
        box(i).fall = 0;
        box(i).first_node = box(i).node;
    }
    frames(5);
}

static void enter_alleys(Json record) {
    enter(std::move(record));
    board = false;
    paths[0] = {2, 0, {{-28078, 0, -21000}, {-23125, 0, -21000}}};
    paths[1] = {5, 0, {{8827, -112, 11500}, {11387, -115, 11497}, {11862, -117, 11500}, {11862, 0, 11500}, {11862, 0, 15746}}};
    paths[2] = {2, 0, {{9379, 0, 11500}, {9507, 0, 11500}}};
    paths[3] = {3, 0, {{-2428, -1457, -1312}, {-3022, -1457, -1057}, {-3022, 0, -1057}}};
    for (int i = 0; i < 4; ++i) {
        game.at<Path*[96]>("Toy2::Levels::g_recordData")[i] = &paths[i];
        box(i).path = i;
        box(i).at = {32 * paths[i].nodes[0].x, 32 * paths[i].nodes[0].y, 32 * paths[i].nodes[0].z};
    }
}

static Json row(int index) { return {box(index).node, box(index).progress, box(index).at.x, box(index).at.y, box(index).at.z}; }

static void boxes_put_back() {
    const Json ends = {{"b7", {0, 4953, -740000, 0, -672000}}, {"b8", {3, 4246, 379584, 0, 503872}}, {"b9", {0, 128, 304224, 0, 368000}},
                       {"b10", {2, 0, -96704, 0, -33824}}};
    enter_alleys(ends);
    game_frame();
    assert(box(3).fall == 2 && box(3).at.y == 32 * -1457 && box(1).at.y == 0); // From the top of its drop; box 1 is past the foot of its own.
    for (int n = 0; n < 31; ++n) game_frame();
    for (int i = 0; i < 4; ++i) assert(row(i) == ends.at("b" + std::to_string(7 + i)) && !box(i).fall);
    // Boxes 1 and 3 were put back in the second frame too: the level's rule had taken effect, and box 3 was falling.
    assert(calls.size() == 6 && called("icon 2") == 1 && box(1).first_node == 3 && sent().empty());

    // A push of three frames, then at rest: recorded once, when the room is there.
    for (int n = 0; n < 3; ++n) {
        box(0).progress -= 12;
        box(0).at.x -= 12 * 32;
        game_frame();
    }
    world.online = false;
    game_frame();
    assert(sent().empty());
    world.online = true;
    game_frame();
    game_frame();
    assert(sent() == Json::array({{{"b7", {0, 4917, -741152, 0, -672000}}}}));
    // Not recorded while its row stands still: a box that falls or slides to a drop, and any box with /shortcuts off.
    box(0).progress = 4000;
    box(0).fall = 2;
    frames(5, 3);
    box(0).fall = 0;
    box(0).push_state = -1;
    frames(5, 3);
    box(0).push_state = 0;
    world.local["shortcuts_off"] = true;
    frames(5, 3);
    assert(sent().empty());
    world.local.erase("shortcuts_off");
    frames(5);
    assert(sent() == Json::array({{{"b7", {0, 4000, -741152, 0, -672000}}}}));

    // Without the room. Before its drop the landing's back limit is put right. On the last node of a path the game refuses a push: the limit stays.
    enter_alleys({{"b7", {1, 0, -740000, 0, -672000}}, {"b8", {1, 100, 367584, -3680, 367904}}});
    world.online = false;
    board = true;
    for (int n = 0; n < 4; ++n) game_frame();
    assert(row(0) == world.boxes.at("b7") && box(0).first_node == 1 && row(1) == world.boxes.at("b8") && box(1).first_node == 0);

    // Nothing remembered, records that are not five integers on the path, and the switch off: the level's start.
    for (const Json& record : {Json::object(), Json{{"b7", {2, 0, 0, 0, 0}}, {"b8", {3, -1, 0, 0, 0}}, {"b9", {{"n", 0}, {"p", 1}, {"x", 0}, {"y", 0}, {"z", 0}}}, {"b10", {2, 0, 0, 0}}},
                               Json{{"b7", {0, 40000, 0, 0, 0}}, {"b8", {0, 1, 5000000000, 0, 0}}, {"b9", {0, 1, 0, 0.5, 0}}, {"b10", {0, 1, 0, 0, -5000000000}}}, ends}) {
        enter_alleys(record);
        if (record == ends) world.local["shortcuts_off"] = true;
        for (int n = 0; n < 5; ++n) game_frame();
        for (int i = 0; i < 4; ++i) assert(row(i) == Json({0, 0, 32 * paths[i].nodes[0].x, 32 * paths[i].nodes[0].y, 32 * paths[i].nodes[0].z}));
        assert(calls.empty() && sent().empty());
    }
}
} // namespace ap

int main() {
    using namespace ap;
    native_track = play;
    music_file = 1;
    world.local["shortcuts_off"] = true; // The button and music cases give the game no level data.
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
    reopened();
    recorded();
    boxes_put_back();
}
