#include "../src/hints.cpp"

#include <cassert>
#include <cstdlib>

namespace ap {
static std::uint16_t buttons, previous;
static std::int16_t native_page, native_row, blink;
static std::string command, notice, logged;

std::uintptr_t Game::address(std::string_view name) const {
    if (name == "InputManager::g_curButtonsPressed") return reinterpret_cast<std::uintptr_t>(&buttons);
    if (name == "InputManager::g_prevButtonsPressed") return reinterpret_cast<std::uintptr_t>(&previous);
    if (name == "Toy2::g_pauseMenuType") return reinterpret_cast<std::uintptr_t>(&native_page);
    if (name == "Toy2::g_gameMenuScrollIdx") return reinterpret_cast<std::uintptr_t>(&native_row);
    if (name == "Toy2::g_pauseMenuBlinkTimer") return reinterpret_cast<std::uintptr_t>(&blink);
    throw std::logic_error(std::string(name));
}
int Game::file() const { std::abort(); }
void moves_committed(const World&) { std::abort(); }
std::string client_command(World&, std::string_view line, std::vector<std::string>&) {
    command = line;
    return "reply";
}
void queue_overlay(const World&, OverlayCategory, std::string_view text) { notice = text; }
void log(std::string_view text) { logged = text; }

static World state;
static std::vector<std::string> lines;

// One paused frame with these buttons newly pressed. Returns the presses left for the native menu.
static int frame(int pressed) {
    buttons = static_cast<std::uint16_t>(pressed);
    previous = 0;
    lines = hints_menu_frame(Game{}, state);
    return buttons & ~previous;
}
} // namespace ap

int main() {
    using namespace ap;
    using Lines = std::vector<std::string>;
    constexpr Id house_race = 10, yard_race = 11;
    state.ready = true;
    state.current_file = 4;
    state.options = {{"rexsanity", 2}, {"mission_required", {{"race", 2}}},
                     {"missions", {{"race", "Andy's House", "", "", 0, house_race}, {"race", "Construction Yard", "", "", 0, yard_race}}}};
    state.checked_ids = {yard_race};

    // The row is listed on every native row and selected by Down on the last one, which the native menu ignores.
    native_row = 2;
    assert(frame(down) == down && lines == Lines{"randomizer hints"});
    native_row = 3;
    blink = 7;
    assert(frame(0) == 0 && lines == Lines{"randomizer hints"} && blink == 7);
    assert(frame(down) == down);
    assert(frame(up | cancel) == cancel && lines == Lines{"> randomizer hints <"}); // Up returns to the native row.
    assert(frame(0) == 0 && lines == Lines{"randomizer hints"});

    // Jump opens the list, a page and a row's action. The native menu sees the Pause button only.
    frame(down);
    assert(frame(jump) == 0 && blink == 31);
    assert(frame(jump | pause_button) == pause_button && (lines == Lines{"randomizer hints", "> rex hint <", "missions"}));
    assert(frame(up) == 0 && lines.size() == 12 && lines[0] == "rex hint" && lines[1] == "> current level <");
    assert(frame(jump) == 0 && command == "/hint_rex Construction Yard" && notice == "reply" && logged == "reply");
    state.current_file = 6; // Bombs Away!
    assert(frame(jump) == 0 && notice == "Rex does not hide in a boss stage." && logged == notice);
    frame(down);
    frame(down);
    assert(frame(jump | 1) == 0 && command == "/hint_rex Andy's Neighborhood" && lines[3] == "> andy's neighborhood <");

    // Cancel steps back to the list. A page opens on its first row. The cursor stops at the last entry.
    frame(cancel);
    frame(jump);
    assert(frame(cancel) == 0 && lines[1] == "> current level <");
    frame(down);
    assert(frame(down) == 0 && lines[2] == "> missions <");

    // Missions is a read-only table.
    frame(jump);
    command.clear();
    assert(frame(jump | down) == 0 && command.empty() && lines.size() == 13 && lines[0] == "missions");
    assert(lines[2].substr(0, 16) == "ah      open    " && lines[4].substr(0, 16) == "cy      done    ");
    assert(lines[12].substr(0, 16) == "stars   1/2     ");
    state.pending_ids = {house_race};
    state.inventory["Mission Star"] = 2;
    frame(0);
    assert(lines[2].substr(0, 16) == "ah      open    " && lines[12].substr(0, 16) == "stars   1/2     ");
    assert(lines.size() == 14 && lines.back() == "extra stars: 1 (any category); still needed: 0");
    state.options["mission_required"] = {{"combined", 2}};
    frame(0);
    assert(lines[12] == "stars   2/2");
    frame(cancel);
    assert(frame(cancel) == 0 && (lines == Lines{"randomizer hints", "rex hint", "> missions <"}));
    assert(frame(0) == 0 && lines == Lines{"> randomizer hints <"});

    // A new pause starts on the first native row. Other native pages and slots without a page have no row.
    frame(jump);
    native_row = 0;
    assert(frame(jump) == jump && lines == Lines{"randomizer hints"});
    native_page = 3;
    assert(frame(down) == down && lines.empty());
    native_page = 0;
    state.options = {{"rexsanity", 1}, {"missions", Json::array()}};
    assert(frame(0) == 0 && lines.empty());
    state.options["rexsanity"] = 2;
    assert(frame(0) == 0 && lines == Lines{"randomizer hints"});
    enable_hints_menu(false);
    native_row = 3;
    assert(frame(down) == down && frame(jump) == jump && lines.empty());
}
