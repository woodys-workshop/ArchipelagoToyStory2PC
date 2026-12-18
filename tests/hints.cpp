#include "../src/hints.cpp"

#include <cassert>
#include <cstdlib>

namespace ap {
static std::uint16_t buttons, previous;
static std::int16_t native_page, native_row, blink;
static std::string command, logged;
static int mode = 2;
static std::vector<int> selections;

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
    return "level:\nnpc: place";
}
void log(std::string_view text, std::string_view) { (logged += text) += '|'; }
int feed_mode(const World&) { return mode; }
void set_item_feed(World&, int choice) {
    mode = choice;
    selections.push_back(choice);
}

static World state;
static std::vector<HudLine> lines;

static bool operator==(const HudSpan& a, const HudSpan& b) { return a.text == b.text && a.color == b.color; }

// One paused frame. Returns the new presses left for the native menu.
static int frame(int current, int prior = 0) {
    buttons = static_cast<std::uint16_t>(current);
    previous = static_cast<std::uint16_t>(prior);
    lines = hints_menu_frame(Game{}, state);
    return buttons & ~previous;
}
} // namespace ap

int main() {
    using namespace ap;
    using Lines = std::vector<HudLine>;
    const HudLine menu{{"randomizer"}}, selected_menu{{"> randomizer <", HudColor::orange}};
    const HudLine npc{{"npc hint"}}, selected_npc{{"> npc hint <", HudColor::orange}};
    const HudLine missions{{"missions"}}, selected_missions{{"> missions <", HudColor::orange}};
    const HudLine feed{{"item feed"}}, selected_feed{{"> item feed <", HudColor::orange}};
    const HudLine selected_current{{"> current level <", HudColor::orange}};
    constexpr Id house_race = 10, yard_race = 11, yard_toys = 12;
    state.ready = true;
    state.current_file = 4;
    state.options = {{"npc_shuffle", 1}, {"mission_required", {{"race", 2}, {"missing_toys", 1}}},
                     {"missions", {{"race", "Andy's House", "", "", 0, house_race},
                                   {"race", "Construction Yard", "", "", 0, yard_race},
                                   {"missing_toys", "Construction Yard", "", "", 0, yard_toys}}}};
    state.checked_ids = {yard_race};

    // A new Down press on Exit Level selects Randomizer, even when Jump rises in the same sample.
    native_row = 2;
    assert(frame(down) == down && lines == Lines{menu});
    native_row = 3;
    blink = 7;
    assert(frame(0) == 0 && lines == Lines{menu} && blink == 7);
    assert(frame(down | jump, down) == jump && lines == Lines{menu} && blink == 7);
    assert(frame(down | jump) == 0 && lines == Lines{selected_menu} && blink == 31);
    assert(frame(up) == 0 && lines == Lines{menu});
    assert(frame(down | pause_button) == pause_button && lines == Lines{selected_menu});
    assert(frame(1 | cancel) == 0 && lines == Lines{menu}); // The shared Select/Cancel binding returns to Exit Level.

    // Jump opens the list, a page and a row's action. The native menu sees the Pause button only.
    assert(frame(down) == 0 && lines == Lines{selected_menu});
    assert(frame(jump) == 0 && (lines == Lines{menu, selected_npc, missions, feed}));
    assert(frame(jump | pause_button) == pause_button && lines[0] == npc && lines[1] == selected_current && command.empty());
    assert(frame(up) == 0 && lines.size() == 12 && lines[0] == npc && lines[1] == selected_current);
    // A level's row opens the reply of /hint_npcs, a row per line. Jump has no effect there. Cancel returns to the levels.
    const Lines reply{npc, {{"level:"}}, {{"npc: place"}}};
    assert(frame(jump) == 0 && command == "/hint_npcs Construction Yard" && lines == reply && logged == "level:|npc: place|");
    command.clear();
    assert(frame(jump | down) == 0 && command.empty() && lines == reply);
    assert(frame(cancel) == 0 && lines.size() == 12 && lines[1] == selected_current);
    state.current_file = 6; // Bombs Away!
    assert(frame(jump) == 0 && command.empty() && (lines == Lines{npc, {{"NPC Shuffle moves nobody in a boss stage."}}}));
    frame(cancel);
    frame(down);
    frame(down);
    assert(frame(jump | 1) == 0 && command == "/hint_npcs Andy's Neighborhood" && lines == reply);
    frame(cancel);
    assert(lines[1] == HudLine{{"current level"}} && (lines[3] == HudLine{{"> andy's neighborhood <", HudColor::orange}}));

    // Cancel returns to the list. NPC Hint reopens on Current Level.
    assert(frame(cancel) == 0 && (lines == Lines{menu, selected_npc, missions, feed}));
    assert(frame(jump) == 0 && lines[1] == selected_current);
    frame(cancel);
    assert(frame(down) == 0 && (lines == Lines{menu, npc, selected_missions, feed}));

    // Missions is a read-only table.
    frame(jump);
    command.clear();
    assert(frame(jump | down) == 0 && command.empty());
    const HudSpan blank{"       "}, unassigned{"-      ", HudColor::grey};
    const HudSpan open{"open   ", HudColor::green}, done{"done   ", HudColor::grey};
    Lines table{missions, {{std::string(14, ' ')}, {"race   "}, {"hamm   "}, {"boss   "}, {"hidden "}, {"toys   "}, {"part   "}}};
    for (std::string label : {"house", "neighborhood", "construction", "alleys", "toy barn", "space land",
                              "elevator", "penthouse", "airport", "tarmac"}) {
        label.resize(14, ' ');
        table.push_back({{label}, unassigned, unassigned, unassigned, unassigned, unassigned, unassigned});
    }
    table[2][1] = open;
    table[4][1] = done;
    table[4][5] = open;
    const HudSpan stars{"stars         "};
    const HudLine tallies{stars, {"1/2    "}, blank, blank, blank, {"0/1    "}, blank};
    table.push_back(tallies);
    assert(lines == table);
    state.pending_ids = {house_race};
    state.inventory["Mission Star"] = 2;
    frame(0);
    assert(lines[2][1] == open && lines[12] == tallies);
    assert(lines.size() == 14 && lines.back() == HudLine{{"extra stars: 1 (any category); still needed: 1"}});
    state.options["mission_required"] = {{"combined", 2}};
    frame(0);
    assert(lines[12] == HudLine{{"stars: 2/2"}});
    assert(lines.size() == 14 && lines.back() == HudLine{{"extra stars: 1 (any category); still needed: 0"}});
    assert(frame(cancel) == 0 && (lines == Lines{menu, npc, selected_missions, feed}));

    // The page opens on the active mode. Moving only changes the cursor; Jump applies that row directly.
    frame(down);
    assert(frame(down) == 0 && (lines == Lines{menu, npc, missions, selected_feed}));
    const auto orange = HudColor::orange;
    const HudLine off{{"off"}}, sent{{"sent"}}, received{{"received"}}, both{{"both"}};
    const HudSpan on{" - on", HudColor::green};
    assert(frame(jump) == 0 && (lines == Lines{feed, off, sent, {{"> received", orange}, {" - on <", orange}}, both}));
    assert(frame(jump, jump) == 0 && selections.empty());
    frame(up);
    frame(up);
    assert(frame(up) == 0 && (lines == Lines{feed, {{"> off <", orange}}, sent, {{"received"}, on}, both}));
    assert(selections.empty());
    assert(frame(jump) == 0 && (lines == Lines{feed, {{"> off", orange}, {" - on <", orange}}, sent, received, both}));
    frame(down);
    assert(frame(cancel) == 0 && (lines == Lines{menu, npc, missions, selected_feed}));
    assert(frame(jump) == 0 && (lines[1] == HudLine{{"> off", orange}, {" - on <", orange}}));
    assert(selections == std::vector<int>{0});
    for (int i = 0; i < 3; ++i) frame(down);
    assert(frame(down) == 0 && (lines == Lines{feed, {{"off"}, on}, sent, received, {{"> both <", orange}}}));
    frame(jump);
    frame(up);
    frame(jump);
    frame(up);
    frame(jump);
    assert((selections == std::vector<int>{0, 3, 2, 1}));
    mode = 3; // A new server value moves the active marker without moving the player's cursor.
    assert(frame(0) == 0 && (lines == Lines{feed, off, {{"> sent <", orange}}, received, {{"both"}, on}}));
    frame(cancel);
    assert(frame(jump) == 0 && (lines[4] == HudLine{{"> both", orange}, {" - on <", orange}}));
    frame(cancel);
    assert(frame(cancel) == 0 && lines == Lines{selected_menu});
    assert(frame(jump) == 0 && (lines == Lines{menu, selected_npc, missions, feed}));

    frame(jump);
    close_hints_menu(); // The font disappeared on the open NPC page.
    assert(frame(cancel | jump) == (cancel | jump) && lines == Lines{menu});

    // Item Feed is available even without NPC Shuffle or a mission draw.
    native_page = 3;
    assert(frame(down) == down && lines.empty());
    native_page = 0;
    state.options["npc_shuffle"] = 0;
    frame(down);
    assert(frame(jump) == 0 && (lines == Lines{menu, selected_missions, feed}));
    frame(cancel);
    state.options["missions"] = Json::array();
    assert(frame(jump) == 0 && (lines == Lines{menu, selected_feed}));
    frame(cancel);
    state.options["npc_shuffle"] = 2;
    assert(frame(jump) == 0 && (lines == Lines{menu, selected_npc, feed}));
    native_row = 0; // A new pause starts on the first native row and closes the list.
    assert(frame(jump) == jump && lines == Lines{menu});
    state.ready = false;
    assert(frame(down) == down && lines.empty());
    state.ready = true;
    enable_hints_menu(false);
    assert(frame(down) == down && frame(jump) == jump && lines.empty());
}
