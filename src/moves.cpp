#include "moves.hpp"
#include "coins.hpp"
#include "commands.hpp"
#include "extras.hpp"
#include "hooks.hpp"
#include "overlay.hpp"
#include "progress.hpp"
#include "save_binding.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <optional>
#include <random>
#include <stdexcept>
#include <utility>

namespace ap {
namespace {
using namespace std::string_view_literals;

// Offsets in the PC Buzz actor. Health and lives are signed words, including during death.
struct Buzz {
    char position_and_model[0x40];
    std::uint16_t flags;
    char movement[0x4a];
    std::int16_t jump, contact, animation, previous_animation, invulnerability, health, shield, lives;
};
static_assert(offsetof(Buzz, jump) == 0x8c && offsetof(Buzz, lives) == 0x9a);

struct Edit {
    const char* function;
    unsigned offset;
    std::string_view original, changed;
    char* site = nullptr;
    bool active = false;
};

// The battery capacity as the imm16 that the two battery gates patch in; 14 is the native value.
char pickup_cap[2] = {14, 0};
// Movesanity gates move starts. Ordinary jumps and moving on or releasing a pole use separate paths.
enum Gate { Laser, LaserWindup, Spin, Stomp, Visor, DoubleJump, Pole, Vault, Rope, Ledge, Push, EnemyDamage,
            BatteryCompare, BatteryLimit, TokenExit, LaserCharge, SpinCharge, FreezeJump, GateCount };
Edit gates[] = {
    {"Toy2::Buzz::TickGunFire", 0x2e1, "\x74\x11"sv, "\x74\x09"sv}, // Laser: no ammo: return; disc and grapple still fire
    {"Toy2::Buzz::TickGunFire", 0x57, "\x74\x30"sv, "\xeb\x30"sv}, // LaserWindup
    {"Toy2::Buzz::TickSpinHover", 0x84, "\x74\x79"sv, "\xeb\x79"sv}, // Spin
    {"Toy2::Buzz::TickGroundSlam", 0x13, "\x74\x62"sv, "\xeb\x62"sv}, // Stomp
    {"Toy2::Buzz::HandleGameplay", 0x63e, "\x74\x4f"sv, "\xeb\x4f"sv}, // Visor
    {"Toy2::Buzz::UpdateJumpAndGravity", 0x8f, "\x75\x27"sv, "\xeb\x27"sv}, // DoubleJump
    {"Toy2::Buzz::HandlePoleClimb", 0x54, "\x7e\x57"sv, "\xeb\x57"sv}, // Pole
    {"Toy2::Buzz::HandleSwing", 0x64, "\x0f\x86\x65\x03\x00\x00"sv, "\x90\xe9\x65\x03\x00\x00"sv}, // Vault
    {"Toy2::Buzz::HandleZipline", 0x61, "\x0f\x85\xa8\x02\x00\x00"sv, "\x90\xe9\xa8\x02\x00\x00"sv}, // Rope
    {"Toy2::Camera::HandleLedgeClimb", 0x10, "\x0f\x8e\x28\x02\x00\x00"sv, "\x90\xe9\x28\x02\x00\x00"sv}, // Ledge
    {"Toy2::MoveableObject::Update", 0x2e, "\xa8\xf0"sv, "\xa8\x00"sv}, // Push: keep moving platforms updating
    {"Toy2::Actor::HandleDamage", 0x128, "\x7d\x16"sv, "\xeb\x16"sv}, // EnemyDamage
    {"Toy2::Collectables::Interactions", 0x32c, "\x0e\x00"sv, {pickup_cap, 2}}, // BatteryCompare
    {"Toy2::Collectables::Interactions", 0x341, "\x0e\x00"sv, {pickup_cap, 2}}, // BatteryLimit
    {"Toy2::Collectables::Interactions", 0x8fd, "\x74\x2a"sv, "\x90\x90"sv}, // TokenExit
    {"Toy2::Buzz::TickGunFire", 0x123, "\x83\xfa\x40\x7c\x0b"sv, "\x33\xd2\x90\xeb\x05"sv}, // LaserCharge: store zero hold; discs and green fire bypass this block.
    {"Toy2::Buzz::TickSpinHover", 0x12c, "\x83\xf8\x3c"sv, "\x33\xc0\x90"sv}, // SpinCharge: store zero charge; the quick spin has its own timer.
    {"Toy2::Buzz::UpdateJumpAndGravity", 0x60, "\x81\xe1\x00\x40\x00\x00"sv, "\x81\xe1\x00\x00\x00\x00"sv}, // FreezeJump: read even a buffered Jump as released.
};
static_assert(std::size(gates) == GateCount);

void gate(Gate index, bool active) {
    auto& edit = gates[index];
    if (edit.active == active) return;
    auto old = active ? edit.original : edit.changed;
    auto next = active ? edit.changed : edit.original;
    if (std::memcmp(edit.site, old.data(), old.size()) ||
        !write_code(reinterpret_cast<std::uintptr_t>(edit.site), next.data(), next.size()))
        throw std::runtime_error(std::string("Game code changed at ") + edit.function);
    edit.active = active;
}

enum Effect { Freeze, Damage, Movie, Enemies, Narrow, Dizzy, Eject, NoTime, Whoa, Voices, Scare,
              Life, Heal, Invincible, Quip, EffectCount };
using move_effects::names;
using move_effects::journal;
static_assert(std::size(names) == EffectCount);

using move_effects::saved_lives;
using move_effects::saved_health;
std::array<int, EffectCount> waiting{};
std::array<std::atomic<int>, EffectCount> committed{};
std::mutex commit_mutex;
std::condition_variable commit_changed;

void expire_effects(World& state, std::initializer_list<Effect> effects) {
    auto& counts = state.local.at(journal);
    for (auto effect : effects) {
        counts.at(names[effect]) = state.count(names[effect]);
        waiting[effect] = 0;
    }
}

// An effect takes two calls: the first records the claim in the journal and returns false; a later one returns true
// once the worker has saved it (moves_committed). A claim saved before a crash stays spent, whether or not it ran.
bool take(World& state, Effect effect, bool all = false) {
    int& pending = waiting[effect];
    if (pending) {
        if (committed[effect].load() < pending) return false;
        pending = 0;
        return true;
    }
    auto& counter = state.local.at(journal).at(names[effect]);
    int delivered = counter.get<int>();
    int received = state.count(names[effect]);
    if (received > delivered) {
        pending = all ? received : delivered + 1;
        counter = pending;
    }
    return false;
}

void (__cdecl* native_movie)(int, int, int) = nullptr;
int (__cdecl* native_movie_by_id)(int) = nullptr;
int* mpeg_disabled = nullptr;
void (__cdecl* native_clear_screen)() = nullptr;
Game* native_game = nullptr;
constexpr unsigned movie_flags = 0x157; // Save0Data::moviesUnlocked
int next_trap_movie = 0;
bool forced_movie_playing = false;
bool entering_from_map = false;
int (__cdecl* native_movie_key)() = nullptr;
int (__cdecl* native_movie_buttons)() = nullptr;

int __cdecl movie_key() {
    int key = native_movie_key();
    return forced_movie_playing ? 0 : key;
}

int __cdecl movie_buttons() {
    return forced_movie_playing ? 0 : native_movie_buttons();
}

std::uint8_t* watched_movies() {
    return reinterpret_cast<std::uint8_t*>(native_game->address("SaveManager::g_save0Data")) + movie_flags;
}

template<class T> struct ScopedValue {
    T& setting;
    T original;
    ScopedValue(T& setting, T value) : setting(setting), original(std::exchange(setting, value)) {}
    ~ScopedValue() { setting = original; }
};

void __cdecl play_movie(int id, int background, int force) {
    // The game calls here only for a level's introduction or a boss win. The movie player
    // releases DirectSound buffers, so calling it within a gameplay frame is unsafe.
    bool trap = false;
    if (id >= 1 && id <= 16 && id != 15 && save_binding_ready()) {
        std::unique_lock lock(world_mutex);
        if (world.ready && id == next_trap_movie) {
            // Zurg's victory continues the claim made at its introduction.
            trap = id == 12 || take(world, Movie);
            if (!trap && waiting[Movie]) {
                int claim = waiting[Movie];
                lock.unlock();
                std::unique_lock ack(commit_mutex);
                commit_changed.wait_for(ack, std::chrono::seconds(2), [claim] { return committed[Movie].load() >= claim; });
                ack.unlock();
                lock.lock();
                trap = world.ready && take(world, Movie);
            }
        }
        if (trap) {
            next_trap_movie = id == 16 ? 12 : 0;
            force = 1;
        } else if (world.ready && world.option("skip_cutscenes")) {
            watched_movies()[id] = 1;
            return;
        }
    }
    ScopedValue playing(forced_movie_playing, trap);
    if (!trap || *mpeg_disabled) {
        native_movie(id, background, force);
        return;
    }
    {
        // Let the native transition show its card without playing the film, with either Fix branch.
        ScopedValue disable(*mpeg_disabled, 1);
        native_movie(id, background, force);
    }
    native_movie_by_id(id + 10);
}

void __cdecl boss_clear_screen() {
    if (!extras_skip_boss_clear(*native_game)) native_clear_screen();
    native_game->at<int>("Toy2::g_savePromptPending") = 0; // The results screen requests the save prompt.
    // Run samples this watched byte when the results screen returns.
    // An armed trap must reach the native movie call even on a repeat boss victory.
    if (!save_binding_ready()) return;
    std::lock_guard lock(world_mutex);
    int file = native_game->file();
    if (!world.ready || file <= 0 || file >= 15 || file % 3 != 0) return;
    int id = native_game->at<short>("Toy2::g_levelIndex") + 1;
    if (id < 3 || id > 12 || id % 3 != 0) return;
    if (id == next_trap_movie) watched_movies()[id] = 0;
}

bool resolve_movie_player(std::uintptr_t unlock, std::string& reason) {
    std::uint8_t args[0x26]; // Watched/force check through the pushes of background and id + 10.
    const auto transition = original_game_callee(unlock + 0x26, args, sizeof(args));
    constexpr unsigned transition_size = 0xa1;
    const auto* original = original_game_code(transition, transition_size);
    const auto* live = reinterpret_cast<const std::uint8_t*>(transition);
    for (unsigned i = 0; i < transition_size; ++i) {
        if (live[i] == original[i]) continue;
        if (i == 0x10 && live[i] == 0x72) continue; // ReduceLoads: skip the wait for a zero background.
        if (i == 0x8a && live[i] == 0xeb) continue; // SkipCutscenes: jump past the by-ID player.
        return refuse(reason, "Unrecognized native movie transition");
    }
    std::uint32_t flag;
    std::memcpy(&flag, original + 0x84, sizeof(flag)); // mov eax,[MPEG disabled]
    mpeg_disabled = reinterpret_cast<int*>(static_cast<std::uintptr_t>(flag));
    native_movie_by_id = reinterpret_cast<decltype(native_movie_by_id)>(original_game_callee(transition + 0x91));
    return true;
}

bool movie_calls(const Game& game, std::string& reason) {
    auto run = game.address("Toy2::Run");
    auto target = game.address("Toy2::UnlockAndPlayMovie");
    native_movie = reinterpret_cast<decltype(native_movie)>(target);
    if (!resolve_movie_player(target, reason)) return false;
    std::vector<unsigned> offsets;
    // The US-family builds have two map calls; the other builds join those branches at one call.
    for (unsigned off : {0x576, 0x60c, 0x62b, 0x617}) {
        const auto site = run + off;
        std::int32_t distance;
        std::memcpy(&distance, reinterpret_cast<const void*>(site + 1), sizeof(distance));
        if (*reinterpret_cast<const unsigned char*>(site) == 0xe8 && site + 5 + distance == target) offsets.push_back(off);
    }
    if (offsets != std::vector<unsigned>{0x576, 0x60c, 0x62b} && offsets != std::vector<unsigned>{0x576, 0x617}) return refuse(reason, "Unrecognized native level movie calls");
    for (auto off : offsets) {
        if (!register_game_call(run + off, target, &play_movie, reason)) return false;
    }
    // The localized results routine is unnamed in several symbol tables. Resolve it from Run's
    // call immediately before its checked story-index and watched-byte loads.
    auto clear = reinterpret_cast<const std::uint8_t*>(run + 0x533);
    std::uint32_t delta, index, flags;
    std::memcpy(&delta, clear + 1, 4);
    std::memcpy(&index, clear + 8, 4);
    std::memcpy(&flags, clear + 16, 4);
    if (clear[0] != 0xe8 || std::memcmp(clear + 5, "\x0f\xbf\x05", 3) || std::memcmp(clear + 12, "\x33\xd2\x8a\x90", 4) ||
        index != game.address("Toy2::g_levelIndex") || flags != game.address("SaveManager::g_save0Data") + movie_flags + 1)
        return refuse(reason, "Unrecognized boss movie decision");
    auto clear_target = static_cast<std::uint32_t>(run + 0x538 + delta);
    native_clear_screen = reinterpret_cast<decltype(native_clear_screen)>(static_cast<std::uintptr_t>(clear_target));
    auto fmv = game.address("Nu3D::FMV::PlayMovie");
    native_movie_key = reinterpret_cast<decltype(native_movie_key)>(game.address("InputManager::FindKeyReleased"));
    native_movie_buttons = reinterpret_cast<decltype(native_movie_buttons)>(game.address("InputManager::GetCurButtonsPressed"));
    return register_game_call(run + 0x533, clear_target, &boss_clear_screen, reason) &&
           register_game_call(fmv + 0x84, native_movie_key, &movie_key, reason) &&
           register_game_call(fmv + 0x8d, native_movie_buttons, &movie_buttons, reason);
}

// Timers count 60 Hz ticks.
struct Visit {
    int file = 0, transition = 0, capacity_items = -1, grounded = 0;
    bool linked = false, super_spin = false, spin_used = false, charged_spin = false, ejecting = false;
    int spin_hold = 0, cooldown = 0, boot_delay = 0;
    bool hide_laser = false, hide_spin = false;
    bool cooldown_meter = false; // The last gated frame projects charge 1 at zero remaining ticks.
    int freeze = 0, enemies = 0, narrow = 0, invincible = 0, scare = 0;
    int voice_time = 0, voice_delay = 0;
    Effect voice = Whoa;
} visit;

void (__cdecl* native_hud)() = nullptr;
bool move_frame_active = false;

void draw_visit_hud() {
    std::optional<ScopedValue<int>> count, spin, firing, green;
    int& toys = native_game->at<int>("Toy2::g_collectionCount");
    // The owner uses -1 for accepted toys; the HUD adds the count to its zero digit.
    if (visit.file % 3 && toys == -1) count.emplace(toys, 0);
    auto& timers = native_game->at<std::int16_t[11]>("Toy2::g_hudWidgetTimers");
    if (visit.hide_spin || visit.cooldown_meter) {
        spin.emplace(native_game->at<int>("Toy2::Buzz::g_unk53C83C"), visit.hide_spin ? 0 : std::clamp((visit.cooldown + 2) / 3, 1, 59));
        if (visit.hide_spin) timers[3] = 0;
    }
    // Discs and grapple hooks share the laser widget.
    if (visit.hide_laser && !native_game->at<int>("Toy2::g_discLauncherTimer") && !native_game->at<int>("Toy2::g_grappleTimer")) {
        firing.emplace(native_game->at<int>("Toy2::Buzz::g_fireChargeTimer"), 0);
        green.emplace(native_game->at<int>("Toy2::Buzz::g_greenGunCharge"), 0);
        timers[4] = 0;
    }
    native_hud();
}

void draw_native_hud(bool active) {
    if (active && save_binding_ready() && visit.file == native_game->file()) draw_visit_hud();
    else native_hud();
    measure_overlay_hud();
}

void __cdecl draw_paused_hud() {
    poll_commands();
    // PauseLoop renders the last move frame for the current visit.
    bool active;
    {
        std::lock_guard lock(world_mutex);
        active = world.ready && level_accessible(world, visit.file);
    }
    draw_native_hud(active);
}

void __cdecl draw_hud() {
    prepare_coin_hud();
    draw_native_hud(move_frame_active);
}

int ticks(const Game& game) { return static_cast<int>(std::clamp(game.at<unsigned>("Renderer::g_frameDelta"), 1u, 4u)); }

int capacity(const World& state) {
    if (!state.option("progressive_battery_capacity")) return 14;
    constexpr int caps[] = {3, 6, 9, 12, 14, 17, 20};
    return caps[std::clamp(state.count("Progressive Battery Capacity"), 0, state.option("extra_battery_capacity") ? 6 : 4)];
}

bool rechargeable(const World& state) {
    // The item after the last capacity step.
    return state.option("progressive_battery_capacity") && state.option("rechargeable_battery_capacity") &&
           state.count("Progressive Battery Capacity") >= (state.option("extra_battery_capacity") ? 7 : 5);
}

int hurt_health(int hp) { return hp > 1 ? std::max(1, hp - 3) : hp; }

int heal_health(int hp, int cap) { return hp > 0 && hp < cap ? std::min(cap, hp + 4) : hp; }

// The profile becomes authoritative for a stat when an AP item first changes it. Store the
// absolute result with its receipt, including a pending change that has not reached Buzz yet.
void record_vitals(const Game& game, World& state) {
    const bool lives = waiting[Life] || state.local.contains(saved_lives);
    const bool health = waiting[Damage] || waiting[Heal] || state.local.contains(saved_health);
    if (!lives && !health) return;
    const auto& buzz = game.at<Buzz>("Toy2::g_buzzActor");
    const int transition = game.at<short>("Toy2::g_levelTransition");
    // Exit Level during a death keeps the negative health, and Run still takes the life.
    bool dying = transition == 2 || (transition == 5 && buzz.health < 0);
    if (lives) {
        int n = buzz.lives;
        if (dying) n = n > 0 ? n - 1 : 5;
        state.local[saved_lives] = std::clamp(n + int(waiting[Life] != 0), 0, 9);
    }
    if (health) {
        int cap = capacity(state);
        int hp = dying ? cap : std::clamp<int>(buzz.health, 0, cap);
        if (waiting[Damage]) hp = hurt_health(hp);
        if (waiting[Heal]) hp = heal_health(hp, cap);
        state.local[saved_health] = rechargeable(state) ? cap : hp;
    }
}

using PlaySample = int (__cdecl*)(int, int, int, int);
std::minstd_rand sound_rng;

// The PC sound bank exposes six voices per sample. Only play characters loaded for this level.
bool has_sample(const Game& game, int sample) {
    return sample >= 1 && sample < 128 && game.at<std::uintptr_t[768]>("AudioManager::g_soundBufferStates")[6 * sample] != 0;
}

void sample(const Game& game, int id, int volume = 100) {
    if (has_sample(game, id))
        reinterpret_cast<PlaySample>(game.address("AudioManager::PlayOneShotSoundGlobal"))(id - 1, 5376, volume, volume);
}

int voice_sample(const Game& game, int first, int last) {
    int present = 0, choice = 0;
    for (int id = first; id <= last; ++id) {
        if (has_sample(game, id) && std::uniform_int_distribution<int>(1, ++present)(sound_rng) == 1) choice = id;
    }
    return choice;
}

int no_time_sample(int file) {
    // Voice 81 is the short "No time to lose!" line, in the first or second Buzz bank slot.
    constexpr int per_file[] = {0, 67, 68, 0, 67, 68, 0, 67, 67, 67, 68, 68, 67, 67, 68, 0};
    return per_file[file];
}

struct UV { float u, v; };
using Sprite = void (__cdecl*)(float, float, float, float, const UV*, const UV*, int, std::uint32_t, int);

void narrow_vision(const Game& game) {
    auto draw = reinterpret_cast<Sprite>(game.address("Renderer::Sprite::Queue2DSprite"));
    const UV top{0, 0}, bottom{1, 1};
    for (float y : {0.f, 0.54f}) draw(0, y, 1, 0.46f, &top, &bottom, 0, 0xff000000u, 0xc40);
}

void scare_picture(const Game& game) {
    using Texture = int (__cdecl*)(int);
    int texture = reinterpret_cast<Texture>(game.address("NGNLoader::GetTextureDataIndex"))(16);
    if (!texture) return;
    // The visor reflection is a 64-pixel tile in Buzz's 256-pixel PC texture atlas.
    const UV top{64.5f / 256, 72.5f / 256}, bottom{127.5f / 256, 119.5f / 256};
    std::uniform_int_distribution<int> shake(-8, 8);
    auto draw = reinterpret_cast<Sprite>(game.address("Renderer::Sprite::Queue2DSprite"));
    draw(-0.04f + shake(sound_rng) / 512.f, -0.04f + shake(sound_rng) / 240.f, 1.08f, 1.08f,
         &top, &bottom, texture, 0xffffffffu, 0xc40);
}

void sound_effects(Game& game, World& state, int dt) {
    if (take(state, Quip)) sample(game, voice_sample(game, 67, 69));
    for (auto effect : {NoTime, Whoa, Voices}) {
        if (take(state, effect)) {
            visit.voice = effect;
            visit.voice_time = 600;
            visit.voice_delay = 0;
        }
    }
    if (visit.voice_time > 0) {
        if (visit.voice_delay <= 0) {
            int id = 7, gap = 60; // BUZFALL1, played once per second rather than looped.
            if (visit.voice == NoTime) { id = no_time_sample(visit.file); gap = 36; }
            if (visit.voice == Voices) { id = voice_sample(game, 70, 83); gap = 48; }
            sample(game, id);
            visit.voice_delay += gap;
        }
        visit.voice_delay -= dt;
        visit.voice_time -= dt;
    }
    if (visit.scare <= 0 && take(state, Scare)) {
        int mode = jump_scare_mode(state);
        if (mode != 2) {
            visit.scare = 45;
            for (int i = 0; i < (mode == 1 ? 1 : 3); ++i)
                sample(game, no_time_sample(visit.file), mode == 1 ? 80 : 128);
        }
    }
    if (visit.scare > 0) {
        if (jump_scare_mode(state) == 2) { visit.scare = 0; return; }
        scare_picture(game);
        visit.scare -= dt;
    }
}

void exit_to_map(Game& game) {
    game.at<std::int16_t>("Toy2::g_levelTransition") = 5;
    game.at<std::int16_t>("Toy2::g_levelTransitionTimer") = 46;
}

// Never Game Over: a death on the last life restores five lives and returns Buzz to the map.
bool rescue_last_life(Game& game, const World& state, Buzz& buzz, int cap) {
    if (buzz.lives != 0 || !state.option("never_game_over")) return false;
    buzz.lives = 5;
    buzz.health = static_cast<short>(cap);
    exit_to_map(game);
    return true;
}

void start_exit(Game& game) {
    if (!(visit.file % 3)) { exit_to_map(game); return; }
    // Use the token's own fly-out sequence; no pickup slot or save byte is touched.
    game.at<int>("Toy2::g_unk830CC4") = 1;
    visit.ejecting = true;
    gate(TokenExit, true);
}

void death_transition(World& state, Buzz& buzz, int transition, int cap) {
    if (visit.transition != 2 && transition == 2) {
        visit.invincible = 0;
        visit.super_spin = false;
        if (state.online && state.option("death_link") && !visit.linked) state.outgoing.push_back({{"cmd", "DeathLink"}});
    } else if (visit.transition == 2 && !transition) {
        if (state.option("progressive_battery_capacity")) buzz.health = static_cast<short>(cap);
        if (state.option("lives_carry_more_weight") && !(visit.linked && state.option("lives_carry_more_weight_spares_death_links")))
            visit.boot_delay = 30;
        visit.linked = false;
    }
    visit.transition = transition;
}

int weapon_level(const World& state, std::string_view item) {
    int mode = state.option("movesanity");
    return std::clamp(state.count(item), mode == 0 || mode == 3 ? 2 : 0, 4);
}

// Buzz::g_unk53C83C is the native spin counter: 1-60 while charging; a full charge starts the spin at -300, which
// counts up, spinning until -120 and dizzy from there to 0. -302 holds a super spin; -120 starts the dizzy phase.
void permissions(Game& game, World& state, int dt) {
    int mode = state.option("movesanity");
    bool weapons = mode == 1 || mode == 2, traversal = mode == 1 || mode == 3;
    int laser = weapon_level(state, "Progressive Laser");
    int spin = weapon_level(state, "Progressive Spin");
    int& charge = game.at<int>("Toy2::Buzz::g_unk53C83C");
    if (spin != 3) { visit.charged_spin = false; visit.cooldown = 0; }
    if (visit.charged_spin && (charge >= 0 || charge + dt > -120)) {
        if (charge < 0) charge = 0;
        visit.charged_spin = false;
        visit.cooldown = 180;
    }
    gate(Laser, !laser);
    gate(LaserCharge, laser == 1);
    gate(Spin, !spin || visit.cooldown > 0 || visit.super_spin);
    gate(SpinCharge, spin == 1);
    gate(Stomp, weapons && !state.count("Stomp"));
    gate(Visor, weapons && !state.count("Visor"));
    gate(DoubleJump, traversal && !state.count("Double Jump"));
    gate(Pole, traversal && !state.count("Pole Climb"));
    gate(Vault, traversal && !state.count("Pole Vault"));
    gate(Rope, traversal && !state.count("Rope Sliding"));
    gate(Ledge, traversal && !state.count("Ledge Grab"));
    gate(Push, traversal && !state.count("Push"));
    int& green = game.at<int>("Toy2::Buzz::g_greenGunCharge");
    int& firing = game.at<int>("Toy2::Buzz::g_fireChargeTimer");
    int& hold = game.at<int>("Toy2::Buzz::g_fireHoldTimer");
    const int discs = game.at<int>("Toy2::g_discLauncherTimer");
    if (laser == 4) green = 1200;
    if (laser == 3 && (game.at<std::uint16_t>("InputManager::g_directionInputState") & 0x8000) && firing > 0 && !green && !discs)
        hold = 64;
    bool gadget = discs || (game.at<int>("Toy2::g_grappleTimer") &&
        game.at<int>("Toy2::Camera::g_cameraState") >= 3 && game.at<int>("Toy2::Camera::g_lockOnActorIdx") >= 1000);
    gate(LaserWindup, !laser && !gadget);
    if (!laser && !gadget) firing = hold = 0;
    if (visit.super_spin) charge = -302;
    visit.cooldown_meter = visit.cooldown > 0;
    visit.hide_spin = !spin;
    visit.hide_laser = !laser || laser == 4;
    visit.cooldown = std::max(0, visit.cooldown - dt);
}

void spin_update(Game& game, const World& state, const Buzz& buzz, int dt) {
    auto input = game.at<std::uint16_t>("InputManager::g_directionInputState");
    int& charge = game.at<int>("Toy2::Buzz::g_unk53C83C");
    int tier = weapon_level(state, "Progressive Spin");
    if (tier == 3 && charge < -200) visit.charged_spin = true;
    if (!(input & 0x2000)) {
        visit.spin_hold = 0;
        visit.spin_used = false;
        return;
    }
    visit.spin_hold = std::min(15, visit.spin_hold + dt);
    if (visit.spin_hold < 15 || visit.spin_used) return;
    visit.spin_used = true;
    if (tier == 3 && charge > 0 && visit.cooldown == 0) charge = 60;
    if (tier == 4 && (visit.super_spin || (!buzz.jump && buzz.contact && charge >= 0 && !(buzz.flags & 4)))) {
        visit.super_spin = !visit.super_spin;
        charge = visit.super_spin ? -302 : 0;
    }
}

void timed_effects(Game& game, World& state, Buzz& buzz, int dt) {
    if (visit.freeze <= 0 && take(state, Freeze)) visit.freeze = 600;
    if (visit.enemies <= 0 && take(state, Enemies)) visit.enemies = 1800;
    if (visit.narrow <= 0 && take(state, Narrow)) visit.narrow = 1800;
    if (visit.invincible <= 0 && take(state, Invincible)) visit.invincible = 900;
    gate(EnemyDamage, visit.enemies > 0);
    if (visit.freeze > 0) {
        gate(FreezeJump, true);
        // MainLoop reads the physical action word and then applies the player's control scheme.
        game.at<std::uint16_t>("InputManager::g_curButtonsPressed") &= 0x0008;
        game.at<std::uint16_t>("InputManager::g_directionInputState") &= 0x0008;
    }
    if (visit.narrow > 0) narrow_vision(game);
    if (visit.invincible > 0) buzz.invulnerability = std::max<std::int16_t>(buzz.invulnerability, 10);
    visit.freeze = std::max(0, visit.freeze - dt);
    visit.narrow = std::max(0, visit.narrow - dt);
    visit.enemies = std::max(0, visit.enemies - dt);
    visit.invincible = std::max(0, visit.invincible - dt);
    sound_effects(game, state, dt);
}

void items(Game& game, World& state, Buzz& buzz, int cap) {
    auto& hud = game.at<std::int16_t[11]>("Toy2::g_hudWidgetTimers");
    if (take(state, Damage) && buzz.health > 1) {
        buzz.health = static_cast<short>(hurt_health(buzz.health));
        buzz.invulnerability = 0;
        hud[1] = 88;
        sample(game, 10);
    }
    if (take(state, Life)) {
        buzz.lives = static_cast<short>(std::min(9, buzz.lives + 1));
        hud[0] = 88;
    }
    if (take(state, Heal) && buzz.health > 0 && buzz.health < cap) {
        buzz.health = static_cast<short>(heal_health(buzz.health, cap));
        buzz.invulnerability = 30;
        hud[1] = 88;
    }
    if (take(state, Dizzy)) {
        visit.super_spin = false;
        visit.charged_spin = false;
        visit.spin_used = true;
        game.at<int>("Toy2::Buzz::g_unk53C83C") = -120;
    }
}

} // namespace

void moves_committed(const World& saved) {
    const auto& counts = saved.local.at(journal);
    std::lock_guard lock(commit_mutex);
    for (int i = 0; i < EffectCount; ++i) committed[i].store(counts.at(names[i]).get<int>());
    commit_changed.notify_all();
}

void moves_map_enter(World& state, int file) {
    if (state.option("skip_cutscenes")) {
        std::fill_n(watched_movies() + 1, 14, std::uint8_t{1});
        watched_movies()[16] = 1; // Zurg's introduction; the final sequence is separate.
    }
    // The map has no actor or sound bank. These effects expire; movies and health items wait.
    expire_effects(state, {Eject, NoTime, Whoa, Voices, Quip, Scare});
    entering_from_map = true;
    visit = {};
    // A new visit ends any Zurg continuation. The native film, not the card, claims the receipt.
    next_trap_movie = 0;
    if (file != 15 && movie_trap_pending(state))
        next_trap_movie = file == 12 ? 16 : native_game->at<short>("Toy2::g_levelIndex") + 1;
}

bool movie_trap_pending(World& state) {
    return next_trap_movie || waiting[Movie] ||
           state.count(names[Movie]) > state.local.at(journal).at(names[Movie]).get<int>();
}

bool install_move_hooks(Game& game, std::string& reason) {
    for (auto& edit : gates) {
        edit.site = reinterpret_cast<char*>(game.address(edit.function) + edit.offset);
        if (std::memcmp(edit.site, edit.original.data(), edit.original.size())) return refuse(reason, std::string("Unrecognized game code at ") + edit.function + "+" + std::to_string(edit.offset));
    }
    native_game = &game;
    native_hud = reinterpret_cast<decltype(native_hud)>(game.address("Toy2::RenderHUD"));
    return movie_calls(game, reason) &&
           register_game_call(game.address("Toy2::Game::MainLoop") + 0x32c, native_hud, &draw_hud, reason) &&
           register_game_call(game.address("Toy2::Game::PauseLoop") + 0x2bb, native_hud, &draw_paused_hud, reason);
}

static void update_moves(Game& game, World& state, int file, bool after) {
    auto& buzz = game.at<Buzz>("Toy2::g_buzzActor");
    int transition = game.at<std::int16_t>("Toy2::g_levelTransition");
    int timer = game.at<std::int16_t>("Toy2::g_levelTransitionTimer");
    int count = state.count("Progressive Battery Capacity"), cap = capacity(state), dt = ticks(game);
    if (visit.file != file) { // moves_map_enter clears the visit, also before a return to the same level.
        visit = {};
        visit.file = file;
        visit.capacity_items = count;
        if (!transition) {
            if (!waiting[Life] && state.local.contains(saved_lives)) buzz.lives = state.local.at(saved_lives).get<short>();
            if (!waiting[Heal] && !waiting[Damage] && state.local.contains(saved_health))
                buzz.health = static_cast<short>(std::min(cap, state.local.at(saved_health).get<int>()));
            // An exit during a death skips the respawn, and the game keeps negative health across levels.
            if (buzz.health < 0 || state.option("start_every_level_with_full_health")) buzz.health = static_cast<short>(cap);
        }
    }
    death_transition(state, buzz, transition, cap);
    if (transition) {
        if (transition == 2 && rescue_last_life(game, state, buzz, cap)) visit.transition = 5;
        return;
    }
    bool controlled = timer <= 60 && !(game.at<short>("Toy2::Camera::g_inCutscene") & 1) && !game.at<int>("Toy2::g_unk830CC4");
    if (after) {
        if (buzz.health >= 0 && (buzz.health > cap || (rechargeable(state) && !state.incoming_death))) buzz.health = static_cast<short>(cap);
        if (controlled && buzz.health >= 0) spin_update(game, state, buzz, dt);
        return;
    }
    if (buzz.health > cap) buzz.health = static_cast<short>(cap);
    permissions(game, state, dt);
    pickup_cap[0] = static_cast<char>(cap);
    gate(BatteryCompare, cap != 14);
    gate(BatteryLimit, cap != 14);
    gate(TokenExit, visit.ejecting);
    if (visit.capacity_items < count && state.option("progressive_battery_capacity") && !state.incoming_death && buzz.health > 0) {
        buzz.health = static_cast<short>(cap);
        game.at<std::int16_t[11]>("Toy2::g_hudWidgetTimers")[1] = 88;
    }
    visit.capacity_items = count;
    if (!controlled || buzz.health < 0) return;
    if (entering_from_map) {
        // Sounds received during the movie, loading screen or entry fade expire before Buzz can act.
        expire_effects(state, {NoTime, Whoa, Voices, Quip});
        entering_from_map = false;
    }
    if (state.option("death_link") && state.incoming_death) {
        state.incoming_death = false;
        visit.invincible = 0;
        if (!rescue_last_life(game, state, buzz, cap)) {
            using Kill = void (__cdecl*)(int, int);
            reinterpret_cast<Kill>(game.address("Toy2::Buzz::HandleDamage"))(0, 4);
            visit.linked = game.at<short>("Toy2::g_levelTransition") == 2;
        }
        return;
    }
    if (buzz.health == 0 && rescue_last_life(game, state, buzz, cap)) return;
    if (!buzz.jump && buzz.contact && game.at<int>("Toy2::Buzz::g_unk53C668") <= 0)
        visit.grounded = std::min(6, visit.grounded + dt);
    else visit.grounded = 0;
    if (visit.boot_delay > 0) {
        visit.boot_delay = std::max(0, visit.boot_delay - dt);
        if (!visit.boot_delay) {
            if (file % 3 == 0 || visit.grounded == 6) {
                start_exit(game);
                return;
            }
            visit.boot_delay = 1;
        }
    }
    // Eject waits for a grounded Buzz in a regular level. One received in a boss stage expires at the next map entry.
    if (file % 3 && visit.grounded == 6 && take(state, Eject, true)) {
        start_exit(game);
        return;
    }
    items(game, state, buzz, cap);
    timed_effects(game, state, buzz, dt);
}

void moves_frame(Game& game, World& state, bool after) {
    if (after) {
        // Gates live for one native update, including the actor and pickup interactions after Buzz moves.
        move_frame_active = false;
        // A conflict at one gate must not leave the other owned edits installed.
        std::exception_ptr conflict;
        for (int i = 0; i < GateCount; ++i) {
            try { gate(static_cast<Gate>(i), false); }
            catch (...) { if (!conflict) conflict = std::current_exception(); }
        }
        if (conflict) std::rethrow_exception(conflict);
    }
    if (!state.ready) {
        visit = {};
        return;
    }
    const int file = game.file();
    if (!after) {
        move_frame_active = true;
        visit.hide_spin = visit.hide_laser = visit.cooldown_meter = false;
    }
    update_moves(game, state, file, after);
    record_vitals(game, state);
}

} // namespace ap
