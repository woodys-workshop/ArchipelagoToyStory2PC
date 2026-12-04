#pragma once

#include "api.hpp"

namespace ap {
// Room metadata for F8. Each connection builds its own, then publishes it and later updates under world_mutex.
struct CommandRoom {
    using Groups = std::map<std::string, std::vector<std::string>>;
    std::map<int, std::string> aliases, games;
    std::set<int> local_recipients; // The local slot and its item-link groups.
    std::map<Id, std::string> item_names, location_names;
    std::map<std::string, std::map<Id, std::string>> foreign_locations;
    Groups item_groups, location_groups;
    bool lobby_ready = false;

    std::string location_name(int slot, Id id) const {
        if (id == -1) return "Cheat Console";
        if (id == -2) return "Server";
        auto origin = games.find(slot);
        if (origin == games.end()) return "AP #" + std::to_string(id);
        if (origin->second == "Toy Story 2") {
            if (auto it = location_names.find(id); it != location_names.end()) return it->second;
        } else if (auto pkg = foreign_locations.find(origin->second); pkg != foreign_locations.end()) {
            if (auto it = pkg->second.find(id); it != pkg->second.end()) return it->second;
        }
        return origin->second + " #" + std::to_string(id);
    }
};

// Configure only for an enabled client. Poll from menu, selector and gameplay frames outside world_mutex.
void configure_commands(const Config& config);
#ifdef _WIN32
void bind_command_key(int key);
void poll_commands() noexcept;
void close_commands() noexcept;
#else
inline void bind_command_key(int) {}
inline void poll_commands() noexcept {}
inline void close_commands() noexcept {}
#endif

// Abbreviations of the AP catalog's stage names, indexed by PC file: 3 is Slime Time and 6 Bombs Away.
inline constexpr const char* level_abbreviations[] = {
    "", "ah", "an", "st", "cy", "ag", "ba", "atb", "asl", "tbe", "eh", "ap", "zurg", "ai", "tt", "fs",
};

// The caller holds world_mutex and displays the reply after releasing it.
std::string client_command(World& state, std::string_view line, std::vector<std::string>& video_links);

// Mirror player-visible log lines here, including formatted AP PrintJSON messages.
void command_log(std::string_view message);
bool coinlog_enabled();
bool quick_loads_enabled(const World& state); // Native entry and results prompts; caller holds world_mutex.
int jump_scare_mode(const World& state); // 0: full, 1: quiet, 2: off; caller holds world_mutex.
}
