#include "commands.hpp"
#include "coin_map.hpp"
#include "collectible_map.hpp"
#include "missions.hpp"
#include "npcs.hpp"
#include "progress.hpp"
#include "skip_videos.hpp"
#include "souls.hpp"
#include "text.hpp"

#include <algorithm>
#include <atomic>
#include <sstream>

namespace ap {
namespace {
std::atomic<bool> coin_log{false};

constexpr const char* room_help =
    "Type a message for room chat, or !help for server commands.\n"
    "/received: show received items in order, with source locations and players.\n"
    "/missing [text]: show the status of this slot's matching checks.\n"
    "/items or /locations [text]: list names in the full game catalog.\n"
    "/item_groups or /location_groups [group name]: list groups or their members.\n"
    "Long lists show a page at a time. Add --page N to read another page.\n"
    "/ready: toggle your room ready status. /license: client, Archipelago and third-party license notices.\n"
    "/connect and /disconnect: room configuration. /exit: how to close the window or game.";
constexpr const char* ts2_help[] = {
    "/explain <location>: show its objective, requirements and available route videos (for example, /explain AH Missing Toys Token).",
    "/skipvideos [level|refresh]: list the current level's videos, choose another level (for example, CY), or download the sheet again. Click a video URL to open it.",
    "/hint_npcs <level>: show where NPC Shuffle put a level's NPCs (for example, /hint_npcs CY).",
    "/missions: list this slot's Star Command Missions and star requirements.",
    "/jumpscare [full|quiet|off]: cycle or set the trap for this slot.",
    "/speedup [on|off]: toggle Quick Loads for level entry and results screens.",
    "/shortcuts [on|off]: toggle Remembered Shortcuts: opened shortcuts and pushed boxes stay as you left them.",
    "/coinlog [on|off]: toggle coin detection messages.",
};

bool starts(std::string_view value, std::string_view prefix) {
    return value.substr(0, prefix.size()) == prefix;
}

struct ListQuery {
    std::string_view command, filter;
    size_t page = 1;
};

bool parse_list(ListQuery& query) {
    auto arg = query.filter;
    const auto flag = arg.rfind("--page");
    if (flag != arg.npos && (flag == 0 || arg[flag - 1] == ' ') && (flag + 6 == arg.size() || arg[flag + 6] == ' ')) {
        auto digits = trim(arg.substr(flag + 6));
        if (!parse_number(digits, query.page) || !query.page) return false;
        arg = trim(arg.substr(0, flag));
    }
    if (arg.size() >= 2 && arg.front() == arg.back() && (arg.front() == '"' || arg.front() == '\'')) {
        arg = arg.substr(1, arg.size() - 2);
    }
    query.filter = arg;
    return true;
}

template<class Row>
std::string list_page(const ListQuery& query, const std::string& heading, size_t count, size_t per_page, Row row) {
    const auto pages = count ? (count - 1) / per_page + 1 : 1;
    if (query.page > pages) return "Page out of range. Last page: " + std::to_string(pages) + '.';
    std::ostringstream out;
    out << heading;
    if (pages > 1) out << " (page " << query.page << '/' << pages << ')';
    const auto first = (query.page - 1) * per_page;
    for (size_t i = first; i < std::min(first + per_page, count); ++i) {
        out << '\n';
        row(out, i);
    }
    if (query.page < pages) {
        out << "\nNext: " << query.command;
        if (!query.filter.empty()) out << ' ' << query.filter;
        out << " --page " << query.page + 1;
    }
    return out.str();
}

std::string catalog_list(const World& state, const ListQuery& query, bool items) {
    std::vector<std::string_view> names;
    const auto filter = lower(query.filter);
    auto add = [&](std::string_view name) {
        if (lower(name).find(filter) != name.npos) names.push_back(name);
    };
    for (const auto& [name, id] : (items ? state.items : state.locations)) add(name);
    // CommonClient includes the shared Archipelago data package in both name lookups.
    if (items) add("Nothing");
    else { add("Cheat Console"); add("Server"); }
    return list_page(query, std::string(items ? "Item names" : "Location names") + " for Toy Story 2: " + std::to_string(names.size()),
                     names.size(), 200, [&](auto& out, size_t i) { out << names[i]; });
}

std::string missing_list(const World& state, const ListQuery& query) {
    const auto filter = lower(query.filter);
    std::vector<std::string> rows;
    size_t checked = 0, pending = 0;
    for (const auto& [name, id] : state.locations) {
        if (!state.active_ids.count(id) || lower(name).find(filter) == name.npos) continue;
        const char* status = "Missing: ";
        if (state.checked_ids.count(id)) { status = "Checked: "; ++checked; }
        else if (state.pending_ids.count(id)) { status = "Pending: "; ++pending; }
        rows.push_back(status + name);
    }
    std::ostringstream heading;
    heading << "Matching active checks: " << rows.size() - checked - pending << " missing, " << checked << " checked, " << pending << " pending.";
    return list_page(query, heading.str(), rows.size(), 200, [&](auto& out, size_t i) { out << rows[i]; });
}

std::string group_list(const World& state, const ListQuery& query, bool items) {
    const std::string kind = items ? "Item" : "Location";
    const auto& groups = items ? state.command_room->item_groups : state.command_room->location_groups;
    if (groups.empty()) return kind + " groups are unavailable for this room.";
    if (query.filter.empty()) {
        std::string result = kind + " groups for Toy Story 2: " + std::to_string(groups.size());
        for (const auto& [name, members] : groups) result += '\n' + name;
        return query.page == 1 ? result : "Page out of range. Last page: 1.";
    }
    auto filter = lower(query.filter);
    for (const auto& group : groups) {
        if (lower(group.first) == filter) {
            const auto& members = group.second;
            return list_page(query, kind + "s for " + kind + " Group \"" + group.first + "\": " + std::to_string(members.size()),
                             members.size(), 200, [&](auto& out, size_t i) { out << members[i]; });
        }
    }
    return "Unknown " + kind + " Group " + std::string(query.filter) + ". Use " + std::string(query.command) + " to list groups.";
}

std::string received_list(const World& state, const ListQuery& query) {
    if (!query.filter.empty()) return "Usage: /received [--page N]";
    const auto& room = state.command_room;
    const auto count = state.receipts.size();
    return list_page(query, std::to_string(count) + " received items, sorted by time:", count, 50, [&](auto& out, size_t i) {
        const auto& r = state.receipts[i];
        auto source = room->location_name(r.player, r.location);
        std::replace_if(source.begin(), source.end(), control_character, ' ');
        const auto player = r.player ? room->player_name(r.player) : "Archipelago";
        out << i + 1 << ". " << room->item_names.at(r.item) << " from " << source << " by " << player;
    });
}

std::string_view objective(std::string_view location) {
    const auto split = location.find(" - ");
    return split == location.npos ? location : location.substr(split + 3);
}

int level_file(std::string_view name) {
    // Abbreviations of the AP catalog's stage names, indexed by PC file: 3 is Slime Time and 6 Bombs Away.
    constexpr const char* abbreviations[] = {"", "ah", "an", "st", "cy", "ag", "ba", "atb", "asl", "tbe", "eh", "ap",
        "zurg", "ai", "tt", "fs"};
    auto key = lower(name);
    if (key == "aag") key = "ag";
    if (key == "final showdown") return 15;
    for (int file = 1; file <= 15; ++file) {
        if (key == abbreviations[file] || key == lower(level_name(file))) return file;
    }
    return 0;
}

std::string skipvideos(const World& state, std::string_view arg, std::vector<std::string>& links) {
    if (lower(arg) == "refresh") return skip_videos::refresh(true);
    skip_videos::refresh();
    ListQuery query{"/skipvideos", arg};
    if (!parse_list(query)) return "Specify a positive page number after --page.";
    int file = state.ready ? state.current_file : 0;
    if (!query.filter.empty()) {
        file = level_file(query.filter);
        if (!file) {
            const auto prefix = lower(query.filter);
            std::vector<int> matches;
            std::string levels;
            for (int i = 1; i <= 15; ++i) {
                if (i > 1) levels += ", ";
                levels += level_name(i);
                if (starts(lower(level_name(i)), prefix)) matches.push_back(i);
            }
            if (matches.size() != 1) return "Which level? " + levels;
            file = matches.front();
        }
    }
    return skip_videos::list(file, state.ready ? state.option("skips") : 3, query.page, links);
}

std::string mission_list(const World& state) {
    const auto& draw = state.options.at("missions");
    if (draw.empty()) return "Star Command Missions are off for this slot.";
    const MissionProgress progress(state);
    std::ostringstream out;
    out << "Star Command Missions: " << progress.completed << '/' << draw.size() << " complete.";
    for (const auto& [category, need] : state.options.at("mission_required").items()) {
        const bool combined = category == "combined";
        auto label = combined ? std::string("all categories") : category;
        std::replace(label.begin(), label.end(), '_', ' ');
        out << "\nGoal (" << label << "): " << progress.tally(category, need.get<int>()) << (combined ? " stars." : " stars from missions.");
    }
    if (progress.extra_stars) {
        out << "\nExtra Mission Stars received: " << progress.extra_stars << " (count toward any category).";
    }
    out << "\nMission Stars still needed: " << progress.missing_stars << '.';
    for (const auto& level : collectibles::toy_levels) {
        bool heading = false;
        const auto name = level_name(level.file);
        for (const auto& m : draw) {
            if (m.at(1).get_ref<const std::string&>() != name) continue;
            if (!heading) { out << '\n' << name << ':'; heading = true; }
            const bool checked = state.checked_ids.count(m.at(5).get<Id>()) != 0;
            out << (checked ? "\n  [x] " : "\n  [ ] ") << objective(m.at(2).get_ref<const std::string&>());
        }
    }
    return out.str();
}

// The check that the NPC of a role gives. Its route leads to the spot where he normally stands.
std::string npc_check(int file, int role) {
    constexpr const char* checks[] = {"Hamm's 50 Coins Token", "Missing Toys Token", "Give Potato Head His ", "Talk to Rex", "Race Token"};
    return std::string(level_name(file)) + " - " + checks[role] + (role == Potato ? cast_of(file)->part : "");
}

// Where NPC Shuffle put an NPC: his own role, the role of another NPC of the level, or rex1 to rex5. Empty if it does not place him.
std::string npc_spot(const World& state, int file, int role) {
    if (!state.option("npc_shuffle")) return {};
    return state.options.value(Json::json_pointer("/npc_spots/" + std::string(level_name(file)) + '/' + role_names[role]), "");
}

// The route to a spot is that of the check given there without NPC Shuffle.
std::string spot_route(int file, std::string_view spot) {
    const int hiding = hiding_spot(spot);
    return hiding ? std::string(level_name(file)) + " - Talk to Rex - Hiding Spot " + std::to_string(hiding) : npc_check(file, spot_index(spot));
}

std::string hint_npcs(World& state, std::string_view target) {
    if (!state.option("npc_shuffle")) return "NPC Shuffle is off in this slot.";
    int file = level_file(target);
    if (!file || file % 3 == 0) return "Usage: /hint_npcs <level name or abbreviation>: AH, AN, CY, AG, ATB, ASL, EH, AP, AI, TT.";
    std::string level(level_name(file));
    if (!state.online) return "The room is offline. Try again after the client reconnects.";
    // Every client reads a stored level as revealed. The number is Rex's hiding spot there, or 0.
    state.local["rex_hints"][level] = hiding_spot(npc_spot(state, file, Rex));
    std::string reply = level + ':';
    for (int role = 0; role < 5; ++role) {
        const auto spot = npc_spot(state, file, role);
        if (!spot.empty()) reply += '\n' + skip_videos::npc(npc_check(file, role)) + ": " + skip_videos::place(spot_route(file, spot));
    }
    return reply;
}

std::string explain_goal(const World& state) {
    const bool linear = state.option("game_mode") == 1;
    const int goal = linear ? goal_tokens | goal_bosses : goal_conditions[state.option("goal_conditions")];
    std::ostringstream out;
    out << "Prospector Showdown - Defeat GOAL: " << (state.finished ? "goal complete." : "goal not complete.");
    out << "\nLevel: " << (level_accessible(state, 15) ? "open." : "locked.");
    if (goal & goal_tokens) {
        out << "\nPizza Planet Tokens: " << state.count("Pizza Planet Token") << '/'
            << state.option(linear ? "linear_final_showdown_token_gate" : "final_showdown_token_gate") << '.';
    }
    if (goal & goal_bosses) {
        out << "\nBoss tickets: " << state.count("Final Showdown Ticket") << '/' << (linear ? 4 : state.option("defeated_bosses_required")) << '.';
    }
    if (goal & goal_unlock) {
        out << "\nFinal Showdown Unlock: " << (state.count("Final Showdown Unlock") ? "received." : "missing.");
    }
    if (!state.options.at("missions").empty()) out << "\nMission Stars still needed: " << MissionProgress(state).missing_stars << " (see /missions).";
    out << "\nFinal fight: " << missing_final_souls(state) << " required souls missing. Use Stomp or Spin and defeat the final bosses.";
    return out.str();
}

void explain_objective(std::ostringstream& out, const World& state, int file, std::string_view task) {
    const std::string level(level_name(file));
    if (starts(task, "Defeat Reward ")) {
        out << "\nDefeat the boss to collect both rewards.";
        if (!boss_souls_ready(state, file)) out << " The encounter is waiting for soul items.";
        return;
    }
    if (starts(task, "Give Potato Head His ")) {
        const auto item = "Missing " + std::string(task.substr(sizeof("Give Potato Head His ") - 1));
        out << "\nReturn the " << item << " item from Archipelago. " << (state.count(item) ? "You have it." : "You have not received it.");
        return;
    }
    for (const auto& toys : collectibles::toy_levels) {
        if (toys.file != file || task != "Missing Toys Token") continue;
        const bool bundled = state.option("missing_toy_bundle_size") == 5;
        const char* item = bundled ? toys.bundle : toys.item;
        out << "\nBring the received toys to their owner, then pick up the token. " << item << ": " << state.count(item) << '/' << (bundled ? 1 : 5) << " received.";
        return;
    }
    const bool shop = starts(task, "Hamm's Shop - Slot ");
    const bool bundle = starts(task, "Coin Bundle ");
    if (shop || bundle || task == "Hamm's 50 Coins Token") {
        auto stage = std::find_if(std::begin(coin_map::levels), std::end(coin_map::levels), [file](const auto& row) { return row.file == file; });
        if (stage == std::end(coin_map::levels)) return;
        const std::string prefix = std::to_string(stage - std::begin(coin_map::levels)) + ':';
        int physical = 0;
        if (auto coins = state.local.find("coins"); coins != state.local.end() && coins->is_object()) {
            for (auto it = coins->begin(); it != coins->end(); ++it) if (starts(it.key(), prefix)) ++physical;
        }
        int n = 0;
        if (shop || bundle) {
            auto num = task.substr(task.rfind(' ') + 1);
            if (!parse_number(num, n) || n < 1) return;
        }
        if (bundle) {
            const int size = state.option("coinsanity_checks_bundle_size");
            const int needed = size ? std::min(stage->sources, n * size) : stage->sources;
            out << "\nCollect distinct coin sources in this level: " << physical << '/' << needed << " needed.";
            return;
        }
        const int price = shop ? state.options.at("hamm_shop_prices").at(level).at(n - 1).get<int>() : 50;
        out << "\nShow Hamm " << price << " coins in this level.";
        if (state.option("coinsanity")) {
            const int size = state.option("coinsanity_received_bundle_size");
            out << " Coin Bundle items received for this level: " << state.count("Coin Bundle - " + level) << '/'
                << (price + size - 1) / size << " needed.";
        } else out << " Physical sources collected: " << physical << '.';
        out << (shop ? " You keep your coins after claiming items." : " Pick up the token he releases.");
        return;
    }
    if (task == "Race Token") out << "\nWin the level's challenge and pick up its token.";
    else if (task == "Talk to Rex") out << "\nSpeak to Rex.";
    else if (task == "Hidden Token") out << "\nFind and collect this level's hidden token.";
    else if (task == "Boss Token") out << "\nDefeat the level's miniboss, then pick up its token.";
    else if (starts(task, "Hint Block")) out << "\nActivate the named hint block.";
    else if (starts(task, "Coin - ")) out << "\nCollect the named coin or defeat its source.";
    else out << "\nCollect the named pickup in this level.";
    for (const auto& part : collectibles::race_parts) {
        if (part.file != file || task != "Race Token" || !state.option("racing_parts_sanity")) continue;
        const bool bundled = state.option("racing_parts_bundle_size") == 5;
        const char* item = bundled ? part.bundle : part.item;
        out << " The race starts once you have its Racing Parts. " << item << ": " << state.count(item) << '/' << (bundled ? 1 : 5) << " received.";
    }
}

std::string explain(const World& state, std::string_view target, std::vector<std::string>& links) {
    if (target.empty()) return "Usage: /explain <location>, for example /explain CY Race Token or /explain goal.";
    auto query = lower(target);
    auto split = query.find(' ');
    int alias = level_file(query.substr(0, split));
    if (alias && split != query.npos) {
        auto rest = trim(std::string_view(query).substr(split));
        if (starts(rest, "- ")) rest.remove_prefix(2);
        query = lower(level_name(alias)) + " - " + std::string(rest);
    }
    if (alias == 15 || query == "goal" || starts(query, "prospector showdown") || starts(query, "final showdown")) return explain_goal(state);
    std::string match;
    std::vector<std::string_view> partial;
    for (const auto& [name, id] : state.locations) {
        if (!state.active_ids.count(id)) continue;
        const auto candidate = lower(name);
        if (candidate == query) { match = name; break; }
        if (candidate.find(query) != candidate.npos) partial.push_back(name);
    }
    if (match.empty()) {
        if (partial.empty()) return "No active location matches that name. Try a level abbreviation and check name, such as AH Race Token.";
        if (partial.size() > 1) {
            std::string reply = "Several active locations match. Use a more specific name:";
            for (size_t i = 0; i < std::min<size_t>(5, partial.size()); ++i) { reply += '\n'; reply += partial[i]; }
            return reply;
        }
        match = partial.front();
    }
    const std::string level = match.substr(0, match.find(" - "));
    const int file = level_file(level);
    std::ostringstream out;
    out << match << ": ";
    const Id id = state.locations.at(match);
    if (state.checked_ids.count(id)) out << "checked.";
    else if (state.pending_ids.count(id)) out << "waiting for room acknowledgement.";
    else out << "unchecked.";
    out << "\nLevel: " << (level_accessible(state, file) ? "open." : "locked.");
    if (!state.option("game_mode")) {
        const auto& starting = state.options.at("starting_levels");
        if (std::find(starting.begin(), starting.end(), level) != starting.end()) out << " Starting level.";
        else out << " Requires " << level << " Unlock.";
    }
    std::string check = match;
    for (const auto& m : state.options.at("missions")) {
        if (m.at(3) == match) {
            check = m.at(2).get<std::string>();
            out << "\nStar Command Mission: " << objective(check) << '.';
            break;
        }
    }
    const auto task = objective(check);
    explain_objective(out, state, file, task);
    std::string route = check;
    bool show_media = true;
    if (starts(task, "Hamm's Shop - Slot ")) route = level + " - Hamm's 50 Coins Token";
    std::string home = route, way = route;
    for (int role = 0; role < 5; ++role) {
        const auto spot = npc_spot(state, file, role);
        if (spot.empty() || spot == role_names[role] || home != npc_check(file, role)) continue;
        // The NPC of this check stands on another spot. A race from there has a route of its own.
        way = spot_route(file, spot);
        route = role == RaceGiver ? home + " - " + spot : way;
        // Hide N Seek keeps the places of a level's NPCs secret until /hint_npcs stores the level.
        show_media = state.option("npc_shuffle") != 2 || state.local.contains(Json::json_pointer("/rex_hints/" + level));
        out << '\n' << skip_videos::npc(home);
        if (show_media) out << " is at " << skip_videos::place(way) << '.';
        else out << " has moved. To reveal where this level's NPCs are, use /hint_npcs " << level << '.';
    }
    out << skip_videos::explain(state, route, home, way, show_media, links);
    out << "\nFor a full reachability check, use Universal Tracker's /explain with the Toy Story 2 APWorld that generated your seed.";
    return out.str();
}

int switch_value(std::string_view arg, bool current) {
    if (arg.empty()) return !current;
    if (arg == "on" || arg == "1" || arg == "yes" || arg == "true") return 1;
    if (arg == "off" || arg == "0" || arg == "no" || arg == "false") return 0;
    return -1;
}

std::string speedup(World& state, const std::string& arg) {
    int on = switch_value(arg, quick_loads_enabled(state));
    if (on < 0) return "Usage: /speedup [on|off]. Omit the setting to toggle.";
    state.local["quick_loads"] = on != 0;
    return on ? "Quick Loads on: skip the level-entry prompt, the recap and the nonfinal boss results screen. Save from the title menu."
              : "Quick Loads off: wait for Jump at level entry and show the normal results screens.";
}

std::string shortcuts(World& state, const std::string& arg) {
    int on = switch_value(arg, !state.local.contains("shortcuts_off"));
    if (on < 0) return "Usage: /shortcuts [on|off]. Omit the setting to toggle.";
    if (on) state.local.erase("shortcuts_off");
    else state.local["shortcuts_off"] = true;
    return on ? "Remembered Shortcuts on: shortcuts you open and boxes you push are kept for this seed and put back in every visit."
              : "Remembered Shortcuts off: levels start as in the normal game, from the next visit. The room keeps what it has for turning this on again.";
}

std::string jumpscare(World& state, const std::string& arg) {
    int mode = jump_scare_mode(state);
    if (arg.empty()) mode = (mode + 1) % 3;
    else if (arg == "on" || arg == "full" || arg == "loud") mode = 0;
    else if (arg == "quiet" || arg == "quieter") mode = 1;
    else if (arg == "off") mode = 2;
    else return "Usage: /jumpscare [full|quiet|off]. Omit the mode to cycle.";
    state.local["jump_scare"] = mode;
    return std::string("Jump Scare for this slot: ") + (mode == 0 ? "full." : mode == 1 ? "quiet." : "off.");
}
} // namespace

bool coinlog_enabled() { return coin_log.load(); }

bool quick_loads_enabled(const World& state) {
    auto saved = state.local.find("quick_loads");
    return saved == state.local.end() || !saved->is_boolean() || saved->get<bool>();
}

int jump_scare_mode(const World& state) {
    auto saved = state.local.find("jump_scare");
    if (saved != state.local.end() && in_range(*saved, 0, 2)) return saved->get<int>();
    return state.option("quieter_jump_scare") ? 1 : 0;
}

void configure_commands(const Config& config) {
    skip_videos::load_cache(config.runtime_directory());
    coin_log = config.coin_log;
    bind_command_key(config.command_key);
    log("Toy Story 2 commands (/help lists every command):");
    for (auto row : ts2_help) log(row);
}

std::string client_command(World& state, std::string_view line, std::vector<std::string>& video_links) {
    video_links.clear();
    line = trim(line);
    if (line.empty()) return {};
    if (line.size() > 2048 || std::any_of(line.begin(), line.end(), control_character))
        return "Enter one line, up to 2048 UTF-8 bytes.";
    if (line.front() != '/') {
        if (!state.online || !state.ready) return "Room offline. Your message was not sent.";
        if (state.outgoing.size() >= 128) return "The send queue is full. Try again in a moment.";
        state.outgoing.push_back({{"cmd", "Say"}, {"text", std::string(line)}});
        return {}; // The room sends chat and command responses via PrintJSON.
    }
    const auto command = lower(line.substr(0, line.find(' ')));
    const auto arg = trim(line.substr(command.size()));
    if (command == "/help") {
        std::string help = room_help;
        for (auto row : ts2_help) { help += '\n'; help += row; }
        return help;
    }
    if (command == "/skipvideos") return skipvideos(state, arg, video_links);
    if (command == "/license")
        return "Archipelago 0.6.8 license: https://github.com/ArchipelagoMW/Archipelago/blob/0.6.8/LICENSE\n"
               "License resources in ToyStory2AP.asi:\n"
               "ToyStory2AP (MIT): TOYSTORY2AP_LICENSE\n"
               "libcurl: CURL_LICENSE\nnlohmann/json: NLOHMANN_JSON_LICENSE\nzlib: ZLIB_LICENSE";
    if (command == "/connect" || command == "/disconnect")
        return "The PC client uses ToyStory2AP.ini and reconnects automatically after a lost connection. Close the game, set Server and Slot to change rooms or Enabled=false to disconnect, then restart.";
    if (command == "/exit") return "Press Escape to close this window. Quit Toy Story 2 from its game menu to disconnect.";
    if (command == "/coinlog") {
        int on = switch_value(lower(arg), coinlog_enabled());
        if (on < 0) return "Usage: /coinlog [on|off]. Omit the setting to toggle.";
        coin_log = on != 0;
        return on ? "Coin and enemy detection logging is on." : "Coin and enemy detection logging is off.";
    }
    const bool list = command == "/received" || command == "/missing" || command == "/items" || command == "/locations" ||
                      command == "/item_groups" || command == "/location_groups";
    if (command != "/missions" && command != "/hint_npcs" && command != "/hint_rex" && command != "/explain" && command != "/jumpscare" && command != "/speedup" && command != "/shortcuts" && command != "/ready" && !list)
        return "Unknown local command. Use /help, or !help for server commands.";
    if (!state.ready) return "This command needs a connected Toy Story 2 slot.";
    if (list) {
        ListQuery query{command, arg};
        if (!parse_list(query)) return "Specify a positive page number after --page.";
        if (command == "/received") return received_list(state, query);
        if (command == "/item_groups" || command == "/location_groups") return group_list(state, query, command == "/item_groups");
        if (command == "/missing") return missing_list(state, query);
        return catalog_list(state, query, command == "/items");
    }
    if (command == "/ready") {
        if (!arg.empty()) return "Usage: /ready";
        if (!state.online) return "The room is offline. Try again after the client reconnects.";
        if (state.finished) return "Goal complete. Ready status cannot replace the goal.";
        if (state.outgoing.size() >= 128) return "The send queue is full. Try again in a moment.";
        const bool ready = !state.command_room->lobby_ready;
        state.outgoing.push_back({{"cmd", "StatusUpdate"}, {"status", ready ? status_ready : status_connected}});
        state.command_room->lobby_ready = ready;
        return ready ? "Readied up (queued for the room)." : "Unreadied (queued for the room).";
    }
    if (command == "/missions") return arg.empty() ? mission_list(state) : "Usage: /missions";
    if (command == "/hint_npcs" || command == "/hint_rex") return hint_npcs(state, arg);
    if (command == "/explain") return explain(state, arg, video_links);
    if (command == "/speedup") return speedup(state, lower(arg));
    if (command == "/shortcuts") return shortcuts(state, lower(arg));
    return jumpscare(state, lower(arg));
}
} // namespace ap
