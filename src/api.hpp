#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace ap {
using Json = nlohmann::json;
using Id = std::int64_t;
using Names = std::map<std::string, Id, std::less<>>;
inline constexpr Id max_id = (Id{1} << 53) - 1;
inline constexpr int status_connected = 5, status_ready = 10, status_goal = 30; // Archipelago ClientStatus values

// Check unsigned JSON before narrowing.
inline bool in_range(const Json& value, Id low, Id high) {
    if (value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(high)) return false;
    return value.is_number_integer() && value.get<Id>() >= low && value.get<Id>() <= high;
}

inline Json parse_json(std::string_view text) {
    std::size_t nodes = 0;
    return Json::parse(text, [&](int depth, Json::parse_event_t, Json&) {
        if (depth > 32 || ++nodes > 800000) throw std::runtime_error("JSON is nested too deeply or too large");
        return true;
    });
}

// The bytes of a file of at most limit bytes, or nothing if it does not exist. Throws if it cannot be read in full.
inline std::optional<std::string> read_file(const std::filesystem::path& path, std::size_t limit) {
    if (!std::filesystem::exists(path)) return std::nullopt;
    const auto size = std::filesystem::file_size(path);
    if (size > limit) throw std::runtime_error("The file exceeds its size limit");
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) || input.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("Cannot read the complete file");
    }
    return bytes;
}

struct Config {
    std::filesystem::path directory;
    std::string server; // ws:// or wss:// URL with an explicit port and path.
    std::string player, password;
    int command_key = 119; // F8; zero disables the binding.
    bool coin_log = false, hints_menu = true;

    std::filesystem::path runtime_directory() const { return directory / "ToyStory2AP"; }
};

struct Receipt {
    Id item, location;
    int player, flags;
    bool operator==(const Receipt& other) const {
        return item == other.item && location == other.location && player == other.player && flags == other.flags;
    }
};

// Room metadata for F8. Each connection builds its own, then publishes it and later updates under world_mutex.
struct CommandRoom {
    using Groups = std::map<std::string, std::vector<std::string>>;
    std::map<int, std::string> aliases, games;
    std::set<int> local_recipients; // The local slot and its item-link groups.
    std::map<Id, std::string> item_names, location_names;
    std::map<std::string, std::map<Id, std::string>> foreign_locations;
    Groups item_groups, location_groups;
    bool lobby_ready = false;

    std::string player_name(int slot) const {
        const auto alias = aliases.find(slot);
        return alias == aliases.end() ? "Player " + std::to_string(slot) : alias->second;
    }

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

struct NpcReward { std::string label; int player; bool progressive; };
struct NpcDialogue {
    int file = 0, hint_mode = 0;
    bool shop = false;
    int coins = 0;
    Id reward = 0;
    bool class_only = false;
    std::string prompt, star, subtitle;
    std::vector<std::pair<Id, std::string>> rows;
    std::vector<Id> scouts;
};

struct World {
    // ready: a validated slot with a bound profile. It stays set while the client reconnects; online does not.
    bool ready = false, online = false, finished = false, incoming_death = false;
    bool standalone = false; // A Standalone Randomizer room (storage key ts2_standalone = 1): the player owns every item.
    int team = -1, slot = -1;
    std::string seed;
    Json options = Json::object(), local = Json::object(); // Validated slot_data; journaled profile data.
    Json boxes = Json::object(); // The room's remembered boxes and level shortcuts. The room keeps them, not the profile.
    Names locations, items;
    std::map<std::string, int, std::less<>> inventory;
    // This slot's locations, those the room acknowledged, and those earned here that it has not acknowledged.
    std::set<Id> active_ids, checked_ids, pending_ids;
    std::vector<Receipt> receipts;
    std::shared_ptr<CommandRoom> command_room;
    std::vector<Json> outgoing;
    int current_file = 0; // Actual PC stage for /skipvideos, including individual boss stages.
    std::string tracker_tab; // For the room worker to publish; empty before the first AP scene.
    std::map<Id, int> npc_scouts;
    std::map<Id, NpcReward> npc_rewards;
    NpcDialogue npc_dialogue;

    int option(std::string_view name) const;
    int count(std::string_view item) const;
    Id active(std::string_view location) const; // The ID of a location that is active for this slot, else 0.
    bool checked(Id location) const { return checked_ids.count(location) || pending_ids.count(location); } // Acknowledged or pending.
    bool checked(std::string_view location) const;
    void check(std::string_view location);
    void check(Id location);
    void goal();
    bool scout(const std::vector<Id>& locations, int hint_mode);
};

// Shared by the game thread, the network worker and the command window. Hold world_mutex for every access.
extern World world;
extern std::mutex world_mutex;
// The F8 window shows a public URL after the message as a link.
void log(std::string_view message, std::string_view public_url = {});
inline bool refuse(std::string& reason, std::string message) {
    reason = std::move(message);
    return false;
}
inline void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
inline bool subset(const std::set<Id>& small, const std::set<Id>& large) {
    return std::includes(large.begin(), large.end(), small.begin(), small.end());
}
void run_network(const Config& config);
enum class ConnectionMode { off, keep_online, retry };
// Game thread, outside world_mutex. A new Start AP offer requires both world.online and world.ready.
void set_connection_mode(ConnectionMode mode);
// With world_mutex held. Revoke the current visit and preserve the profile's pending progress.
void suspend_connection();

struct Game {
    std::uintptr_t address(std::string_view name) const;
    template<class T> T& at(std::string_view name) const {
        return *reinterpret_cast<T*>(address(name));
    }
    // The PC level file: 1-15 are the stages, every third one a boss (3 is Slime Time, 6 Bombs Away).
    // 0 is the front end, 16 the map and save scene, -1 a demo or attract mode.
    int file() const;
    bool focused() const;
    bool back_button_is(bool down) const;
    std::string region;
    bool bad_ini = false;
};

bool initialize_game(Game& game, std::string& reason);
bool install_frames(Game& game, std::string& reason, unsigned wait_ms = 120000);
bool in_gameplay_frame();
inline std::string_view level_name(int file) {
    constexpr std::string_view names[] = {"", "Andy's House", "Andy's Neighborhood", "Slime Time", "Construction Yard",
        "Alleys and Gullies", "Bombs Away!", "Al's Toy Barn", "Al's Space Land", "Toy Barn Encounter", "Elevator Hop",
        "Al's Penthouse", "The Evil Emperor Zurg", "Airport Infiltration", "Tarmac Trouble", "Prospector Showdown"};
    return file > 0 && file < static_cast<int>(std::size(names)) ? names[file] : std::string_view{};
}
// Exit Level uses transition 5. The native fade starts as the timer crosses 46.
inline void exit_level(const Game& game) {
    game.at<std::int16_t>("Toy2::g_levelTransition") = 5;
    game.at<std::int16_t>("Toy2::g_levelTransitionTimer") = 46;
}

// Called before (after = false) and after each native update of an accessible level, for a ready world with bound saves.
// A family whose first call ran always gets its second, with a stopped World if those conditions ended.
void progress_frame(Game&, World&, bool after);
void collectibles_frame(Game&, World&, bool after);
void coins_frame(Game&, World&, bool after);
void moves_frame(Game&, World&, bool after);
void extras_frame(Game&, World&, bool after);
void souls_frame(Game&, World&, bool after);
void missions_frame(Game&, World&, bool after);

bool install_collectible_hooks(Game&, std::string& reason);
bool install_coin_hooks(Game&, std::string& reason);
void prepare_coin_hud();
bool install_extras(const Game&, std::string& reason);
void reset_extra_buttons();
}
