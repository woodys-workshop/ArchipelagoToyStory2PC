#include "hints.hpp"
#include "collectible_map.hpp"
#include "commands.hpp"
#include "missions.hpp"
#include "text.hpp"

#include <algorithm>
#include <sstream>

namespace ap {
namespace {
bool enabled = true;

struct Page {
    const char* title;
    bool (*applies)(const World&);
    std::vector<HudLine> (*rows)(const World&); // Up to 13 rows of 60 lowercase characters fit above the notice.
    void (*act)(World&, int row) = nullptr;
    int (*initial_row)(const World&) = nullptr;
};

constexpr int pause_button = 8, up = 0x10, down = 0x40, cancel = 0x1000, jump = 0x4000;
int depth, choice, row; // depth: 0 the native menu, 1 the row is selected, 2 the list of pages, 3 a page, 4 the reply to a row of it.
std::vector<HudLine> reply;

bool npc_shuffle(const World& state) { return state.option("npc_shuffle") != 0; }

std::vector<HudLine> hint_levels(const World&) {
    std::vector<HudLine> rows{{{"current level"}}};
    for (const auto& level : collectibles::toy_levels) rows.push_back({{lower(level_name(level.file))}});
    return rows;
}

void hint_npcs(World& state, int chosen) {
    const int file = chosen ? collectibles::toy_levels[chosen - 1].file : state.current_file;
    std::vector<std::string> links;
    std::istringstream text(file % 3 == 0 ? "NPC Shuffle moves nobody in a boss stage." :
        client_command(state, "/hint_npcs " + std::string(level_name(file)), links));
    reply.clear();
    for (std::string line; std::getline(text, line);) {
        log(line);
        reply.push_back({{line}});
    }
    depth = 4;
}

bool has_missions(const World& state) { return !state.options.at("missions").empty(); }

std::vector<HudLine> mission_table(const World& state) {
    constexpr const char* level_labels[] = {
        "", "house", "neighborhood", "", "construction", "alleys", "", "toy barn", "space land",
        "", "elevator", "penthouse", "", "airport", "tarmac",
    };
    struct Column { const char* category; const char* heading; };
    constexpr Column columns[] = {{"race", "race"}, {"hamm", "hamm"}, {"boss", "boss"}, {"hidden", "hidden"},
                                  {"missing_toys", "toys"}, {"potato_head", "part"}};
    constexpr std::size_t level_width = 14;
    const auto cell = [](HudSpan span, std::size_t width = 7) {
        span.text.resize(width, ' ');
        return span;
    };
    std::vector<HudLine> rows{{cell({}, level_width)}};
    for (const auto& column : columns) rows[0].push_back(cell({column.heading}));
    for (const auto& level : collectibles::toy_levels) {
        auto& line = rows.emplace_back();
        line.push_back(cell({level_labels[level.file]}, level_width));
        for (const auto& column : columns) {
            auto status = cell({"-", HudColor::grey});
            for (const auto& m : state.options.at("missions")) {
                if (m.at(0).get_ref<const std::string&>() != column.category ||
                    m.at(1).get_ref<const std::string&>() != level_name(level.file)) continue;
                const Id star = m.at(5).get<Id>();
                if (state.checked_ids.count(star)) status = cell({"done", HudColor::grey});
                else status = cell({"open", HudColor::green});
                break;
            }
            line.push_back(std::move(status));
        }
    }
    const MissionProgress progress(state);
    const auto& required = state.options.at("mission_required");
    auto& stars = rows.emplace_back();
    if (const auto combined = required.find("combined"); combined != required.end()) {
        stars.push_back({"stars: " + progress.tally("combined", combined->get<int>())});
    } else {
        stars.push_back(cell({"stars"}, level_width));
        for (const auto& column : columns) {
            const auto need = required.find(column.category);
            stars.push_back(cell({need == required.end() ? "" : progress.tally(column.category, need->get<int>())}));
        }
    }
    if (progress.extra_stars) {
        rows.push_back({{"extra stars: " + std::to_string(progress.extra_stars) + " (any category); still needed: " +
                         std::to_string(progress.missing_stars)}});
    }
    return rows;
}

std::vector<HudLine> feed_rows(const World& state) {
    std::vector<HudLine> rows{{{"off"}}, {{"sent"}}, {{"received"}}, {{"both"}}};
    rows[feed_mode(state)].push_back({" - on", HudColor::green});
    return rows;
}

constexpr Page pages[] = {
    {"npc hint", npc_shuffle, hint_levels, hint_npcs},
    {"missions", has_missions, mission_table},
    {"item feed", nullptr, feed_rows, set_item_feed, feed_mode},
};

void mark(HudLine& line) {
    line.front().text.insert(0, "> ");
    line.back().text += " <";
    for (auto& span : line) span.color = HudColor::orange;
}

int move_cursor(int cursor, int pressed, std::size_t count) {
    return std::clamp(cursor + bool(pressed & down) - bool(pressed & up), 0, static_cast<int>(count) - 1);
}
} // namespace

void enable_hints_menu(bool on) { enabled = on; }
void close_hints_menu() { depth = 0; }

std::vector<HudLine> hints_menu_frame(const Game& game, World& state) {
    if (!enabled || !state.ready || game.at<std::int16_t>("Toy2::g_pauseMenuType") != 0) {
        depth = 0;
        return {};
    }
    // The native menu stays on its main page and last row ("exit level") while the row or a page is selected.
    const bool last_row = game.at<std::int16_t>("Toy2::g_gameMenuScrollIdx") == 3;
    if (!last_row) depth = 0;

    std::vector<const Page*> listed;
    for (const auto& page : pages) if (!page.applies || page.applies(state)) listed.push_back(&page);

    // The native menu acts on a button that is set in the current word and clear in the previous one, which its next sample replaces.
    auto& previous = game.at<std::uint16_t>("InputManager::g_prevButtonsPressed");
    int pressed = game.at<std::uint16_t>("InputManager::g_curButtonsPressed") & ~previous;

    const int initial_depth = depth;
    if (depth == 0) {
        if (last_row && (pressed & down)) depth = 1;
    } else if (depth == 1) {
        if (pressed & (up | cancel)) depth = 0;
        else if (pressed & jump) {
            choice = 0;
            depth = 2;
        }
    } else if (depth == 2) {
        choice = move_cursor(choice, pressed, listed.size());
        if (pressed & cancel) depth = 1;
        else if (pressed & jump) {
            const Page& page = *listed[choice];
            row = page.initial_row ? page.initial_row(state) : 0;
            depth = 3;
            pressed = 0; // Opening a page does not confirm the highlighted row.
        }
    } else if (pressed & cancel) --depth;

    if (initial_depth || depth) previous |= ~pause_button;
    // At 31 the game draws its selected row in the color of the other rows.
    if (depth) game.at<std::int16_t>("Toy2::g_pauseMenuBlinkTimer") = 31;
    if (depth >= 3) {
        const Page& page = *listed[choice];
        auto lines = page.rows(state);
        if (page.act && depth == 3) {
            row = move_cursor(row, pressed, lines.size());
            if (pressed & jump) {
                page.act(state, row);
                lines = page.rows(state);
            }
            mark(lines[row]);
        }
        if (depth == 4) lines = reply;
        lines.insert(lines.begin(), HudLine{{page.title}});
        return lines;
    }
    std::vector<HudLine> lines{{{"randomizer"}}};
    if (depth == 1) mark(lines[0]);
    if (depth == 2) {
        for (const Page* page : listed) lines.push_back({{page->title}});
        mark(lines[choice + 1]);
    }
    return lines;
}
} // namespace ap
