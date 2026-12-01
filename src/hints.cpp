#include "hints.hpp"
#include "api.hpp"
#include "collectible_map.hpp"
#include "commands.hpp"
#include "missions.hpp"
#include "overlay.hpp"
#include "text.hpp"

#include <algorithm>

namespace ap {
namespace {
bool enabled = true;

struct Page {
    const char* title;
    bool (*applies)(const World&);
    std::vector<std::string> (*rows)(const World&); // Up to 13 rows of 60 lowercase characters fit above the notice.
    std::string (*act)(World&, int row); // Returns the message for the selected row. Null for a read-only page.
};

bool hide_and_seek(const World& state) { return state.option("rexsanity") == 2; }

std::vector<std::string> rex_levels(const World&) {
    std::vector<std::string> rows{"current level"};
    for (const auto& level : collectibles::toy_levels) rows.push_back(lower(level_name(level.file)));
    return rows;
}

std::string hint_rex(World& state, int row) {
    const int file = row ? collectibles::toy_levels[row - 1].file : state.current_file;
    if (file % 3 == 0) return "Rex does not hide in a boss stage.";
    std::vector<std::string> links;
    return client_command(state, "/hint_rex " + std::string(level_name(file)), links);
}

bool has_missions(const World& state) { return !state.options.at("missions").empty(); }

std::vector<std::string> mission_table(const World& state) {
    struct Column { const char* category; const char* heading; };
    constexpr Column columns[] = {{"race", "race"}, {"hamm", "hamm"}, {"boss", "boss"}, {"hidden", "hidden"},
                                  {"missing_toys", "toys"}, {"potato_head", "part"}};
    const auto cell = [](std::string text) { text.resize(8, ' '); return text; };
    std::vector<std::string> rows{cell("")};
    for (const auto& column : columns) rows[0] += cell(column.heading);
    for (const auto& level : collectibles::toy_levels) {
        std::string line = cell(level_abbreviations[level.file]);
        for (const auto& column : columns) {
            const char* status = "";
            for (const auto& m : state.options.at("missions")) {
                if (m.at(0) != column.category || m.at(1).get_ref<const std::string&>() != level_name(level.file)) continue;
                status = state.checked_ids.count(m.at(5).get<Id>()) ? "done" : "open";
                break;
            }
            line += cell(status);
        }
        rows.push_back(line);
    }
    const MissionProgress progress(state);
    const auto& required = state.options.at("mission_required");
    std::string stars = cell("stars");
    if (const auto combined = required.find("combined"); combined != required.end()) {
        stars += progress.tally("combined", combined->get<int>());
    } else {
        for (const auto& column : columns) {
            const auto need = required.find(column.category);
            stars += cell(need == required.end() ? "" : progress.tally(column.category, need->get<int>()));
        }
    }
    rows.push_back(stars);
    if (progress.extra_stars) {
        rows.push_back("extra stars: " + std::to_string(progress.extra_stars) + " (any category); still needed: " +
                       std::to_string(progress.missing_stars));
    }
    return rows;
}

constexpr Page pages[] = {
    {"rex hint", hide_and_seek, rex_levels, hint_rex},
    {"missions", has_missions, mission_table, nullptr},
};

constexpr int pause_button = 8, up = 0x10, down = 0x40, cancel = 0x1000, jump = 0x4000;
int depth, choice, row; // depth: 0 the native menu, 1 the row is selected, 2 the list of pages, 3 a page.

void mark(std::string& line) { line = "> " + line + " <"; }

// Moves a cursor with Up and Down over the rows below the title and marks its row.
void move_cursor(int& cursor, int pressed, std::vector<std::string>& lines) {
    cursor = std::clamp(cursor + bool(pressed & down) - bool(pressed & up), 0, static_cast<int>(lines.size()) - 2);
    mark(lines[cursor + 1]);
}
} // namespace

void enable_hints_menu(bool on) { enabled = on; }

std::vector<std::string> hints_menu_frame(const Game& game, World& state) {
    std::vector<const Page*> listed;
    if (enabled && state.ready) {
        for (const auto& page : pages) if (page.applies(state)) listed.push_back(&page);
    }
    // The native menu stays on its main page and last row ("exit level") while the row or a page is selected.
    const bool main_page = !listed.empty() && game.at<std::int16_t>("Toy2::g_pauseMenuType") == 0;
    const bool last_row = game.at<std::int16_t>("Toy2::g_gameMenuScrollIdx") == 3;
    if (!main_page || !last_row) depth = 0;
    if (!main_page) return {};

    // The native menu acts on a button that is set in the current word and clear in the previous one, which its next sample replaces.
    auto& previous = game.at<std::uint16_t>("InputManager::g_prevButtonsPressed");
    const int pressed = game.at<std::uint16_t>("InputManager::g_curButtonsPressed") & ~previous;
    if (depth == 1) previous |= up | down | jump;
    if (depth >= 2) previous |= ~pause_button;

    std::vector<std::string> lines{"randomizer hints"};
    if (depth == 0) {
        if (last_row && (pressed & down)) depth = 1;
    } else if (depth == 1) {
        mark(lines[0]);
        if (pressed & up) depth = 0;
        if (pressed & jump) depth = 2;
    } else if (depth == 2) {
        for (const Page* page : listed) lines.push_back(page->title);
        move_cursor(choice, pressed, lines);
        if (pressed & jump) {
            depth = 3;
            row = 0;
        }
        if (pressed & cancel) depth = 1;
    } else {
        const Page& page = *listed[choice];
        lines = page.rows(state);
        lines.insert(lines.begin(), page.title);
        if (page.act) {
            move_cursor(row, pressed, lines);
            if (pressed & jump) {
                const auto reply = page.act(state, row);
                queue_overlay(state, OverlayCategory::system, reply);
                log(reply);
            }
        }
        if (pressed & cancel) depth = 2;
    }
    // At 31 the game draws its selected row in the color of the other rows.
    if (depth) game.at<std::int16_t>("Toy2::g_pauseMenuBlinkTimer") = 31;
    return lines;
}
} // namespace ap
