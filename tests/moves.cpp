#include "../src/hooks.hpp"
#define register_game_call(...) true // The unit registers 32-bit addresses, which a 64-bit host cannot compile.
#include "../src/moves.cpp"

#include <cassert>

namespace ap {
static std::int16_t timers[11];
static int charge, hold, firing, green, discs, hooks, camera, target, toys;
static std::uint16_t input;
static Buzz actor;
static short transition, fade, cutscene;
static unsigned delta = 1;
static int file = 1, token_exit, pole;

std::uintptr_t Game::address(std::string_view name) const {
    static const std::map<std::string_view, void*> globals = {
        {"Toy2::Buzz::g_unk53C83C", &charge}, {"Toy2::Buzz::g_fireHoldTimer", &hold},
        {"Toy2::Buzz::g_fireChargeTimer", &firing}, {"Toy2::Buzz::g_greenGunCharge", &green},
        {"Toy2::g_discLauncherTimer", &discs}, {"Toy2::g_grappleTimer", &hooks},
        {"Toy2::Camera::g_cameraState", &camera}, {"Toy2::Camera::g_lockOnActorIdx", &target},
        {"InputManager::g_directionInputState", &input}, {"Toy2::g_collectionCount", &toys},
        {"Toy2::g_buzzActor", &actor}, {"Toy2::g_levelTransition", &transition}, {"Toy2::g_levelTransitionTimer", &fade},
        {"Toy2::Camera::g_inCutscene", &cutscene}, {"Renderer::g_frameDelta", &delta},
        {"Toy2::g_unk830CC4", &token_exit}, {"Toy2::Buzz::g_unk53C668", &pole},
    };
    if (auto it = globals.find(name); it != globals.end()) return reinterpret_cast<std::uintptr_t>(it->second);
    assert(name == "Toy2::g_hudWidgetTimers");
    return reinterpret_cast<std::uintptr_t>(&timers);
}
int Game::file() const { return ap::file; }
bool write_code(std::uintptr_t site, const void* bytes, std::size_t size) {
    std::memcpy(reinterpret_cast<void*>(site), bytes, size);
    return true;
}
void prepare_coin_hud() {}
bool save_binding_ready() { std::abort(); }
bool level_accessible(const World&, int) { std::abort(); }
bool extras_skip_boss_clear(const Game&) { std::abort(); }
int jump_scare_mode(const World&) { std::abort(); }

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
            assert(hide_laser == (!laser || laser == 4) && hide_spin == !spin);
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
    static int shown;
    native_hud = [] { shown = green; };
    native_game = &game;
    state.inventory["Progressive Laser"] = 4;
    for (auto ammo : {std::pair{0, 0}, std::pair{1, 0}, std::pair{0, 1}}) {
        discs = ammo.first; hooks = ammo.second;
        permissions(game, state, 1);
        draw_hud();
        assert(shown == (discs || hooks ? 1200 : 0) && green == 1200);
    }
}

static void test_falls(Game& game) {
    World state;
    state.ready = state.online = true;
    state.options = {{"death_link", 1}, {"progressive_battery_capacity", 1}};
    for (auto name : names) state.local[journal][name] = 0;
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
    World state;
    state.ready = true;
    for (auto name : names) state.local[journal][name] = 0;
    auto& spent = state.local.at(journal);
    const auto sounds = {NoTime, Whoa, Voices, Quip};
    for (auto effect : {NoTime, Whoa, Voices, Quip, Eject, Scare, Movie, Life}) state.inventory[names[effect]] = 1;
    moves_committed(state);
    file = 12;
    moves_map_enter(state, file);
    for (auto effect : {NoTime, Whoa, Voices, Quip, Eject, Scare}) assert(spent.at(names[effect]) == 1);
    assert(spent.at(names[Life]) == 0 && spent.at(names[Movie]) == 0 && next_trap_movie == 16);

    for (auto effect : sounds) ++state.inventory[names[effect]];
    actor.health = 14;
    actor.lives = 3;
    actor.jump = 0;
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

static void test_game(Game& game) {
    std::array<std::string, GateCount> code;
    for (int i = 0; i < GateCount; ++i) {
        code[i] = gates[i].original;
        gates[i].site = code[i].data();
    }
    test_weapon_permissions(game, world);
    test_spin_controls(game, world);
    test_weapon_hud(game, world);
    test_falls(game);
    test_map_receipts(game);
    for (int i = 0; i < GateCount; ++i) {
        gate(static_cast<Gate>(i), false);
        assert(code[i] == gates[i].original);
        gates[i].site = nullptr;
    }
    world = {}; visit = {};
    native_game = nullptr; native_hud = nullptr;
}
}

// A one-shot item reaches Buzz only after the journal that claims it has been saved.
int main() {
    using namespace ap;
    Game game;
    test_game(game);
    Buzz buzz{};
    buzz.lives = 3;
    World state;
    for (auto name : move_effects::names) state.local[move_effects::journal][name] = 0;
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
