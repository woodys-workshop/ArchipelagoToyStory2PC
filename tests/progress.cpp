#ifndef _WIN32
#define __cdecl
#endif
#include "../src/progress.cpp"
#include "../src/save_binding.cpp"
#include "../src/state.hpp"

#include <cassert>
#include <cstdlib>

namespace ap {
namespace {
Game game{"us"};
std::uint16_t buttons;
int save_loaded, next_screen, attract_timer = -1, cursor, live_progress, resets;
Record save_record, profile_record;
auto& saved_card = save_record[0x139];
bool hooks = true, allowed;
GameHooks installed;
enum class FileChoice { save, failed_open, short_read, load };
FileChoice file_choice;
std::vector<std::string> lines;
int prefix_x;
constexpr std::uint16_t jump = 0x4000, right = 0x20;
constexpr Id token = 1966211117, ticket = 1966211101, unlock = 1966211116;
constexpr Id woody = 1966211172, jessie = 1966211187, star = 1966211158;

void room(Json options) {
    world = {};
    world.ready = world.online = true;
    world.slot = 1;
    world.options = std::move(options);
    world.options["missions"] = Json::array();
    world.items = {{"Pizza Planet Token", token}, {"Final Showdown Ticket", ticket}, {"Final Showdown Unlock", unlock},
                   {"Soul of Woody", woody}, {"Soul of Jessie", jessie}, {"Mission Star", star}};
}

void receive(std::initializer_list<Id> ids) {
    std::vector<Receipt> items;
    for (Id id : ids) items.push_back({id, -1, 0, 0});
    std::string reason;
    assert(receive_items(world, world.receipts.size(), items, reason) == ReceiptResult::ok);
}

void capture_status(const char* text, int y, int x, std::uint8_t red, std::uint8_t green, std::uint8_t blue, int arg) {
    const std::string_view prefix(text);
    const bool open = prefix == "open: " || prefix == "oskqyso. ";
    assert(open || prefix == "locked: " || prefix == "hakqyso. ");
    assert(red == (open ? 0 : 255) && green == (open ? 255 : 0) && blue == 0 && arg == 0x60);
    assert(lines.empty() && y == 80);
    prefix_x = x;
    lines.emplace_back(text);
}

void capture(const char* text, int y, int x) {
    if (y == 80) {
        assert(lines.size() == 1);
        const int prefix_width = 13 * static_cast<int>(lines.front().size());
        const int left = prefix_x - prefix_width / 2;
        lines.front() += text;
        assert(left == 256 - 13 * static_cast<int>(lines.front().size()) / 2);
        assert(x - 13 * static_cast<int>(std::strlen(text)) / 2 == left + prefix_width);
    } else {
        assert(x == 256 && y == 80 + 20 * static_cast<int>(lines.size()));
        lines.emplace_back(text);
    }
}

void title_menu() {
    hooks = false;
    record = &save_record;
    native_init = [](void* p) { assert(p == record); saved_card = 0; };
    native_read = [](void* p, std::size_t size, std::size_t count, GameFile*) {
        assert(size == 1 && count == profile_record.size());
        if (file_choice == FileChoice::short_read) --count;
        std::memcpy(p, profile_record.data(), count);
        return count;
    };
    native_menu = [](int mode) {
        assert(mode == 0 && hooks);
        if (file_choice == FileChoice::save) {
            assert(!saved_card && live_progress == 123); // Only the clean record could be written to an AP slot.
            return 0;
        }
        if (file_choice != FileChoice::failed_open) read_slot(record, 1, record->size(), nullptr);
        return 1; // The native menu accepts a named slot even if opening or reading it failed.
    };
    native_start_text = "start game";
    native_title_render = [] {};
    native_menu_text = [](int y, const char* text, int alpha) {
        assert(y == 120 && alpha == 128);
        lines.emplace_back(text);
    };
    draw_text = [](const char* text, int y, int x) {
        assert(y == 232 && x == 160);
        lines.emplace_back(text);
    };
    auto check = [](const char* native, const char* first, const char* footer) {
        lines.clear();
        title_entry(120, native, 128);
        assert((lines == std::vector<std::string>{first, footer}));
    };
    const auto footer = "v " TS2AP_VERSION;
    world.ready = world.online = false;
    press_jump_frame();
    assert(allowed && !hooks);
    next_screen = 1; // Press Jump timed out without drawing the first row.
    press_jump_frame();
    assert(!allowed && !hooks);
    next_screen = 0;
    check("start game", "start game", footer);
    world.ready = world.online = true;
    next_screen = 2; // Authentication completed between the displayed label and Jump.
    check("start game", "start game", footer);
    check("start game", "start game", footer);
    assert(!allowed && !hooks && !resets && next_screen == 2);

    next_screen = 0;
    save_loaded = 1;
    cursor = 6;
    saved_card = live_progress = 123;
    world.online = false;
    check("continue game", "continue game", footer);
    assert(allowed && !hooks);
    next_screen = 4; // A personal Load Game keeps its slots even if login completes during the fade.
    world.online = true;
    check("continue game", "continue game", footer);
    assert(!allowed && !hooks);
    next_screen = 0;
    check("continue game", "start ap", footer);
    next_screen = 3;
    check("continue game", "start ap", footer);
    assert(!allowed && !hooks);
    for (auto failed : {FileChoice::save, FileChoice::failed_open, FileChoice::short_read}) {
        next_screen = 0;
        check("continue game", "start ap", footer);
        next_screen = 4;
        check("continue game", "start ap", footer);
        assert(!allowed && hooks && installed == GameHooks::profile_menu);
        file_choice = failed;
        assert(!load_profile(0) && !hooks && !claimed);
        assert(save_loaded && cursor == 6 && saved_card == 123 && live_progress == 123 && !resets);
    }

    next_screen = 0;
    check("continue game", "start ap", footer);
    next_screen = 2;
    check("continue game", "start ap", footer);
    check("start game", "start ap", footer);
    assert(allowed && hooks && claimed && !save_loaded && !cursor && !saved_card && !live_progress && resets == 1);
    save_loaded = 1;
    cursor = 6;
    saved_card = live_progress = 42;
    next_screen = 0;
    world.online = false;
    check("continue game", "continue game", footer);
    next_screen = 2;
    check("continue game", "continue game", footer);
    assert(allowed && hooks && live_progress == 42 && resets == 1);

    world.ready = false; // Terminal refusal of a claimed profile.
    next_screen = 0;
    check("continue game", "start game", footer);
    assert(!hooks && !claimed && !allowed && !save_loaded && !cursor && !saved_card && !live_progress && resets == 2);
    next_screen = 4;
    check("start game", "start game", footer);
    assert(next_screen == 4 && !hooks && resets == 2);

    next_screen = 0;
    stopped = false;
    game.bad_ini = true;
    check("start game", "start game", "bad ini");
    game.region = "russian";
    check("native", "native", "oxibka ini");
    game.bad_ini = false;
    world.ready = world.online = true;
    check("native", "rsaqs ap", "c " TS2AP_VERSION);
    next_screen = 4;
    check("native", "rsaqs ap", "c " TS2AP_VERSION);
    world.online = false;
    file_choice = FileChoice::load;
    profile_record[0x139] = 70;
    assert(load_profile(0) && !allowed && hooks && claimed && installed == GameHooks::gameplay);
    live_progress = saved_card; // ShowSaveScreen reloads the record after the file menu.
    save_loaded = 1;
    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    assert(allowed);
    next_screen = 4;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    assert(load_profile(0) && allowed);
    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    next_screen = 2;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    assert(live_progress == 70 && resets == 2);

    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    next_screen = 5; // Movie Viewer reads the live save record.
    check("native continue", "native continue", "c " TS2AP_VERSION);
    world.ready = false;
    native_start_text = "native start";
    check("native continue", "native start", "c " TS2AP_VERSION);
    assert(next_screen == 5 && !hooks && !claimed && !save_loaded && !saved_card && !live_progress && resets == 3);
}

void sample(int card, std::uint16_t pressed = 0) {
    int counter = -1;
    buttons = pressed;
    lines.clear();
    display_card(card, counter);
    assert(counter == world.count("Pizza Planet Token"));
}

void combined_final() {
    room({{"game_mode", 0}, {"goal_conditions", 6}, {"final_showdown_token_gate", 5}, {"defeated_bosses_required", 3},
          {"mission_required", {{"race", 2}}}, {"require_woody_jessie_souls", 3}});
    constexpr Id yard_star = 1966220092, space_star = 1966220122;
    world.options["missions"] = {
        {"race", "Construction Yard", "Construction Yard - Race Token", "Construction Yard - Star Command Mission - Race Token", 0, yard_star},
        {"race", "Al's Space Land", "Al's Space Land - Race Token", "Al's Space Land - Star Command Mission - Race Token", 0, space_star},
    };
    world.active_ids = {yard_star, space_star};
    receive({token, token, ticket});
    sample(15, jump | right);
    assert((lines == std::vector<std::string>{"locked: 3 tokens needed", "1/3 tickets", "level unlock needed",
                                              "2 mission stars missing", "2 souls missing"}));
    assert(!level_accessible(world, 15) && buttons == right);

    receive({token, token, token, ticket, ticket, unlock, star});
    world.checked_ids.insert(yard_star);
    sample(15, jump | right);
    assert((lines == std::vector<std::string>{"locked: 1 mission star missing", "2 souls missing"}));
    assert(!level_accessible(world, 15) && buttons == right);

    receive({star});
    assert(level_accessible(world, 15) && !world.checked_ids.count(space_star));
    for (int frame = 0; frame < 2; ++frame) {
        sample(15, jump | right);
        assert(buttons == right && lines == std::vector<std::string>{"open: 2 souls missing"});
    }
    sample(15);
    sample(15, jump | right);
    assert(buttons == (jump | right));
}

void linear_mission_stars() {
    room({{"game_mode", 1}, {"linear_final_showdown_token_gate", 5}, {"mission_required", {{"combined", 1}}}});
    const std::string shop = "Andy's House - Hamm's Shop - Slot 3";
    world.options["missions"] = {{"hamm", "Andy's House", shop, shop, 1, 1966219074}};
    world.active_ids = {1966219074};
    receive({ticket, ticket, ticket, ticket, token, token, token, token, token});
    sample(15);
    assert(!level_accessible(world, 15) && lines == std::vector<std::string>{"locked: 1 mission star missing"});
    receive({star});
    sample(15, jump);
    assert(level_accessible(world, 15) && buttons == jump && world.checked_ids.empty() && world.pending_ids.empty());
}

void token_only_final() {
    room({{"game_mode", 0}, {"goal_conditions", 0}, {"final_showdown_token_gate", 2}, {"defeated_bosses_required", 3},
          {"require_woody_jessie_souls", 3}, {"starting_levels", Json::array({"Andy's House"})}});
    receive({token, token});
    sample(15, jump);
    assert(level_accessible(world, 15) && buttons == jump && lines == std::vector<std::string>{"open: 2 souls missing"});
    receive({woody, jessie});
    sample(15, jump);
    assert(level_accessible(world, 15) && buttons == jump && lines == std::vector<std::string>{"open: ready to enter"});
    sample(1);
    assert(lines == std::vector<std::string>{"open: ready to enter"}); // Open mode has no ticket tally.
    game.region = "russian";
    sample(1);
    assert(lines == std::vector<std::string>{"oskqyso. mogno cojsi"});
    sample(2);
    assert(lines == std::vector<std::string>{"hakqyso. ntgfn kl)w tqocn'"});
    game.region = "us";
}

void donated_ticket() {
    room({{"game_mode", 1}, {"bombs_away_token_gate", 3}});
    constexpr Id defeat = 1966212305;
    world.locations["Bombs Away! - Defeat Reward 1"] = defeat;
    world.active_ids = {defeat};
    receive({token, token, ticket});
    assert(level_accessible(world, 4)); // The ticket opens Construction Yard.
    sample(3, jump);
    assert(!level_accessible(world, 6) && !buttons && lines == std::vector<std::string>{"locked: 1 token needed"});
    world.checked_ids.insert(defeat);
    sample(3);
    assert(level_accessible(world, 6) && lines == std::vector<std::string>{"open: 1/4 tickets"});
}

void one_token_linear_final() {
    room({{"game_mode", 1}, {"linear_final_showdown_token_gate", 1}, {"final_showdown_token_gate", 20}});
    receive({ticket, ticket, ticket, ticket});
    sample(15, jump);
    assert(!level_accessible(world, 15) && !buttons && lines == std::vector<std::string>{"locked: 1 token needed"});
    sample(15);
    receive({token});
    sample(15, jump);
    assert(level_accessible(world, 15) && buttons == jump && lines == std::vector<std::string>{"open: ready to enter"});
}
} // namespace

std::uintptr_t Game::address(std::string_view name) const {
    if (name == "InputManager::g_curButtonsPressed") return reinterpret_cast<std::uintptr_t>(&buttons);
    if (name == "Toy2::g_saveLoaded") return reinterpret_cast<std::uintptr_t>(&save_loaded);
    if (name == "Toy2::MainMenu::g_nextScreen") return reinterpret_cast<std::uintptr_t>(&next_screen);
    if (name == "Toy2::g_attractModeTimer") return reinterpret_cast<std::uintptr_t>(&attract_timer);
    if (name == "Toy2::LevelSelect::g_levelSelectCursor") return reinterpret_cast<std::uintptr_t>(&cursor);
    if (name == "SaveManager::g_save0Data") return reinterpret_cast<std::uintptr_t>(record);
    if (name == "SaveManager::InitProgressData") return reinterpret_cast<std::uintptr_t>(native_init);
    if (name == "SaveManager::LoadProgressData") return reinterpret_cast<std::uintptr_t>(+[](void* p) {
        assert(p == record); live_progress = saved_card; ++resets;
    });
    throw std::logic_error(std::string(name));
}
bool save_binding_ready() { return hooks; }
bool set_game_hooks(GameHooks wanted, std::string&) { installed = wanted; hooks = wanted != GameHooks::none; return true; }
void set_connection_allowed(bool enabled) { allowed = enabled; }
std::uintptr_t original_game_callee(std::uintptr_t, std::uint8_t*, std::size_t) { std::abort(); }
int Game::file() const { return 16; }
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { std::abort(); }
void moves_committed(const World&) { std::abort(); }
void log(std::string_view) { std::abort(); }
} // namespace ap

int main() {
    using namespace ap;
    map_game = &game;
    draw_text = capture;
    draw_bitmap_text = capture_status;
    combined_final();
    linear_mission_stars();
    token_only_final();
    donated_ticket();
    one_token_linear_final();
    title_menu();
}
