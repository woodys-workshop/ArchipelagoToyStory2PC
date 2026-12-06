#ifndef _WIN32
#define __cdecl
#endif
static int native_frame[11]; // The save menu's callers keep its page at ESP+0x24.
static int& menu_page = native_frame[10];
#define _AddressOfReturnAddress() static_cast<void*>(native_frame)
#include "../src/progress.cpp"
#include "../src/save_binding.cpp"
#include "../src/state.hpp"

#include <cassert>
#include <cstdlib>
#include <random>

namespace ap {
namespace {
Game game{"us"};
std::uint16_t buttons;
int save_loaded, next_screen, attract_timer = -1, cursor, live_progress, resets;
Record save_record, profile_record;
auto& saved_card = save_record[0x139];
bool hooks = true;
ConnectionMode connection;
GameHooks installed;
enum class FileChoice { cancel, failed_open, short_read, cancelled_read, cancel_then_save, lost_profile, load, save };
FileChoice file_choice;
const char* selected_slot = "Toy201.sav";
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

std::string slot_bytes(const std::string& label, const Record& data) {
    const auto length = static_cast<std::uint32_t>(label.size());
    return std::string(reinterpret_cast<const char*>(&length), sizeof(length)) + label +
           std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

std::string contents(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    assert(file);
    return {std::istreambuf_iterator<char>(file), {}};
}

bool write_slot(const char* name, const std::string& bytes) {
    auto* file = reinterpret_cast<std::FILE*>(open_slot(name, "wb"));
    if (!file) return false;
    assert(std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size());
    assert(!std::fclose(file));
    return true;
}

void title_menu() {
    namespace fs = std::filesystem;
    const auto old_dir = fs::current_path();
    const auto dir = fs::temp_directory_path() / ("ts2-save-test-" + std::to_string(std::random_device{}()));
    assert(fs::create_directory(dir));
    fs::current_path(dir);
    hooks = false;
    record = &save_record;
    native_open = [](const char* path, const char* mode) { return reinterpret_cast<GameFile*>(std::fopen(path, mode)); };
    native_read = [](void* p, std::size_t size, std::size_t count, GameFile* file) {
        return std::fread(p, size, count, reinterpret_cast<std::FILE*>(file));
    };
    std::string reason;
    assert(prepare_save_binding(dir / "profile", reason));
    const auto saves = dir / "profile/saves";
    save_record.fill(0x17);
    const auto ordinary = slot_bytes("ordinary", save_record);
    assert(write_slot("Toy201.sav", ordinary));
    profile_record.fill(0x45);
    profile_record[0x139] = 11;
    const auto existing = slot_bytes("AP", profile_record);
    std::ofstream(saves / "Toy201.sav", std::ios::binary) << existing;
    Record other_record;
    other_record.fill(0x67);
    other_record[0x139] = 7;
    const auto other = slot_bytes("AP 7", other_record);
    std::ofstream(saves / "Toy207.sav", std::ios::binary) << other;

    native_tint = [](int, int, int, int) {};
    native_sound = [](int, int, int, int) { return 0; };
    native_menu = [](int mode) {
        assert(hooks);
        menu_page = 0;
        open_menu(128, 128, 128, 12);
        const bool load_only = !mode && (!claimed || !save_loaded);
        assert(menu_page == (load_only ? 1 : 0));
        if (mode) menu_page = 2;
        if (load_only) {
            for (int i = 1; i <= 8; ++i) {
                const auto name = "Toy20" + std::to_string(i) + ".sav";
                assert(!open_slot(name.c_str(), "wb"));
            }
        }
        if (file_choice == FileChoice::save) {
            assert(write_slot(selected_slot, slot_bytes("AP", *record)) == !load_only);
            return 0;
        }
        auto cancel = [load_only] {
            menu_page = 0; // The native load page stores zero before playing the Cancel sound.
            cancel_load(2, 4608, 80, 80);
            assert(menu_page == (load_only ? 3 : 0));
        };
        if (file_choice == FileChoice::cancel) {
            cancel();
            return 0;
        }
        auto failed_open = [] {
            const fs::path named = "profile/saves/Toy207.sav";
            fs::rename(named, "parked.sav"); // The native menu already read this slot's label.
            assert(!open_slot("Toy207.sav", "rb"));
            fs::rename("parked.sav", named);
        };
        if (file_choice == FileChoice::failed_open) {
            failed_open();
            return 1;
        }
        auto* stream = open_slot(selected_slot, "rb");
        auto* file = reinterpret_cast<std::FILE*>(stream);
        std::uint32_t size = 0;
        assert(file && std::fread(&size, sizeof(size), 1, file) == 1);
        const bool short_read = file_choice == FileChoice::short_read;
        assert(!std::fseek(file, size + short_read, SEEK_CUR));
        assert(read_slot(record, 1, record->size(), stream) == record->size() - short_read);
        assert(!std::fclose(file));
        if (file_choice == FileChoice::cancelled_read || file_choice == FileChoice::cancel_then_save) {
            assert(read_record);
            cancel(); // Jump and Cancel are independent branches in one frame.
            if (menu_page == 0) {
                if (file_choice == FileChoice::cancel_then_save) assert(write_slot("Toy202.sav", slot_bytes("AP", *record)));
                else failed_open();
            }
        }
        if (file_choice == FileChoice::lost_profile) world.ready = false;
        return 1; // The native success flag survives Cancel and also accepts a failed fopen.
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
    world.ready = world.online = true;
    press_jump_frame();
    assert(connection == ConnectionMode::retry && !hooks);
    next_screen = 1; // Press Jump timed out without drawing the first row.
    press_jump_frame();
    assert(connection == ConnectionMode::off && !hooks);
    next_screen = 0;
    press_jump_frame();
    assert(connection == ConnectionMode::retry);
    attract_timer = 30;
    lines.clear();
    title_entry(120, "start game", 128);
    assert(lines == std::vector<std::string>{"start game"} && connection == ConnectionMode::off && !hooks);
    press_jump_frame();
    assert(connection == ConnectionMode::off);
    attract_timer = -1;
    world.ready = world.online = false;
    check("start game", "start game", footer);
    world.ready = world.online = true;
    next_screen = 2; // Authentication completed between the displayed label and Jump.
    check("start game", "start game", footer);
    check("start game", "start game", footer);
    assert(connection == ConnectionMode::off && !hooks && !resets && next_screen == 2);

    next_screen = 0;
    save_loaded = 1;
    cursor = 6;
    saved_card = live_progress = 123;
    world.online = false;
    check("continue game", "continue game", footer);
    assert(connection == ConnectionMode::retry && !hooks);
    next_screen = 4; // A personal Load Game keeps its slots even if login completes during the fade.
    world.online = true;
    check("continue game", "continue game", footer);
    assert(connection == ConnectionMode::off && !hooks);
    next_screen = 0;
    check("continue game", "start ap", footer);
    next_screen = 3;
    check("continue game", "start ap", footer);
    world.online = false; // The room drops while Options is open.
    next_screen = 0;
    check("continue game", "continue game", footer);
    assert(connection == ConnectionMode::retry && !hooks && !resets && live_progress == 123);
    world.online = true;
    const auto before = save_record;
    for (auto failed : {FileChoice::cancel, FileChoice::failed_open, FileChoice::short_read, FileChoice::cancelled_read, FileChoice::lost_profile}) {
        next_screen = 0;
        check("continue game", "start ap", footer);
        next_screen = 4;
        check("continue game", "start ap", footer);
        assert(connection == ConnectionMode::off && hooks && installed == GameHooks::profile_menu);
        assert(!open_slot("Toy201.sav", "wb") && !open_slot("Toy208.sav", "wb"));
        assert(write_slot("Toy200.sav", "settings") && write_slot("Toy299.sav", "controls"));
        assert(contents("Toy200.sav") == "settings" && contents("Toy299.sav") == "controls");
        file_choice = failed;
        assert(!load_profile(0) && !hooks && !claimed);
        assert(save_loaded && cursor == 6 && save_record == before && live_progress == 123 && !resets);
        assert(contents("Toy201.sav") == ordinary && contents(saves / "Toy201.sav") == existing);
        assert(contents(saves / "Toy207.sav") == other);
        assert(std::distance(fs::directory_iterator(saves), fs::directory_iterator{}) == 2);
    }

    world.ready = true;
    for (int menu : {3, 5}) {
        next_screen = 0;
        check("continue game", "start ap", footer);
        next_screen = menu;
        check("continue game", "start ap", footer);
        assert(connection == ConnectionMode::keep_online && !hooks && !claimed);
    }
    next_screen = 0;
    check("continue game", "start ap", footer);
    next_screen = 2;
    check("continue game", "start ap", footer);
    check("start game", "start ap", footer);
    assert(connection == ConnectionMode::retry && hooks && claimed && !save_loaded && !cursor && !saved_card && !live_progress && resets == 1);
    saved_card = live_progress = 3;
    selected_slot = "Toy202.sav";
    file_choice = FileChoice::save;
    assert(!native_menu(1)); // Post-level first save, before any native Continue flag.
    const auto first_save = slot_bytes("AP", save_record);
    assert(contents(saves / "Toy202.sav") == first_save && !fs::exists("Toy202.sav"));
    save_loaded = 1;
    cursor = 6;
    saved_card = live_progress = 42;
    next_screen = 0;
    world.online = false;
    check("continue game", "continue game", footer);
    next_screen = 2;
    check("continue game", "continue game", footer);
    assert(connection == ConnectionMode::retry && hooks && live_progress == 42 && resets == 1);

    world.ready = false; // Terminal refusal of a claimed profile.
    next_screen = 0;
    check("continue game", "start game", footer);
    assert(!hooks && !claimed && connection == ConnectionMode::off && !save_loaded && !cursor && !saved_card && !live_progress && resets == 2);
    for (int choice : {2, 4}) {
        next_screen = 0;
        check("start game", "start game", footer);
        next_screen = choice;
        check("start game", "start game", footer);
        assert(next_screen == choice && !hooks && connection == ConnectionMode::off && resets == 2);
    }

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
    selected_slot = "Toy201.sav";
    file_choice = FileChoice::load;
    assert(load_profile(0) && connection == ConnectionMode::off && hooks && claimed && installed == GameHooks::gameplay);
    assert(save_record == profile_record && contents(saves / "Toy201.sav") == existing);
    live_progress = saved_card; // ShowSaveScreen reloads the record after the file menu.
    save_loaded = 1;
    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    assert(connection == ConnectionMode::retry);
    next_screen = 4;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    selected_slot = "Toy207.sav";
    assert(load_profile(0) && connection == ConnectionMode::retry && save_record == other_record);
    live_progress = saved_card;
    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    next_screen = 2;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    assert(live_progress == 7 && resets == 2);

    cursor = 8; // Level-select Cancel retains the Continue flag and the selected card.
    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    next_screen = 4;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    selected_slot = "Toy201.sav";
    file_choice = FileChoice::cancelled_read;
    assert(!load_profile(0) && save_record == other_record && contents(saves / "Toy202.sav") == first_save);
    file_choice = FileChoice::cancel_then_save;
    assert(!load_profile(0) && save_record == other_record && contents(saves / "Toy202.sav") == slot_bytes("AP", other_record));
    assert(claimed && save_loaded && cursor == 8 && live_progress == 7);
    file_choice = FileChoice::save;
    saved_card = 5;
    assert(!load_profile(0) && claimed && installed == GameHooks::gameplay);
    const auto updated = slot_bytes("AP", save_record);
    assert(contents(saves / "Toy201.sav") == updated);

    save_loaded = cursor = live_progress = 0; // Quit to Title, Game Over and credits reset native progress.
    save_record.fill(0);
    const auto fresh = save_record;
    next_screen = 0;
    check("native start", "rsaqs ap", "c " TS2AP_VERSION);
    next_screen = 4;
    check("native start", "rsaqs ap", "c " TS2AP_VERSION);
    assert(!load_profile(0) && contents(saves / "Toy201.sav") == updated); // Forced Save from reset RAM.
    selected_slot = "Toy208.sav";
    assert(!load_profile(0) && !fs::exists(saves / "Toy208.sav"));
    selected_slot = "Toy207.sav";
    file_choice = FileChoice::cancelled_read;
    assert(!load_profile(0) && claimed && !save_loaded && save_record == fresh && connection == ConnectionMode::retry);
    assert(contents(saves / "Toy207.sav") == other && contents("Toy201.sav") == ordinary && !fs::exists("Toy202.sav"));

    file_choice = FileChoice::load;
    assert(load_profile(0) && save_record == other_record && world.ready && !world.online);
    save_loaded = 1;
    live_progress = saved_card;
    selected_slot = "Toy208.sav";
    file_choice = FileChoice::save;
    assert(!native_menu(1) && contents(saves / "Toy208.sav") == slot_bytes("AP", other_record));
    selected_slot = "Toy201.sav";
    file_choice = FileChoice::lost_profile;
    assert(!load_profile(0) && !world.ready && claimed && save_loaded && save_record == other_record);
    assert(contents(saves / "Toy201.sav") == updated && contents(saves / "Toy207.sav") == other);

    world.ready = true;
    next_screen = 0;
    check("native continue", "native continue", "c " TS2AP_VERSION);
    next_screen = 5; // Movie Viewer reads the live save record.
    check("native continue", "native continue", "c " TS2AP_VERSION);
    world.ready = false;
    native_start_text = "native start";
    check("native continue", "native start", "c " TS2AP_VERSION);
    assert(next_screen == 5 && !hooks && !claimed && !save_loaded && !saved_card && !live_progress && resets == 3);
    fs::current_path(old_dir);
    fs::remove_all(dir);
}

void sample(int card, std::uint16_t pressed = 0) {
    int counter = -1;
    buttons = pressed;
    lines.clear();
    display_card(card, counter);
    assert(counter == world.count("Pizza Planet Token") && world.current_file == 16);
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
    if (name == "SaveManager::InitProgressData") return reinterpret_cast<std::uintptr_t>(+[](void* p) {
        assert(p == record); saved_card = 0;
    });
    if (name == "SaveManager::LoadProgressData") return reinterpret_cast<std::uintptr_t>(+[](void* p) {
        assert(p == record); live_progress = saved_card; ++resets;
    });
    throw std::logic_error(std::string(name));
}
bool save_binding_ready() { return hooks; }
bool set_game_hooks(GameHooks wanted, std::string&) { installed = wanted; hooks = wanted != GameHooks::none; return true; }
void set_connection_mode(ConnectionMode mode) { connection = mode; }
const std::uint8_t* original_game_code(std::uintptr_t, std::size_t) { std::abort(); }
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
