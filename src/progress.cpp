#include "api.hpp"
#include "commands.hpp"
#include "hooks.hpp"
#include "missions.hpp"
#include "progress.hpp"
#include "save_binding.hpp"
#include "souls.hpp"
#include "version.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace ap {
namespace {

constexpr int story_files[] = {1, 2, 6, 4, 5, 3, 7, 8, 9, 10, 11, 12, 13, 14, 15};
constexpr int stage_count = static_cast<int>(std::size(story_files));
constexpr const char* objectives[] = {
    "Hamm's 50 Coins Token", "Missing Toys Token", "Race Token", "Hidden Token", "Boss Token"
};
constexpr const char* linear_gates[] = {
    "bombs_away_token_gate", "slime_time_token_gate", "toy_barn_encounter_token_gate",
    "evil_emperor_zurg_token_gate", "linear_final_showdown_token_gate"
};

int story_index(int file) {
    return static_cast<int>(std::find(std::begin(story_files), std::end(story_files), file) - std::begin(story_files));
}

struct Gate {
    bool needs_unlock = false;
    int missing_tokens = 0, required_tickets = 0, missing_stars = 0;

    bool open() const { return !needs_unlock && !missing_tokens && !required_tickets && !missing_stars; }
};

Gate level_gate(const World& state, int file) {
    const int story = story_index(file);
    if (story == stage_count) return {true};

    Gate gate;
    int token_goal = 0, ticket_goal = 0;
    if (state.option("game_mode") == 1) {
        const int area = story / 3;
        ticket_goal = area;
        // A donated ticket opens the next area. Only the defeat check waives Bombs Away's token gate.
        if (story % 3 == 2 && (area != 0 || !state.checked("Bombs Away! - Defeat Reward 1")))
            token_goal = state.option(linear_gates[area]);
    } else if (file != 15) {
        const auto name = level_name(file);
        const auto& starts = state.options.at("starting_levels");
        for (const auto& start : starts) {
            if (start.get_ref<const std::string&>() == name) return {};
        }
        return {!state.count(std::string(name) + " Unlock")};
    } else {
        const int goal = goal_conditions[state.option("goal_conditions")]; // validated slot data, 0-6
        if (goal & goal_tokens) token_goal = state.option("final_showdown_token_gate");
        if (goal & goal_bosses) ticket_goal = state.option("defeated_bosses_required");
        gate.needs_unlock = (goal & goal_unlock) && !state.count("Final Showdown Unlock");
    }
    gate.missing_tokens = std::max(0, token_goal - state.count("Pizza Planet Token"));
    if (state.count("Final Showdown Ticket") < ticket_goal) gate.required_tickets = ticket_goal;
    if (file == 15) gate.missing_stars = MissionProgress(state).missing_stars;
    return gate;
}

std::uint8_t& saved(const Game& game, int file) {
    return game.at<std::uint8_t[392]>("SaveManager::g_save0Data")[0x147 + file];
}

std::string location(int file, const char* objective) {
    return std::string(level_name(file)) + " - " + objective;
}

// The save's token bytes only drive what the game shows as collected. They never pay an AP gate.
void restore_map_progress(Game& game, const World& state) {
    for (int file : story_files) {
        if (file % 3 == 0) {
            const bool cleared = file == 15 ? state.finished : state.checked(location(file, "Defeat Reward 1"));
            saved(game, file) = cleared ? 0x80 : 0;
        } else {
            auto& bits = saved(game, file);
            for (int slot = 0; slot < 5; ++slot) {
                const auto name = location(file, objectives[slot]);
                if (!state.active(name)) continue;
                const auto bit = static_cast<std::uint8_t>(1 << slot);
                if (state.checked(name)) bits |= bit;
                else bits &= static_cast<std::uint8_t>(~bit);
            }
        }
    }
}

struct PickupSlot { std::int32_t link, state; std::uint32_t y_address; std::int32_t timer; };
static_assert(sizeof(PickupSlot) == 16);

int collected_slots(const Game& game) {
    const auto& slots = game.at<PickupSlot[5]>("Toy2::Collectables::g_pickupSlots");
    int bits = 0;
    for (int i = 0; i < 5; ++i) {
        if (slots[i].state == 2) bits |= 1 << i;
    }
    return bits;
}

// The PC decompilation names the routines for Bombs Away and Slime Time in reverse.
bool in_victory_sequence(const Game& game, int file) {
    switch (file) {
    case 6:  return game.at<int>("Toy2::SlimeTime::g_slimeManState") >= 3;
    case 3:  return game.at<int>("Toy2::BombsAway::g_bossState") >= 1000;
    case 9:  return game.at<int>("Toy2::BarnEncounter::g_unk52FC04") >= 4;
    case 12: return game.at<int>("Toy2::EvilEmperorZurg::g_unk52FE24") >= 3;
    case 15: return game.at<int>("Toy2::FinalShowdown::g_unk530064") == 5;
    default: return false;
    }
}

struct Update {
    int file = 0, slots = 0;
    bool won = false;
};
Update before;

Game* map_game;
void (*native_end_of_card)();
void (*native_menu_text)(int, const char*, int);
void (*native_title_render)();
const char* native_start_text;
void (*draw_text)(const char*, int, int);
void (*draw_bitmap_text)(const char*, int, int, std::uint8_t, std::uint8_t, std::uint8_t, int);
bool denied_jump;

struct CountLabel {
    const char *one, *many;
    const char* for_count(int count) const { return count == 1 ? one : many; }
};
struct CardLabels {
    const char *locked, *open, *unlock;
    CountLabel tokens, tickets, missions, missing_souls;
    const char *boss_souls, *ready, *tally;
};
constexpr CardLabels english_labels{
    "locked: ", "open: ", "level unlock needed",
    {"%d token needed", "%d tokens needed"}, {"%d/%d ticket", "%d/%d tickets"},
    {"%d mission star missing", "%d mission stars missing"}, {"%d soul missing", "%d souls missing"},
    "fight needs souls", "ready to enter", "%d/4 tickets"
};
// The Noviy Disk selector uses ASCII byte positions for Cyrillic glyphs on its menu texture.
constexpr CardLabels russian_labels{
    "hakqyso. ", "oskqyso. ",               // Закрыто. Открыто.
    "ntgfn kl)w tqocn'",                    // Нужен ключ уровня
    {"ntgfn %d gfson", "ntgno gfsonoc: %d"}, // Нужен %d жетон / Нужно жетонов: %d
    {"bilfs: %d/%d", "bilfsy: %d/%d"},      // Билет / Билеты
    {"ntgna %d hcfhea mirrii",               // Нужна %d звезда миссии
     "orsalorz hcfhe mirrij: %d"},           // Осталось звезд миссий: %d
    {"nf vcasafs %d etxi", "nf vcasafs etx: %d"}, // Не хватает %d души / Не хватает душ: %d
    "el' bo' ntgny etxi", "mogno cojsi", "bilfsy: %d/4" // Для боя нужны души / Можно войти / Билеты: %d/4
};

void display_card(int card, int& native_token_counter) {
    poll_commands();
    std::unique_lock lock(world_mutex);
    if (!world.ready || !save_binding_ready() || map_game->file() != 16 || card < 1 || card > stage_count) return;
    publish_tracker_tab(world, 16);
    const int file = story_files[card - 1];
    native_token_counter = std::clamp(world.count("Pizza Planet Token"), 0, 99);
    const int tickets = std::clamp(world.count("Final Showdown Ticket"), 0, 4);
    const auto gate = level_gate(world, file);
    const bool open = gate.open();
    const int souls = file == 15 ? missing_final_souls(world) : 0;
    const bool waiting_for_boss = open && file != 15 && file % 3 == 0 && !boss_souls_ready(world, file);
    const bool tally = open && file != 15 && world.option("game_mode") == 1; // Tickets open levels only in Linear mode.
    // RenderGame polled the next Jump. Consume a denied press until release, even if the gate opens.
    auto& buttons = map_game->at<std::uint16_t>("InputManager::g_curButtonsPressed");
    denied_jump = (buttons & 0x4000) && (denied_jump || !open);
    if (denied_jump) buttons &= 0xbfff;
    lock.unlock();

    const auto& text = map_game->region == "russian" ? russian_labels : english_labels;
    int y = 80;
    auto line = [&](const char* format, auto... values) {
        char label[48];
        std::snprintf(label, sizeof(label), format, values...);
        int x = 256;
        if (y == 80) {
            const char* prefix = open ? text.open : text.locked;
            // The selector centers each string and advances 13 pixels per byte, including spaces.
            const int prefix_width = 13 * static_cast<int>(std::strlen(prefix));
            const int label_width = 13 * static_cast<int>(std::strlen(label));
            const int left = x - (prefix_width + label_width) / 2;
            draw_bitmap_text(prefix, y, left + prefix_width / 2, open ? 0 : 255, open ? 255 : 0, 0, 0x60);
            x = left + prefix_width + label_width / 2;
        }
        draw_text(label, y, x);
        y += 20;
    };
    if (gate.missing_tokens) line(text.tokens.for_count(gate.missing_tokens), gate.missing_tokens);
    if (gate.required_tickets) line(text.tickets.for_count(gate.required_tickets), tickets, gate.required_tickets);
    if (gate.needs_unlock) line("%s", text.unlock);
    if (gate.missing_stars) line(text.missions.for_count(gate.missing_stars), gate.missing_stars);
    if (souls) line(text.missing_souls.for_count(souls), souls);
    else if (waiting_for_boss) line("%s", text.boss_souls);
    else if (tally) line(text.tally, tickets);
    else if (open) line("%s", text.ready);
}

// Nullsub6 runs at the end of each selector iteration with no arguments pushed.
// The caller keeps the one-based card at esp+0x14 and its live token counter at esp+0x44.
#ifdef _MSC_VER
static_assert(sizeof(void*) == 4);
__declspec(noinline) void end_of_card() {
    auto* stack = static_cast<std::uint8_t*>(_AddressOfReturnAddress()) + sizeof(void*);
#else // Host tests compile this branch and never call it.
__attribute__((noinline)) void end_of_card() {
    auto* stack = static_cast<std::uint8_t*>(__builtin_frame_address(0)) + 2 * sizeof(void*);
#endif
    native_end_of_card();
    display_card(*reinterpret_cast<const int*>(stack + 0x14), *reinterpret_cast<int*>(stack + 0x44));
}

bool leaving_title, claimed, stopped, show_start_ap;

void reset_progress() {
    auto* save = reinterpret_cast<void*>(map_game->address("SaveManager::g_save0Data"));
    using Progress = void (*)(void*);
    reinterpret_cast<Progress>(map_game->address("SaveManager::InitProgressData"))(save);
    reinterpret_cast<Progress>(map_game->address("SaveManager::LoadProgressData"))(save);
    map_game->at<int>("Toy2::LevelSelect::g_levelSelectCursor") = 0;
    map_game->at<int>("Toy2::g_saveLoaded") = 0;
}

void refuse_hooks(const std::string& reason) {
    stopped = true;
    set_title_connection(ConnectionMode::off);
    log("Archipelago gameplay hooks refused: " + reason);
}

bool gameplay_hooks(GameHooks wanted) {
    std::string reason;
    if (set_game_hooks(wanted, reason)) return true;
    refuse_hooks(reason);
    return false;
}

int load_profile(int mode) {
    std::string reason;
    const bool loaded = run_profile_menu(mode, map_game->at<int>("Toy2::g_saveLoaded") != 0, reason);
    if (!reason.empty()) refuse_hooks(reason);
    if (!claimed) {
        if (loaded) {
            map_game->at<int>("Toy2::LevelSelect::g_levelSelectCursor") = 0;
            claimed = true;
        } else gameplay_hooks(GameHooks::none);
    }
    return loaded;
}

void press_jump_frame() {
    native_title_render();
    const int next = map_game->at<int>("Toy2::MainMenu::g_nextScreen");
    const bool real = map_game->at<int>("Toy2::g_attractModeTimer") < 0;
    if (real && (!next || next == 2)) {
        set_title_connection(ConnectionMode::retry);
        poll_commands();
    } else if (!claimed) set_title_connection(ConnectionMode::off);
}

void title_choice(int& next, const char*& text) {
    bool ready, online;
    {
        std::lock_guard lock(world_mutex);
        ready = world.ready;
        online = world.online;
    }
    const bool loaded = map_game->at<int>("Toy2::g_saveLoaded") != 0;
    if (claimed && !ready) {
        stopped = true;
        claimed = show_start_ap = false;
        if (loaded) {
            reset_progress();
            text = native_start_text; // Draw already selected Continue for this frame.
        }
        gameplay_hooks(GameHooks::none);
        set_title_connection(ConnectionMode::off);
        if (next == 2 || next == 4) next = 1; // The selected AP game or file menu lost its profile.
    }
    if (!next) {
        leaving_title = false;
        set_title_connection(ConnectionMode::retry);
        poll_commands();
        show_start_ap = !map_game->bad_ini && !stopped && ready && (claimed ? !loaded : online);
        return;
    }
    if (leaving_title) return;
    leaving_title = true;
    // Draw sets next before drawing this frame. Use the label the player saw before pressing Jump.
    if (!claimed && (next == 2 || next == 4)) {
        if (show_start_ap) {
            if (!ready || !gameplay_hooks(next == 2 ? GameHooks::gameplay : GameHooks::profile_menu)) next = 1;
            else if (next == 2) {
                reset_progress();
                claimed = true;
            }
        } else if (save_binding_ready() && !gameplay_hooks(GameHooks::none)) next = 1;
    }
    if (!claimed) {
        const bool passive_menu = next == 3 || next == 5; // Options or Movie Viewer.
        set_title_connection(passive_menu ? ConnectionMode::keep_online : ConnectionMode::off);
    }
}

void title_entry(int y, const char* text, int alpha) {
    if (map_game->at<int>("Toy2::g_attractModeTimer") >= 0) {
        if (!claimed) set_title_connection(ConnectionMode::off);
        native_menu_text(y, text, alpha);
        return;
    }
    title_choice(map_game->at<int>("Toy2::MainMenu::g_nextScreen"), text);
    const bool russian = map_game->region == "russian";
    const char* footer = russian ? "c " TS2AP_VERSION : "v " TS2AP_VERSION; // The Russian font renders 'c' as 'В'.
    if (map_game->bad_ini) footer = russian ? "oxibka ini" : "bad ini"; // Ошибка ИНИ
    if (show_start_ap) text = russian ? "rsaqs ap" : "start ap"; // Старт АП
    native_menu_text(y, text, alpha);
    draw_text(footer, 232, 160);
}

} // namespace

bool profile_claimed() { return claimed; }

void set_title_connection(ConnectionMode mode) {
    static auto current = ConnectionMode::off;
    if (current == mode) return;
    current = mode;
    if (!map_game->bad_ini) set_connection_mode(stopped ? ConnectionMode::off : mode);
    if (mode != ConnectionMode::retry) close_commands();
}

bool install_title_display(Game& game, std::string& reason) {
    draw_text = reinterpret_cast<decltype(draw_text)>(game.address("Renderer::Sprite::DrawWhiteText"));
    map_game = &game;
    // Renderer::DrawMainMenuText is unnamed in several symbol tables. Resolve it from the title menu's call for its first entry.
    const auto entry = game.address("Toy2::MainMenu::Draw") + 0x28d;
    std::uint8_t args[7];
    native_menu_text = reinterpret_cast<decltype(native_menu_text)>(original_game_callee(entry, args, sizeof(args)));
    if (args[0] != 0x68 || args[5] != 0x6a || args[6] != 120) return refuse(reason, "Unrecognized Start Game label");
    std::uint32_t label;
    std::memcpy(&label, args + 1, sizeof(label));
    native_start_text = reinterpret_cast<const char*>(label);
    native_title_render = reinterpret_cast<decltype(native_title_render)>(game.address("Toy2::MainMenu::RenderMenu"));
    return register_game_call(entry, native_menu_text, title_entry, reason) &&
           (game.bad_ini || register_game_call(game.address("Toy2::MainMenu::Tick") + 0x114, native_title_render, press_jump_frame, reason));
}

bool install_profile_menu(Game& game, std::string& reason) {
    for (const char* routine : {"SaveManager::InitProgressData", "SaveManager::LoadProgressData"}) {
        const auto entry = game.address(routine);
        if (std::memcmp(reinterpret_cast<const void*>(entry), original_game_code(entry, 8), 8))
            return refuse(reason, std::string("Native title reset routine changed: ") + routine);
    }
    return install_save_binding(game, reason) &&
           register_game_call(game.address("Toy2::ShowSaveScreen") + 0x5a, game.address("Toy2::TickSaveMenuMachine"), load_profile, reason);
}

bool install_progress_display(Game& game, std::string& reason) {
    const auto tick = game.address("Toy2::LevelSelect::Tick");
    // The Italian selector has two extra calls to draw a two-line title before this point.
    const auto site = tick + (game.region == "italian" ? 0xdfa : 0xdd0);
    static constexpr std::uint8_t tail[] = {0x8b, 0x44, 0x24, 0x20, 0x99, 0x33, 0xc2, 0x2b, 0xc2, 0x83, 0xf8, 0x1c};
    if (std::memcmp(reinterpret_cast<const void*>(site + 5), tail, sizeof(tail)) != 0) return refuse(reason, "Unrecognized level selector display call");
    draw_bitmap_text = reinterpret_cast<decltype(draw_bitmap_text)>(game.address("Renderer::Sprite::DrawBitmapText"));
    native_end_of_card = reinterpret_cast<decltype(native_end_of_card)>(game.address("Nullsub6"));
    return register_game_call(site, native_end_of_card, end_of_card, reason);
}

bool level_accessible(const World& state, int file) {
    return level_gate(state, file).open();
}

void eject_locked_level(Game& game) {
    auto& transition = game.at<std::int16_t>("Toy2::g_levelTransition");
    if (transition != 0) return;
    // Exit Level uses transition 5. The native fade starts as the timer crosses 46.
    transition = 5;
    game.at<std::int16_t>("Toy2::g_levelTransitionTimer") = 46;
}

std::uint32_t progress_map(Game& game, World& state) {
    denied_jump = false;
    restore_map_progress(game, state);
    publish_tracker_tab(state, 16);

    auto& index = game.at<std::int16_t>("Toy2::g_levelIndex");
    if (index < 0 || index >= stage_count || !level_accessible(state, story_files[index])) {
        for (int i = 0; i < stage_count; ++i) {
            if (level_accessible(state, story_files[i])) {
                index = static_cast<std::int16_t>(i);
                break;
            }
        }
    }
    // The vanilla map auto-advances after the first token. AP levels need not be adjacent.
    if (index >= 0 && index < stage_count)
        game.at<std::uint32_t>("SaveManager::g_curLevelTokenData") = saved(game, story_files[index]);

    // Expose every card for inspection. The live confirmation gate owns admission.
    return (std::uint32_t(std::clamp(state.count("Pizza Planet Token"), 0, 99)) << 16) | (stage_count - 1);
}

void progress_frame(Game& game, World& state, bool after) {
    if (!state.ready) return;
    const int file = game.file();
    if (!after) {
        before = {file, file % 3 ? collected_slots(game) : 0, in_victory_sequence(game, file)};
        return;
    }
    if (before.file != file) return;

    if (file % 3) {
        const int touched = (collected_slots(game) & ~before.slots) & saved(game, file);
        for (int slot = 0; slot < 5; ++slot) {
            if (touched & (1 << slot)) state.check(location(file, objectives[slot]));
        }
    } else if (!before.won && saved(game, file) == 0x80 && in_victory_sequence(game, file)) {
        if (file == 15) {
            if (!missing_final_souls(state)) state.goal();
        } else if (boss_souls_ready(state, file)) {
            state.check(location(file, "Defeat Reward 1"));
            state.check(location(file, "Defeat Reward 2"));
        }
    }
}
}
