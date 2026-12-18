#include "../src/moves.cpp"

#include <cassert>

namespace ap {
static std::int16_t timers[11];
static int charge, hold, firing, green, discs, hooks, camera, target, toys;
static std::uint16_t input, buttons;
static Buzz actor;
static short transition, fade, cutscene, level_index;
static int save_prompt;
static std::uint8_t save_data[movie_flags + 19];
static unsigned delta = 1;
static int file = 1, token_exit, pole;
static char* unwritable;
static std::vector<std::string> messages;
static std::map<std::string_view, std::uintptr_t> movie_symbols;
static bool bound = true, accessible = true;

std::uintptr_t Game::address(std::string_view name) const {
    if (!movie_symbols.empty()) return movie_symbols.at(name);
    static const std::map<std::string_view, void*> globals = {
        {"Toy2::Buzz::g_unk53C83C", &charge}, {"Toy2::Buzz::g_fireHoldTimer", &hold},
        {"Toy2::Buzz::g_fireChargeTimer", &firing}, {"Toy2::Buzz::g_greenGunCharge", &green},
        {"Toy2::g_discLauncherTimer", &discs}, {"Toy2::g_grappleTimer", &hooks},
        {"Toy2::Camera::g_cameraState", &camera}, {"Toy2::Camera::g_lockOnActorIdx", &target},
        {"InputManager::g_directionInputState", &input}, {"InputManager::g_curButtonsPressed", &buttons}, {"Toy2::g_collectionCount", &toys},
        {"Toy2::g_buzzActor", &actor}, {"Toy2::g_levelTransition", &transition}, {"Toy2::g_levelTransitionTimer", &fade},
        {"Toy2::g_levelIndex", &level_index}, {"SaveManager::g_save0Data", &save_data}, {"Toy2::g_savePromptPending", &save_prompt},
        {"Toy2::Camera::g_inCutscene", &cutscene}, {"Renderer::g_frameDelta", &delta},
        {"Toy2::g_unk830CC4", &token_exit}, {"Toy2::Buzz::g_unk53C668", &pole}, {"Toy2::g_hudWidgetTimers", &timers},
    };
    return reinterpret_cast<std::uintptr_t>(globals.at(name));
}
int Game::file() const { return ap::file; }
bool write_code(std::uintptr_t site, const void* bytes, std::size_t size) {
    if (site == reinterpret_cast<std::uintptr_t>(unwritable)) return false;
    std::memcpy(reinterpret_cast<void*>(site), bytes, size);
    return true;
}
void log(std::string_view message, std::string_view) { messages.emplace_back(message); }
void prepare_coin_hud() {}
void measure_overlay_hud() {}
bool save_binding_ready() { return bound; }
static MoviePlayer checked_player{};
static bool outer_redirected;
constexpr std::uintptr_t transition_entry = 0x1000;
MoviePlayer movie_player_in_transition(std::uintptr_t transition) {
    assert(forced_movie_playing && transition == transition_entry);
    return checked_player;
}
MoviePlayer original_movie_player(std::uintptr_t unlock) {
    assert(forced_movie_playing && unlock == reinterpret_cast<std::uintptr_t>(native_movie));
    return outer_redirected ? MoviePlayer{} : movie_player_in_transition(transition_entry);
}
bool level_accessible(const World&, int) { return accessible; }
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { return true; }
bool quick_loads_enabled(const World&) { return false; }
int jump_scare_mode(const World&) { std::abort(); }

static World ready_world(Json options = Json::object()) {
    World state;
    state.ready = true;
    state.options = std::move(options);
    for (auto name : names) state.local[journal][name] = 0;
    return state;
}

static void test_weapon_permissions(Game& game, World& state) {
    constexpr int free_levels[] = {2, 2, 2, 3, 4, 4}, shuffled_levels[] = {0, 1, 2, 3, 4, 4};
    constexpr int expected_hold[] = {0, 5, 5, 64, 5};
    for (int mode : {0, 1, 2, 3}) {
        state.options["movesanity"] = mode;
        const int* levels = mode == 0 || mode == 3 ? free_levels : shuffled_levels;
        for (int copies = 0; copies <= 5; ++copies) {
            state.inventory["Progressive Laser"] = copies;
            state.inventory["Progressive Spin"] = 5 - copies;
            const int laser = levels[copies], spin = levels[5 - copies];
            input = 0x8000; hold = 5; firing = 12; green = 0;
            permissions(game, state, 1);
            assert(gates[Laser].active == !laser && gates[LaserWindup].active == !laser);
            assert(gates[LaserCharge].active == (laser == 1));
            assert(gates[Spin].active == !spin && gates[SpinCharge].active == (spin == 1));
            assert(hold == expected_hold[laser] && firing == (laser ? 12 : 0));
            assert(green == (laser == 4 ? 1200 : 0));
            assert(visit.hide_laser == (!laser || laser == 4) && visit.hide_spin == !spin);
        }
    }
    state.options["movesanity"] = 2;
    state.inventory["Progressive Laser"] = 0;
    discs = 2;
    permissions(game, state, 1);
    assert(gates[Laser].active && !gates[LaserWindup].active);
    discs = 0; hooks = 3; camera = 4; target = 999;
    permissions(game, state, 1);
    assert(gates[LaserWindup].active);
    target = 1000;
    permissions(game, state, 1);
    assert(gates[Laser].active && !gates[LaserWindup].active);
    hooks = 0;
    for (int tier : {1, 2, 3}) {
        state.inventory["Progressive Laser"] = tier;
        green = 40; hold = 2; firing = 12;
        permissions(game, state, 1);
        assert(green == 40 && hold == 2); // A finite green pickup keeps its own native fire rate.
    }
    input = 0; green = 0; hold = 0;
    permissions(game, state, 1);
    assert(!hold); // Releasing instant charge cannot prime another shot during recovery.
}

static void test_spin_controls(Game& game, World& state) {
    Buzz buzz{};
    buzz.contact = 1;
    for (auto [tier, held_charge] : {std::pair{2, 5}, std::pair{3, 60}, std::pair{4, -302}}) {
        visit = {};
        state.inventory["Progressive Spin"] = tier;
        charge = 5; input = 0x2000;
        for (int i = 0; i < 4; ++i) spin_update(game, state, buzz, 3);
        assert(charge == 5 && !visit.super_spin);
        spin_update(game, state, buzz, 3);
        assert(charge == held_charge);
        assert(visit.super_spin == (tier == 4));
    }
    visit = {};
    state.inventory["Progressive Spin"] = 3;
    input = 0; charge = -300;
    spin_update(game, state, buzz, 1);
    charge = -123;
    permissions(game, state, 4);
    assert(!charge && visit.cooldown == 176 && gates[Spin].active);
    for (int i = 0; i < 44; ++i) permissions(game, state, 4);
    assert(!visit.cooldown && gates[Spin].active);
    permissions(game, state, 1);
    assert(!gates[Spin].active);
}

static void test_weapon_hud(Game& game, World& state) {
    static int shown_charge, shown_green, shown_firing, shown_toys;
    native_hud = [] {
        shown_charge = charge; shown_green = green; shown_firing = firing; shown_toys = toys;
        if (charge) timers[3] = 120;
        if (firing || green || discs || hooks) timers[4] = 60;
    };
    state = ready_world({{"movesanity", 2}});
    moves_map_enter(state, file);
    charge = 7; firing = 12; green = 40; toys = 2;
    timers[3] = 120; timers[4] = 60;
    auto draw_weapons = [&](auto hud, int spin, int gun) {
        const int real_green = green;
        shown_charge = shown_green = shown_firing = -1;
        hud();
        assert(shown_charge == spin && timers[3] == (spin ? 120 : 0));
        assert(shown_green == gun && shown_firing == (gun ? 12 : 0) && timers[4] == (gun ? 60 : 0));
        assert(charge == 7 && firing == 12 && green == real_green);
    };
    state.inventory["Progressive Spin"] = 0;
    state.inventory["Progressive Laser"] = 2;
    moves_frame(game, state, false);
    draw_weapons(draw_hud, 0, 40);
    moves_frame(game, state, true);
    // Items received during Pause take effect on the next move frame.
    state.inventory["Progressive Spin"] = 2;
    state.inventory["Progressive Laser"] = 4;
    draw_weapons(draw_paused_hud, 0, 40);
    for (auto [disc, grapple] : {std::pair{0, 0}, {2, 0}, {0, 3}, {0, 0}}) {
        discs = disc; hooks = grapple;
        const int gun = disc || grapple ? 1200 : 0;
        moves_frame(game, state, false);
        assert(green == 1200);
        draw_weapons(draw_hud, 7, gun);
        moves_frame(game, state, true);
        for (int i = 0; i < 3; ++i) draw_weapons(draw_paused_hud, 7, gun);
        assert(discs == disc && hooks == grapple);
    }
    transition = 5; // No move gate owns the transition frame.
    moves_frame(game, state, false);
    draw_weapons(draw_hud, 7, 1200);
    moves_frame(game, state, true);
    draw_weapons(draw_paused_hud, 7, 1200);
    transition = 0;

    auto draw = [&](auto hud, int meter, int count) {
        const int real_charge = charge, real_toys = toys, remaining = visit.cooldown;
        shown_charge = shown_toys = -999;
        hud();
        assert(shown_charge == meter && shown_toys == count);
        assert(charge == real_charge && toys == real_toys && visit.cooldown == remaining);
        assert(input == 8 && buttons == 8);
    };
    state.inventory["Progressive Spin"] = 3;
    input = buttons = 8;
    delta = 4;
    for (int stage : {1, 6}) {
        file = stage;
        const int count = file % 3 ? 0 : -1;
        moves_map_enter(state, file);
        charge = -300;
        moves_frame(game, state, false);
        moves_frame(game, state, true);
        charge = -123;
        toys = -1;
        moves_frame(game, state, false);
        assert(!charge && visit.cooldown == 176);
        charge = 7;
        draw(draw_hud, 59, count);
        moves_frame(game, state, true);
        for (int i = 0; i < 3; ++i) draw(draw_paused_hud, 59, count);

        draw(draw_hud, charge, toys); // No active move frame.
        for (bool* enabled : {&bound, &accessible, &state.ready}) {
            *enabled = false;
            draw(draw_paused_hud, charge, toys);
            *enabled = true;
        }
        ++file;
        draw(draw_paused_hud, charge, toys);
        --file;

        toys = 2;
        moves_frame(game, state, false);
        assert(visit.cooldown == 172);
        draw(draw_hud, 58, toys);
        moves_frame(game, state, true);
        draw(draw_paused_hud, 58, toys);

        visit.cooldown = 1;
        moves_frame(game, state, false);
        assert(!visit.cooldown && gates[Spin].active);
        draw(draw_hud, 1, toys);
        moves_frame(game, state, true);
        draw(draw_paused_hud, 1, toys);
        moves_frame(game, state, false);
        draw(draw_hud, charge, toys);
        moves_frame(game, state, true);
    }
    delta = 1;
    file = 1;
}

static void test_freeze(Game& game) {
    World state = ready_world({{"movesanity", 3}});
    moves_map_enter(state, file);
    actor.flags = 4; // A script owns the native movement lock.
    auto frame = [&](bool frozen) {
        input = buttons = 0x4008; // Jump and Pause.
        moves_frame(game, state, false);
        assert(input == (frozen ? 0x0008 : 0x4008) && buttons == input);
        assert(gates[FreezeJump].active == frozen && gates[DoubleJump].active && actor.flags == 4);
        moves_frame(game, state, true);
        assert(!gates[FreezeJump].active && !gates[DoubleJump].active && actor.flags == 4);
    };
    frame(false);
    state.inventory[names[Freeze]] = 1;
    frame(false);
    moves_committed(state);
    frame(true);
    native_hud = [] {};
    draw_paused_hud();
    assert(visit.freeze == 599 && !gates[FreezeJump].active);
    fade = 90;
    frame(false);
    fade = 0;
    cutscene = 1;
    frame(false);
    assert(visit.freeze == 599);
    cutscene = 0;
    delta = 4;
    for (int i = 0; i < 150; ++i) frame(true);
    assert(!visit.freeze);
    frame(false);
    delta = 1;
    actor.flags = 0;
}

static void test_penthouse_race(Game& game) {
    World state = ready_world({{"npc_shuffle", 1}, {"npc_spots", {{"Al's Penthouse", {{"race", "rex"}}}}}});
    auto frame = [&](int level, bool moved) {
        file = level;
        moves_frame(game, state, false);
        assert(gates[PenthouseRace].active == moved);
        moves_frame(game, state, true);
        assert(!gates[PenthouseRace].active);
    };
    frame(11, true);
    frame(13, false);
    transition = 2; // A race survives a death.
    frame(11, true);
    transition = 0;
    state.options["npc_spots"]["Al's Penthouse"]["race"] = "race";
    frame(11, false);
    state.options = {{"npc_shuffle", 0}, {"npc_spots", Json::object()}};
    frame(11, false);
    file = 1;
}

static void test_gate_cleanup(Game& game) {
    World inactive;
    for (bool teardown : {false, true}) for (Gate conflict : {DoubleJump, FreezeJump}) {
        gate(DoubleJump, true);
        gate(FreezeJump, true);
        auto& foreign = gates[conflict];
        const auto& owned = gates[conflict == DoubleJump ? FreezeJump : DoubleJump];
        std::string live(foreign.original);
        if (conflict == FreezeJump) live[3] = '\x10'; // Neither the native nor AP button mask.
        std::memcpy(foreign.site, live.data(), live.size());
        messages.clear();
        if (teardown) stop_moves();
        else {
            try { moves_frame(game, inactive, true); assert(false); }
            catch (const std::runtime_error&) {}
        }
        assert(!foreign.active && !owned.active && !std::memcmp(owned.site, owned.original.data(), owned.original.size()));
        stop_moves();
        if (live != foreign.original) {
            try { gate(conflict, true); assert(false); }
            catch (const std::runtime_error&) {}
            assert(!foreign.active);
        }
        assert(messages.size() == (teardown ? 1u : 0u) && !std::memcmp(foreign.site, live.data(), live.size()));
        std::memcpy(foreign.site, foreign.original.data(), live.size());
    }

    gate(DoubleJump, true);
    gate(FreezeJump, true);
    auto& pending = gates[DoubleJump];
    unwritable = pending.site;
    try { stop_moves(); assert(false); }
    catch (const std::runtime_error&) {}
    assert(pending.active && !std::memcmp(pending.site, pending.changed.data(), pending.changed.size()));
    assert(!gates[FreezeJump].active);
    unwritable = nullptr;
    stop_moves();
    assert(!pending.active && !std::memcmp(pending.site, pending.original.data(), pending.original.size()));
}

static void test_falls(Game& game) {
    World state = ready_world({{"death_link", 1}, {"progressive_battery_capacity", 1}});
    state.online = true;
    struct Case { int file, spares, credit, enabled; };
    constexpr Case cases[] = {{12, 0, 0, 1}, {12, 1, 0, 1}, {1, 0, 1, 1}, {12, 0, 0, 0}};
    for (Case c : cases) {
        file = c.file;
        moves_map_enter(state, file);
        transition = fade = 0;
        state.options["never_game_over"] = c.enabled;
        state.local[saved_health] = 2;
        state.local[saved_lives] = c.spares;
        state.outgoing.clear();
        moves_frame(game, state, false);
        actor.lives += c.credit; // Only the below-level bounds check grants a spare before the instant kill.
        transition = 2; fade = 45;
        moves_frame(game, state, true);
        if (c.enabled && !c.spares && !c.credit) {
            assert(transition == 5 && fade == 46 && actor.lives == 5 && actor.health == 3);
            fade = 1;
            moves_frame(game, state, false);
            fade = 0;
            moves_frame(game, state, true);
            assert(!fade && transition == 5 && state.local.at(saved_lives) == 5 && state.local.at(saved_health) == 3);
        } else {
            assert(transition == 2 && fade == 45 && actor.health == 2 && actor.lives == c.spares + c.credit);
            if (actor.lives) {
                --actor.lives; actor.health = 14; transition = 0; fade = 90; // Native Respawn.
                moves_frame(game, state, false);
                moves_frame(game, state, true);
                assert(!transition && !actor.lives && actor.health == 3 && state.local.at(saved_lives) == 0);
            }
        }
        assert(state.outgoing == std::vector<Json>({{{"cmd", "DeathLink"}}}));
    }
}

static void test_map_receipts(Game& game) {
    World state = ready_world();
    auto& spent = state.local.at(journal);
    const auto sounds = {NoTime, Whoa, Voices, Quip};
    for (auto effect : {NoTime, Whoa, Voices, Quip, Eject, Scare, Movie, Life}) state.inventory[names[effect]] = 1;
    file = 12;
    moves_map_enter(state, file);
    for (auto effect : {NoTime, Whoa, Voices, Quip, Eject, Scare}) assert(spent.at(names[effect]) == 1);
    assert(spent.at(names[Life]) == 0 && spent.at(names[Movie]) == 0 && next_trap_movie == 16);

    for (auto effect : sounds) ++state.inventory[names[effect]];
    actor.health = 14;
    actor.lives = 3;
    actor.contact = 1;
    transition = 0;
    fade = 90;
    auto frame = [&] { moves_frame(game, state, false); moves_frame(game, state, true); };
    frame();
    for (auto effect : sounds) assert(spent.at(names[effect]) == 1);
    fade = 0;
    frame();
    for (auto effect : sounds) assert(spent.at(names[effect]) == 2 && !waiting[effect]);
    assert(actor.lives == 3 && waiting[Life] == 1);
    moves_committed(state);
    frame();
    assert(actor.lives == 4 && !waiting[Life]);

    ++state.inventory[names[Eject]];
    for (int i = 0; i < 6; ++i) frame();
    assert(visit.grounded == 6 && !waiting[Eject] && !transition);
    moves_map_enter(state, 15);
    assert(spent.at(names[Eject]) == 2 && spent.at(names[Movie]) == 0 && !next_trap_movie);
}

static void test_redirected_movie_hooks(Game& game) {
    std::uint8_t run[0x700]{};
    const auto base = reinterpret_cast<std::uintptr_t>(run);
    constexpr unsigned unlock = 0x670;
    movie_symbols = {{"Toy2::Run", base}, {"Toy2::UnlockAndPlayMovie", base + unlock},
                     {"Toy2::g_levelIndex", 0x1000}, {"SaveManager::g_save0Data", 0x2000},
                     {"Nu3D::FMV::PlayMovie", base}, {"InputManager::FindKeyReleased", base},
                     {"InputManager::GetCurButtonsPressed", base}};
    const std::uint8_t boss[] = {0xe8, 0, 0, 0, 0, 0x0f, 0xbf, 0x05, 0, 0x10, 0, 0,
                                 0x33, 0xd2, 0x8a, 0x90, 0x58, 0x21, 0, 0};
    std::memcpy(run + 0x533, boss, sizeof(boss));
    for (unsigned offset : {0x576, 0x617}) {
        run[offset] = 0xe8;
        const std::int32_t distance = unlock - offset - 5;
        std::memcpy(run + offset + 1, &distance, 4);
    }
    const std::uint8_t redirect[] = {0xe8, 0xff, 0xff, 0xff, 0x7f};
    std::memcpy(run + unlock + 0x26, redirect, sizeof(redirect));
    std::string reason;
    assert(movie_calls(game, reason) && reason.empty());
    assert(!std::memcmp(run + unlock + 0x26, redirect, sizeof(redirect)));
    ++run[0x617 + 1]; // The outer map call is required.
    assert(!movie_calls(game, reason) && reason == "Unrecognized native level movie calls");
    movie_symbols.clear();
}

static void test_movie_playback() {
    static std::vector<int> films, backgrounds;
    static bool fix_skip, change_branch, redirect_during_card, replace_player, expect_trap;
    static int mpeg, preference, custom_calls;
    native_movie_key = [] { return 1; };
    native_movie_buttons = []() -> int { return buttons; };
    static auto by_id = [](int film) {
        assert(!mpeg && bool(movie_key()) != expect_trap);
        for (int pressed : {0x0008, 0x1000, 0x2000, 0x4000, 0x8000}) {
            buttons = pressed;
            const int result = movie_buttons();
            assert(result == (expect_trap ? 0 : pressed));
        }
        films.push_back(film);
        return 0; // The game also returns zero for a film that played to completion.
    };
    native_movie = [](int id, int background, int force) {
        if (watched_movies()[id] && !force) return;
        watched_movies()[id] = 1;
        backgrounds.push_back(background);
        if (outer_redirected) {
            ++custom_calls;
            assert(mpeg == preference);
        }
        if (change_branch) fix_skip = true; // Fix finishes installing during the card.
        if (redirect_during_card) outer_redirected = true; // This call already entered the native transition.
        if (replace_player) {
            checked_player = {};
            if (!preference) films.push_back(id + 10); // The replacement takes over the upcoming by-ID call.
        } else if (!fix_skip && !mpeg) by_id(id + 10);
    };
    native_clear_screen = [] {};
    for (bool fix : {false, true}) for (int disabled : {0, 1, 7}) {
        world = ready_world();
        std::fill(std::begin(save_data), std::end(save_data), 0);
        mpeg = preference = disabled;
        checked_player = {transition_entry, &mpeg, by_id};
        fix_skip = fix;
        auto& spent = world.local.at(journal).at(names[Movie]);
        auto enter = [&](int card, int stage, bool trap) {
            expect_trap = trap;
            if (trap) ++world.inventory[names[Movie]];
            level_index = static_cast<short>(card - 1);
            file = stage;
            moves_map_enter(world, stage);
            if (trap) {
                // Acknowledgement from the writer before the safe native call.
                assert(!take(world, Movie));
                moves_committed(world);
            }
        };
        auto movie = [&](int id, int background, bool card, bool film) {
            backgrounds.clear(); films.clear();
            play_movie(id, background, background ? 1 : 0);
            assert(backgrounds == (card ? std::vector<int>{background} : std::vector<int>{}));
            assert(films == (film ? std::vector<int>{id + 10} : std::vector<int>{}));
            assert(watched_movies()[id] && mpeg == disabled && !forced_movie_playing);
        };
        enter(1, 1, false);
        assert(watched_movies()[14] && watched_movies()[16] && !watched_movies()[15]); // The map marks every film but the final sequence.
        movie(1, 0, false, false);
        enter(1, 1, true); // Watched regular intro.
        movie(1, 0, true, !disabled);
        assert(spent == 1 && !movie_trap_pending(world));
        enter(1, 1, false);
        movie(1, 0, false, false);

        enter(3, 6, false); // Native force on an ordinary victory does not make it a trap.
        movie(3, 30, false, false);
        enter(3, 6, true); // Bombs Away uses story ID 3, not its level file number.
        watched_movies()[3] = 1;
        boss_clear_screen();
        assert(!watched_movies()[3]);
        change_branch = true;
        movie(3, 30, true, !disabled);
        change_branch = false;
        assert(spent == 2 && !movie_trap_pending(world));

        enter(12, 12, true);
        movie(16, 0, true, !disabled);
        assert(spent == 3 && next_trap_movie == 12);
        watched_movies()[12] = 1;
        boss_clear_screen();
        assert(!watched_movies()[12]);
        movie(12, 30, true, !disabled);
        assert(spent == 3 && !movie_trap_pending(world));

        outer_redirected = true;
        for (bool suppress : {false, true}) {
            fix_skip = suppress;
            enter(1, 1, true);
            movie(1, 0, true, !suppress && !disabled);
        }
        outer_redirected = false;
        custom_calls = 0;
        redirect_during_card = true;
        enter(3, 6, true);
        movie(3, 30, true, !disabled);
        assert(!custom_calls && spent == 6);
        redirect_during_card = false;
        fix_skip = false;
        enter(3, 6, true);
        movie(3, 30, true, !disabled);
        assert(custom_calls == 1 && spent == 7);

        outer_redirected = false;
        replace_player = true;
        enter(3, 6, true);
        movie(3, 30, true, !disabled);
        replace_player = false;
        assert(spent == 8 && !movie_trap_pending(world));
    }
}
}

int main() {
    using namespace ap;
    Game game;
    std::array<std::string, GateCount> code;
    for (int i = 0; i < GateCount; ++i) {
        code[i] = gates[i].original;
        gates[i].site = code[i].data();
    }
    native_game = &game;
    test_weapon_permissions(game, world);
    test_spin_controls(game, world);
    test_weapon_hud(game, world);
    test_freeze(game);
    test_penthouse_race(game);
    test_gate_cleanup(game);
    test_falls(game);
    test_map_receipts(game);
    test_redirected_movie_hooks(game);
    test_movie_playback();
    for (int i = 0; i < GateCount; ++i) {
        gate(static_cast<Gate>(i), false);
        assert(code[i] == gates[i].original);
    }

    // A one-shot item reaches Buzz only after the journal that claims it has been saved.
    Buzz buzz{};
    buzz.lives = 3;
    World state = ready_world();
    state.inventory["1 Life"] = 1;
    const World older = state;
    items(game, state, buzz, 14);
    assert(buzz.lives == 3 && state.local.at(move_effects::journal).at("1 Life") == 1);
    moves_committed(older);
    items(game, state, buzz, 14);
    assert(buzz.lives == 3);
    moves_committed(state);
    items(game, state, buzz, 14);
    items(game, state, buzz, 14);
    assert(buzz.lives == 4);
}
