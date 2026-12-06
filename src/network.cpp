#include "api.hpp"
#include "commands.hpp"
#include "missions.hpp"
#include "overlay.hpp"
#include "save_binding.hpp"
#include "skip_videos.hpp"
#include "slot.hpp"
#include "state.hpp"
#include "text.hpp"
#include "websocket.hpp"

#include <bcrypt.h>
#include <wincrypt.h>
#include <condition_variable>
#include <deque>
#include <future>
#include <optional>
#include <thread>

namespace ap {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr char game[] = "Toy Story 2";
constexpr char checksum[] = "ffbebed443a7b80c54fe0d51df80d62ddb1b5ba6";
// SHA-256 of the two sorted name/ID dictionaries (compact UTF-8 JSON, no groups).
constexpr char catalog_hash[] = "6e6a38e0aef6fc23914fadc2dcbdb275a8ecd48e38009be1b8edbdd70b7c3f58";
constexpr int max_slots = 65535;

std::condition_variable connection_changed;
std::shared_ptr<net::ConnectionPermission> connection_permission;
bool retry_allowed;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string hex(const BYTE* data, size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (size_t i = 0; i < size; ++i) {
        result += digits[data[i] >> 4];
        result += digits[data[i] & 15];
    }
    return result;
}

std::string random_id() {
    BYTE bytes[16];
    require(BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0,
            "Unable to create an Archipelago client ID");
    return hex(bytes, sizeof(bytes));
}

Id number(const Json& value, Id low = -max_id, Id high = max_id) {
    require(in_range(value, low, high), "Expected an integer in the supported Archipelago range");
    return value.get<Id>();
}

Id decimal(std::string_view s) {
    Id result = 0;
    const auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), result);
    require(err == std::errc{} && end == s.data() + s.size(), "Expected a decimal ID");
    return result;
}

const std::string& text(const Json& value, size_t limit = 256) {
    const auto* s = value.get_ptr<const std::string*>();
    require(s && !s->empty() && s->size() <= limit &&
            std::none_of(s->begin(), s->end(), control_character),
            "Invalid text in Archipelago packet");
    return *s;
}

const Json& array(const Json& value, size_t limit) {
    require(value.is_array() && value.size() <= limit, "Invalid or oversized Archipelago array");
    return value;
}

bool contains(const std::set<Id>& superset, const std::set<Id>& subset) {
    return std::includes(superset.begin(), superset.end(), subset.begin(), subset.end());
}

Json set_value(const std::string& key, Json initial, const char* op, Json value, bool reply = false) {
    return {{"cmd", "Set"}, {"key", key}, {"default", std::move(initial)}, {"want_reply", reply},
            {"operations", Json::array({{{"operation", op}, {"value", std::move(value)}}})}};
}

std::set<Id> location_set(const Json& values) {
    std::set<Id> result;
    for (const auto& id : array(values, max_locations)) {
        require(result.insert(number(id, 1)).second, "Duplicate location in Archipelago packet");
    }
    return result;
}

void load_catalog(World& state, const Json& pkg) {
    const auto& items = pkg.at("item_name_to_id");
    const auto& locations = pkg.at("location_name_to_id");
    const auto encoded = Json{{"item_name_to_id", items}, {"location_name_to_id", locations}}.dump();
    BYTE digest[32];
    DWORD size = sizeof(digest);
    require(CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, reinterpret_cast<const BYTE*>(encoded.data()),
                                  static_cast<DWORD>(encoded.size()), digest, &size) && size == sizeof(digest) &&
            hex(digest, size) == catalog_hash, "Toy Story 2 item/location map differs from this client's catalog");
    state.items = items.get<Names>();
    state.locations = locations.get<Names>();
}

void save(const Config& config, const World& state) {
    std::string reason;
    if (!persist_profile(config, state, reason)) throw std::runtime_error("Cannot save AP progress: " + reason);
}

// Only the network worker writes the journal. It sends checks, goal and room storage from the last saved progress.
void checkpoint(const Config& config) {
    World copy;
    {
        std::lock_guard lock(world_mutex);
        if (world.slot < 0) return;
        const auto& saved = committed_progress();
        if (saved.local == world.local && saved.pending == world.pending_ids && saved.checked == world.checked_ids &&
            saved.items.size() == world.receipts.size() && saved.goal == world.finished) return;
        copy = world;
    }
    save(config, copy);
}

// Login: RoomInfo, GetDataPackage, DataPackage, Connect, Connected, SetNotify and Get, Retrieved (SetReply for a new marker), activate().
struct Room {
    const Config& config;
    net::WebSocket& socket;
    const std::string& client_id;
    World staged;
    std::shared_ptr<CommandRoom> command_room = std::make_shared<CommandRoom>();
    std::map<int, std::string>& players = command_room->aliases;
    std::map<int, std::string>& games = command_room->games;
    bool needs_password = false, catalog = false, live = false;
    std::optional<size_t> sync_size; // While the ordered Get is outstanding, a nonzero minimum still needs a full replay.
    std::optional<size_t> bundled_history; // Historical prefix in the index-zero packet bundled with Connected.
    std::set<Id> checked_on_connect;
    // marker: the random ID that the first PC client of this slot stored in the room. It identifies the room instance.
    std::string marker_key, coins_key, shortcuts_key, rex_hints_key, status_key, marker;
    std::string feed_key;
    std::set<std::string> requested_games;
    std::map<std::string, std::map<Id, std::string>> foreign_items;
    std::set<Id> requested_scouts;
    std::map<Id, Receipt> waiting_scouts;
    struct PrintMessage {
        struct Name { size_t offset, length; Id id; int player; bool item; };
        struct Sent { Id item; int recipient, flags; std::uint64_t revision; };
        std::string line;
        std::vector<Name> names;
        std::optional<Sent> sent;
        Clock::time_point deadline = Clock::now() + 5s;
    };
    std::deque<PrintMessage> waiting_messages;
    size_t foreign_names = 0;
    Json remote_coins = Json::object();
    Json rex_hints = Json::object();
    int login_feed = -1, sent_feed = -1;
    std::optional<std::uint64_t> feed_query; // Menu revision at the outstanding Get.
    int remote_shortcuts = 0;
    bool remote_goal = false, storage_read = false;
    double own_death = 0; // The room echoes this client's DeathLink.
    unsigned deaths = 0;
    std::map<Id, Clock::time_point> check_ack_due;
    std::map<std::string, Clock::time_point> coin_retry, rex_retry;
    int sent_shortcuts = 0;
    Clock::time_point goal_retry{}, shortcut_retry{};
    Clock::time_point heartbeat{}, reply_due{};
    std::string heartbeat_id, sent_tab;

    void send(Json packet) { socket.send(Json::array({std::move(packet)}).dump()); }

    void room_info(const Json& p) {
        require(staged.seed.empty(), "Unexpected second RoomInfo");
        const auto& advertised = array(p.at("games"), max_slots);
        require(std::find(advertised.begin(), advertised.end(), game) != advertised.end(),
                "This room contains no Toy Story 2 slot");
        require(p.at("datapackage_checksums").at(game) == checksum,
                "Room does not advertise the Toy Story 2 catalog this client supports");
        staged.seed = text(p.at("seed_name"));
        {
            std::lock_guard lock(world_mutex);
            require(world.slot < 0 || staged.seed == world.seed, "Room seed changed; restart with its own profile");
        }
        needs_password = p.at("password").get<bool>();
        require(!needs_password || !config.password.empty(), "Room requires a password in ToyStory2AP.ini");
        send({{"cmd", "GetDataPackage"}, {"games", {game}}});
    }

    void read_players(const Json& list) {
        std::map<int, std::string> aliases;
        for (const auto& player : array(list, max_slots)) {
            const auto team = number(player.at("team"), 0, max_slots);
            const int slot = static_cast<int>(number(player.at("slot"), 1, max_slots));
            if (team != staged.team) continue;
            const auto& name = text(player.at("name"));
            require(slot != staged.slot || name == config.player, "Room team/slot does not belong to configured player");
            require(aliases.emplace(slot, text(player.at("alias"))).second, "Duplicate player in team");
        }
        require(aliases.count(staged.slot), "Configured player not present in Connected.players");
        std::lock_guard lock(world_mutex);
        players = std::move(aliases);
    }

    bool own_slot(const Json& slots) const {
        const auto& mine = slots.at(std::to_string(staged.slot));
        return mine.at("game") == game && mine.at("name") == config.player && number(mine.at("type")) == 1;
    }

    void connected(const Json& p) {
        require(catalog && staged.slot < 0, "Unexpected Connected packet");
        staged.team = static_cast<int>(number(p.at("team"), 0, max_slots));
        staged.slot = static_cast<int>(number(p.at("slot"), 1, max_slots));
        read_players(p.at("players"));
        const auto& slots = p.at("slot_info");
        require(own_slot(slots), "Connected game, slot type or player does not match the configured Toy Story 2 slot");
        command_room->local_recipients.insert(staged.slot);
        for (const auto& [id, s] : slots.items()) {
            const Id slot = decimal(id);
            require(slot > 0 && slot <= max_slots && games.emplace(static_cast<int>(slot), text(s.at("game"))).second,
                    "Invalid slot ID");
            if (auto members = s.find("group_members"); members != s.end()) {
                const auto& group = array(*members, max_slots);
                if (std::find(group.begin(), group.end(), staged.slot) != group.end())
                    command_room->local_recipients.insert(static_cast<int>(slot));
            }
        }
        staged.options = p.at("slot_data");
        staged.active_ids = location_set(p.at("missing_locations"));
        staged.checked_ids = location_set(p.at("checked_locations"));
        checked_on_connect = staged.checked_ids;
        for (Id id : staged.checked_ids) require(staged.active_ids.insert(id).second, "Location is both checked and missing");
        std::string reason;
        if (!validate_slot(staged, reason)) throw std::runtime_error("Unsupported slot: " + reason);
        const std::string player = std::to_string(staged.team) + "_" + std::to_string(staged.slot);
        const auto suffix = player + "_" + staged.seed;
        marker_key = "ts2_pc_room_" + suffix;
        status_key = "_read_client_status_" + player;
        std::vector<std::string> keys{marker_key, status_key};
        if (staged.option("coin_wallet") || (staged.option("coinsanity") && staged.option("coinsanity_checks_bundle_size") != 1)) {
            coins_key = "ts2_coins_" + suffix;
            keys.push_back(coins_key);
        }
        if (staged.option("remembered_shortcuts")) {
            shortcuts_key = "ts2_shortcuts_" + suffix;
            keys.push_back(shortcuts_key);
        }
        if (staged.option("rexsanity") == 2) {
            rex_hints_key = "ts2_rex_hints_" + player;
            keys.push_back(rex_hints_key);
        }
        Json notify{{"cmd", "SetNotify"}, {"keys", keys}};
        feed_key = "ts2_item_feed_" + suffix;
        keys.push_back(feed_key); // Without a subscription, only our own feed writes can trigger a SetReply here.
        keys.push_back("_read_item_name_groups_Toy Story 2");
        keys.push_back("_read_location_name_groups_Toy Story 2");
        socket.send(Json::array({std::move(notify), {{"cmd", "Get"}, {"keys", keys}}}).dump());
    }

    void foreign_package(const std::string& name, const Json& package) {
        require(requested_games.erase(name), "Unrequested game data package");
        const auto& items = package.at("item_name_to_id");
        const auto& locs = package.at("location_name_to_id");
        require(items.is_object() && locs.is_object(), "Invalid game data package");
        auto read_names = [&](auto& out, const Json& names) {
            foreign_names += names.size();
            for (const auto& [label, id] : names.items()) {
                const auto value = number(id);
                if (!label.empty() && label.size() <= 512) out.emplace(value, label);
            }
        };
        auto& item_lookup = foreign_items[name];
        if (items.size() <= 131072 && locs.size() <= 131072 && items.size() + locs.size() <= 400000 - foreign_names) {
            read_names(item_lookup, items);
            std::map<Id, std::string> locations;
            read_names(locations, locs);
            std::lock_guard lock(world_mutex);
            command_room->foreign_locations[name] = std::move(locations);
        } else log("Name cache limit reached for " + name + "; displaying numeric IDs.");
        for (auto i = waiting_scouts.begin(); i != waiting_scouts.end();) {
            if (games.at(i->second.player) == name) {
                offer(i->second);
                i = waiting_scouts.erase(i);
            } else ++i;
        }
        if (!requested_games.empty()) send({{"cmd", "GetDataPackage"}, {"games", {*requested_games.begin()}}});
        flush_messages();
    }

    void data_package(const Json& p) {
        const auto& packages = p.at("data").at("games");
        require(!staged.seed.empty() && packages.is_object() && packages.size() == 1, "Unexpected DataPackage");
        if (catalog) return foreign_package(packages.begin().key(), *packages.begin());
        load_catalog(staged, packages.at(game));
        for (const auto& [name, id] : staged.items) command_room->item_names.emplace(id, name);
        for (const auto& [name, id] : staged.locations) command_room->location_names.emplace(id, name);
        catalog = true;
        send({{"cmd", "Connect"}, {"name", config.player}, {"game", game}, {"uuid", client_id},
              {"password", needs_password ? Json(config.password) : Json(nullptr)}, {"items_handling", 7},
              {"tags", {"AP"}}, {"slot_data", true}, {"version", {{"class", "Version"}, {"major", 0}, {"minor", 6}, {"build", 8}}}});
    }

    void request_sync(size_t size) {
        if (!sync_size) socket.send(Json::array({{{"cmd", "Sync"}}, {{"cmd", "Get"}, {"keys", {marker_key}}, {"pc_sync", true}}}).dump());
        sync_size = std::max(sync_size.value_or(0), size);
    }

    void apply_items(World& target, size_t index, const std::vector<Receipt>& batch) {
        std::string reason;
        const auto result = receive_items(target, index, batch, reason);
        if (result == ReceiptResult::invalid) throw std::runtime_error("Invalid item history: " + reason);
        if (result == ReceiptResult::gap || (index != 0 && sync_size.value_or(0))) {
            if (!sync_size) log("Item history has a gap; requested a full Sync.");
            request_sync(index + batch.size());
        } else if (index == 0 && sync_size && batch.size() >= *sync_size) *sync_size = 0;
    }

    void received_items(const Json& p) {
        require(staged.slot > 0, "ReceivedItems before Connected");
        size_t index = static_cast<size_t>(number(p.at("index"), 0, max_history));
        const auto& values = array(p.at("items"), max_history - index);
        std::vector<Receipt> batch;
        batch.reserve(values.size());
        for (const auto& value : values) {
            Receipt r{number(value.at("item")), number(value.at("location")), static_cast<int>(number(value.at("player"), 0, max_slots)),
                      static_cast<int>(number(value.at("flags"), 0, 7))};
            require(!r.player || games.count(r.player), "Unknown source slot in ReceivedItems");
            batch.push_back(r);
        }
        if (!live) return apply_items(staged, index, batch);

        World next;
        std::uint64_t revision;
        {
            std::lock_guard lock(world_mutex);
            revision = item_feed_revision();
            next = world;
        }
        const auto previous = next.receipts.size();
        apply_items(next, index, batch);
        if (next.receipts.size() == previous || sync_size.value_or(0)) return;
        for (size_t i = previous; i < next.receipts.size(); ++i) {
            if (next.receipts[i].location > 0) request_names(next.receipts[i].player);
        }
        save(config, next); // Publish only the receipts; game frames can change local progress during the write.
        std::lock_guard lock(world_mutex);
        world.inventory = std::move(next.inventory);
        world.receipts = std::move(next.receipts);
        if (!world.online || revision != item_feed_revision()) return;
        for (size_t i = previous; i < world.receipts.size(); ++i) {
            const auto& item = world.receipts[i];
            const HudLine line{{"Got "}, {display_name(true, staged.slot, item.item), item_color(item.flags)},
                               {" from "}, {player_name(item.player), HudColor::cyan}};
            if (!queue_overlay(world, OverlayCategory::received, line)) break;
        }
    }

    void acknowledge(World& target, const std::set<Id>& checked) {
        for (Id id : checked) {
            target.checked_ids.insert(id);
            target.pending_ids.erase(id);
            check_ack_due.erase(id);
        }
    }

    void room_update(const Json& p) {
        require(staged.slot > 0, "RoomUpdate before Connected");
        require((!p.contains("seed_name") || p.at("seed_name") == staged.seed) &&
                (!p.contains("team") || number(p.at("team")) == staged.team) &&
                (!p.contains("slot") || number(p.at("slot")) == staged.slot) &&
                (!p.contains("slot_data") || p.at("slot_data").dump() == staged.options.dump()) &&
                (!p.contains("datapackage_checksums") || p.at("datapackage_checksums").at(game) == checksum),
                "Room identity or settings changed during play");
        require(!p.contains("slot_info") || own_slot(p.at("slot_info")), "RoomUpdate changed the authenticated player or game");
        require(!p.contains("missing_locations"), "Unexpected replacement of the slot's active location list");
        if (p.contains("players")) read_players(p.at("players"));
        if (p.contains("checked_locations")) {
            const auto checked = location_set(p.at("checked_locations"));
            require(contains(staged.active_ids, checked), "Server acknowledged an inactive location");
            if (!live) acknowledge(staged, checked);
            else {
                std::lock_guard lock(world_mutex);
                acknowledge(world, checked);
            }
        }
    }

    void observe_feed(World& target, int mode, bool queried_choice) const {
        auto& local = target.local;
        if (local.contains("pending_feed_mode") && !local.contains("pending_feed_base")) {
            // A legacy pending choice may have been sent against the last journaled room value.
            const auto previous = local.value("feed_mode", Json());
            local["pending_feed_base"] = in_range(previous, 0, 3) ? previous.get<int>() : -1;
        }
        if (mode < 0) return;
        local["feed_mode"] = mode;
        const auto base = local.find("pending_feed_base");
        if (base == local.end() || (base->is_null() && !queried_choice)) return;
        // A third value supersedes a possibly delivered write. An unsent choice still belongs to the player.
        if (local.at("pending_feed_mode") == mode || (!base->is_null() && *base != mode)) {
            local.erase("pending_feed_mode");
            local.erase(base);
        }
    }

    void feed_reply(const Json& value, bool retrieved) {
        const int mode = in_range(value, 0, 3) ? value.get<int>() : -1;
        World snapshot;
        {
            std::lock_guard lock(world_mutex);
            if (!live || !world.online) return;
            if (retrieved) {
                if (std::exchange(feed_query, std::nullopt) != item_feed_revision()) return;
            } else {
                if (sent_feed < 0 || mode != sent_feed) return;
                sent_feed = -1;
            }
            const int previous = feed_mode(world);
            observe_feed(world, mode, retrieved);
            if (previous != feed_mode(world)) reset_item_feed();
            if (retrieved) {
                sent_feed = world.local.value("pending_feed_mode", -1);
                if (sent_feed >= 0) world.local["pending_feed_base"] = mode;
            }
            snapshot = world;
        }
        // Commit the observed baseline before Set, and retire an acknowledged intent before handling another packet.
        save(config, snapshot);
        if (sent_feed >= 0) send(set_value(feed_key, 3, "replace", sent_feed, true));
    }

    void merge_storage(World& target) const {
        if (!coins_key.empty()) target.local["coins"].update(remote_coins);
        if (!shortcuts_key.empty()) {
            auto& mask = target.local["shortcuts"];
            mask = (mask.is_null() ? 0 : number(mask, 0, all_shortcuts)) | remote_shortcuts;
        }
        if (!rex_hints.empty()) target.local["rex_hints"].update(rex_hints);
        if (!live) observe_feed(target, login_feed, false);
        target.finished |= remote_goal;
    }

    void read_command_groups(const Json& value, const Names& catalog, CommandRoom::Groups& dest) {
        if (!value.is_object() || value.size() > 64) return;
        CommandRoom::Groups groups;
        size_t total = 0;
        for (const auto& [name, members] : value.items()) {
            total += members.size();
            if (name.empty() || name.size() > 256 || std::any_of(name.begin(), name.end(), control_character) ||
                !members.is_array() || members.size() > catalog.size() || total > catalog.size() * 4) return;
            auto& group = groups[name];
            for (const auto& member : members) {
                const auto* label = member.get_ptr<const std::string*>();
                if (!label || !catalog.count(*label)) return;
                group.push_back(*label);
            }
        }
        dest = std::move(groups);
    }

    void stored_value(const std::string& key, const Json& value) {
        if (key == "_read_item_name_groups_Toy Story 2") {
            if (!live) read_command_groups(value, staged.items, command_room->item_groups);
        } else if (key == "_read_location_name_groups_Toy Story 2") {
            if (!live) read_command_groups(value, staged.locations, command_room->location_groups);
        } else if (key == marker_key) {
            if (value.is_null() && marker.empty()) return;
            const auto& id = text(value, 32);
            require(id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos, "Invalid AP room identity marker");
            require(marker.empty() || marker == id, "AP room identity marker changed");
            marker = id;
        } else if (!coins_key.empty() && key == coins_key) {
            if (value.is_null()) return;
            require(valid_coin_wallet(value), "Invalid Toy Story 2 room wallet");
            remote_coins.update(value);
        } else if (!shortcuts_key.empty() && key == shortcuts_key) {
            remote_shortcuts |= value.is_null() ? 0 : static_cast<int>(number(value, 0, all_shortcuts));
        } else if (!rex_hints_key.empty() && key == rex_hints_key && value.is_object()) {
            // Universal Tracker treats a level key as revealed. The generated slot supplies its spot.
            for (const auto& [level, spot] : staged.options.at("rex_spots").items()) {
                if (value.contains(level)) rex_hints[level] = spot;
            }
        } else if (!live && key == feed_key) {
            login_feed = in_range(value, 0, 3) ? value.get<int>() : -1;
        } else if (key == status_key) {
            remote_goal |= !value.is_null() && number(value, 0, status_goal) == status_goal;
            if (!live) command_room->lobby_ready = value == status_ready;
        }
    }

    void storage(const Json& p, bool retrieved) {
        require(staged.slot > 0, "Storage reply before Connected");
        if (!retrieved) {
            const auto& key = text(p.at("key"), 512);
            if (key == feed_key) return feed_reply(p.at("value"), false);
            stored_value(key, p.at("value"));
        } else {
            const auto& keys = p.at("keys");
            require(keys.is_object() && keys.size() <= 64, "Invalid Retrieved keys");
            if (p.contains("pc_feed")) {
                if (feed_query && p.at("pc_feed") == *feed_query) feed_reply(keys.at(feed_key), true);
                return;
            }
            if (p.contains("pc_sync")) {
                require(sync_size && p.at("pc_sync") == true, "Unexpected item Sync reply");
                stored_value(marker_key, keys.at(marker_key));
                require(*sync_size == 0, "Room lost indexed item history during Sync");
                sync_size.reset();
                return;
            }
            if (p.contains("pc_heartbeat")) {
                require(keys.contains(marker_key) && keys.at(marker_key) == marker, "Room identity marker changed during play");
                if (p.at("pc_heartbeat") == heartbeat_id) reply_due = {};
            } else if (!storage_read) {
                for (const auto* key : {&marker_key, &status_key, &coins_key, &shortcuts_key, &rex_hints_key}) {
                    require(key->empty() || keys.contains(*key), "Incomplete AP room storage response");
                }
                storage_read = true;
                // Stock omits ReceivedItems for an empty Sync. The ordered Get distinguishes empty from not yet received.
                if (!bundled_history && !sync_size) request_sync(staged.receipts.size());
            }
            for (const auto& [key, value] : keys.items()) stored_value(key, value);
            if (storage_read && marker.empty()) {
                {
                    std::lock_guard lock(world_mutex);
                    require(world.slot < 0, "Room identity marker disappeared; refusing to resend progress");
                }
                // AP's default operation is atomic even when two clients create the marker together.
                send(set_value(marker_key, random_id(), "default", nullptr, true));
            }
        }
        if (live) {
            std::lock_guard lock(world_mutex);
            if (world.online) merge_storage(world);
        }
    }

    void activate(net::ConnectionPermission& permission) {
        permission.check();
        World next;
        {
            std::lock_guard lock(world_mutex);
            next = world;
        }
        if (next.slot < 0) {
            std::string reason;
            next = staged;
            next.command_room = command_room;
            next.local["room_id"] = marker;
            size_t played = bundled_history.value_or(0);
            for (size_t i = played; i < next.receipts.size(); ++i) {
                // A receipt from an already checked location in our slot also dates every earlier index.
                const auto& item = next.receipts[i];
                if (item.player == next.slot && checked_on_connect.count(item.location)) played = i + 1;
            }
            if (!initialize_profile(config, next, played, reason)) throw std::runtime_error("Cannot open AP profile: " + reason);
            try {
                permission.check();
                merge_storage(next);
                save(config, next);
                if (!prepare_save_binding(profile_directory(config, next), reason)) throw std::runtime_error("Cannot bind AP saves: " + reason);
                std::lock_guard lock(world_mutex);
                permission.check();
                world = std::move(next);
                world.ready = world.online = true;
            } catch (...) {
                close_profile();
                throw;
            }
        } else {
            require(next.local.at("room_id") == marker, "Room identity marker changed; pending checks belong to the previous room");
            require(next.seed == staged.seed && next.team == staged.team && next.slot == staged.slot &&
                    next.options.dump() == staged.options.dump() && next.active_ids == staged.active_ids, "Room, profile or generated slot changed on reconnect");
            require(contains(staged.checked_ids, next.checked_ids) && staged.receipts.size() >= next.receipts.size() &&
                    std::equal(next.receipts.begin(), next.receipts.end(), staged.receipts.begin()),
                    "Server lost acknowledged checks or item history; refusing to replay progress");
            acknowledge(next, staged.checked_ids);
            next.receipts = staged.receipts;
            next.inventory = staged.inventory;
            merge_storage(next);
            save(config, next);
            // Keep the existing profile consistent with its journal even if this visit was canceled during the write.
            std::lock_guard lock(world_mutex);
            acknowledge(world, staged.checked_ids);
            world.receipts = std::move(next.receipts);
            world.inventory = std::move(next.inventory);
            const int previous = feed_mode(world);
            merge_storage(world);
            if (feed_mode(world) != previous) reset_item_feed();
            permission.check();
            world.command_room = command_room;
            world.online = true;
        }
        checked_on_connect.clear();
        live = true;
        for (const auto& item : staged.receipts) if (item.location > 0) request_names(item.player);
        heartbeat = Clock::now() + 10s;
        if (staged.option("death_link")) send({{"cmd", "ConnectUpdate"}, {"tags", {"AP", "DeathLink"}}});
        permission.check();
        log("Connected to seed " + staged.seed + ", team " + std::to_string(staged.team) + ", slot " + std::to_string(staged.slot) + " (" + config.player + ")");
        permission.check();
        skip_videos::refresh();
    }

    void bounced(const Json& p) {
        if (!live || !staged.option("death_link") || !p.contains("tags")) return;
        try {
            const auto& tags = array(p.at("tags"), 64);
            if (std::find(tags.begin(), tags.end(), "DeathLink") == tags.end()) return;
            const auto& data = p.at("data");
            const auto& source = text(data.at("source"));
            if (!data.at("time").is_number() || data.at("time").get<double>() == own_death) return;
            if (deaths < 256) ++deaths;
            const auto cause = data.value("cause", Json());
            const auto reason = cause.is_string() ? cause.get<std::string>().substr(0, 2048) : std::string();
            log("DeathLink from " + source + (reason.empty() ? "" : ": " + reason));
        } catch (const std::exception&) {
            // Another client wrote this event and the room forwards it unchecked. An unusable one is ignored.
        }
    }

    std::string display_name(bool item, int player, Id id) const {
        if (!item) return command_room->location_name(player, id);
        const auto origin = games.find(player);
        if (origin != games.end() && origin->second == game) {
            const auto& names = command_room->item_names;
            if (auto found = names.find(id); found != names.end()) return found->second;
        }
        if (id == -1) return "Nothing";
        if (origin != games.end()) {
            if (auto pkg = foreign_items.find(origin->second); pkg != foreign_items.end()) {
                if (auto found = pkg->second.find(id); found != pkg->second.end()) return found->second;
            }
        }
        return (origin == games.end() ? std::string("AP") : origin->second) + " #" + std::to_string(id);
    }

    bool needs_names(int player) const {
        auto it = games.find(player);
        return it != games.end() && it->second != game && !foreign_items.count(it->second);
    }

    bool request_names(int player) {
        if (!needs_names(player)) return false;
        const auto& name = games.at(player);
        // One request in flight: replies to checks and the heartbeat must not wait behind every package.
        if (requested_games.insert(name).second && requested_games.size() == 1) send({{"cmd", "GetDataPackage"}, {"games", {name}}});
        return true;
    }

    void emit_message() {
        auto message = std::move(waiting_messages.front());
        waiting_messages.pop_front();
        auto& line = message.line;
        for (auto i = message.names.rbegin(); i != message.names.rend(); ++i) {
            line.replace(i->offset, i->length, display_name(i->item, i->player, i->id));
        }
        if (!line.empty()) log(line);
        if (const auto& sent = message.sent) {
            const HudLine spans{{"Sent "}, {display_name(true, sent->recipient, sent->item), item_color(sent->flags)},
                                {" to "}, {player_name(sent->recipient), HudColor::cyan}};
            std::lock_guard lock(world_mutex);
            if (world.online && sent->revision == item_feed_revision()) queue_overlay(world, OverlayCategory::sent, spans);
        }
    }

    void flush_messages(const net::ConnectionPermission* closing = nullptr) {
        while (!waiting_messages.empty()) {
            auto& message = waiting_messages.front();
            if (message.sent) {
                std::lock_guard lock(world_mutex);
                if (!(feed_mode(world) & 1) || message.sent->revision != item_feed_revision()) message.sent.reset();
            }
            if (closing) closing->check();
            else if (Clock::now() < message.deadline) {
                if (message.sent && needs_names(message.sent->recipient)) {
                    // Recheck the feed before starting a HUD-only request that waited behind another catalog.
                    if (requested_games.empty()) request_names(message.sent->recipient);
                    break;
                }
                if (std::any_of(message.names.begin(), message.names.end(), [this](const auto& name) { return needs_names(name.player); })) break;
            }
            emit_message();
        }
    }

    void queue_message(PrintMessage message) {
        if (waiting_messages.size() == 128) emit_message();
        waiting_messages.push_back(std::move(message));
        // Keep the received line even if writing its catalogue request closes the socket.
        auto& queued = waiting_messages.back();
        for (const auto& name : queued.names) request_names(name.player);
        if (queued.line.size() + queued.names.capacity() * sizeof(PrintMessage::Name) > 8192) {
            std::vector<PrintMessage::Name>{}.swap(queued.names);
        }
        flush_messages();
    }

    std::string player_name(int id) const {
        auto player = players.find(id);
        return player == players.end() ? (id ? "Player " + std::to_string(id) : "Server") : player->second;
    }

    void print(const Json& p) {
        PrintMessage message;
        auto& line = message.line;
        const auto message_type = p.value("type", std::string{});
        const bool item_send = live && message_type == "ItemSend";
        const bool personal_send = item_send && p.at("item").at("player") == staged.slot;
        const bool resolve_names = item_send || (live && message_type == "Hint");
        if (personal_send) {
            int recipient = static_cast<int>(number(p.at("receiving"), 0, max_slots));
            if (!command_room->local_recipients.count(recipient)) {
                const auto& item = p.at("item");
                std::lock_guard lock(world_mutex);
                message.sent = {number(item.at("item")), recipient, static_cast<int>(number(item.at("flags"), 0, 7)), item_feed_revision()};
            }
        }
        for (const auto& part : array(p.at("data"), 1024)) {
            const auto& s = part.at("text").get_ref<const std::string&>();
            const auto type = part.value("type", std::string{});
            if (type == "player_id") {
                Id id = decimal(s);
                require(id >= 0 && id <= max_slots, "Invalid player in room message");
                line += player_name(static_cast<int>(id));
            } else if (type == "item_id" || type == "location_id") {
                int player = static_cast<int>(number(part.at("player"), 0, max_slots));
                const bool item = type == "item_id";
                const auto id = decimal(s);
                const auto offset = line.size();
                line += display_name(item, player, id);
                if (resolve_names && needs_names(player)) {
                    message.names.push_back({offset, line.size() - offset, id, player, item});
                }
            } else {
                line += s.substr(0, 4096);
            }
            if (line.size() >= 4096) break;
        }
        queue_message(std::move(message));
    }

    void offer(const Receipt& item) const {
        const auto& location = command_room->location_names.at(item.location);
        auto pos = location.find(" - Hamm's Shop - Slot ");
        const bool shop = pos != location.npos;
        const bool reveal = reveal_npc_item(staged, location);
        std::string label = "filler item";
        if (reveal) label = display_name(true, item.player, item.item);
        else if (item.flags & 5) label = "progressive item";
        else if (item.flags & 2) label = "useful item";
        std::string offer = location;
        if (shop) {
            const auto number = decimal(location.substr(location.rfind(' ') + 1));
            const int price = staged.options.at("hamm_shop_prices").at(location.substr(0, pos)).at(static_cast<size_t>(number - 1));
            offer = "Hamm slot " + std::to_string(number) + " (" + std::to_string(price) + " coins)";
        }
        offer += ": " + label + " for " + player_name(item.player);
        log(offer);
        std::lock_guard lock(world_mutex);
        world.npc_rewards[item.location] = {std::move(label), item.player, shop && (item.flags & 5) != 0};
    }

    void scout_info(const Json& p) {
        require(live, "LocationInfo before slot validation");
        std::vector<Receipt> scouts;
        for (const auto& item : array(p.at("locations"), max_locations)) {
            const auto loc = number(item.at("location"));
            const auto id = number(item.at("item"));
            const auto slot = static_cast<int>(number(item.at("player"), 1, max_slots));
            const auto flags = static_cast<int>(number(item.at("flags"), 0, 7));
            require(staged.active_ids.count(loc) && games.count(slot), "Invalid LocationInfo slot or location");
            scouts.push_back({id, loc, slot, flags});
        }
        for (const auto& item : scouts) {
            if (!requested_scouts.erase(item.location)) continue;
            const bool reveal = reveal_npc_item(staged, command_room->location_names.at(item.location));
            if (reveal && request_names(item.player)) waiting_scouts[item.location] = item;
            else offer(item);
        }
    }

    void packet(const Json& p) {
        const auto& cmd = text(p.at("cmd"), 64);
        if (cmd == "RoomInfo") room_info(p);
        else if (cmd == "Connected") connected(p);
        else if (cmd == "DataPackage") data_package(p);
        else if (cmd == "ReceivedItems") received_items(p);
        else if (cmd == "RoomUpdate") room_update(p);
        else if (cmd == "Retrieved" || cmd == "SetReply") storage(p, cmd == "Retrieved");
        else if (cmd == "Bounced") bounced(p);
        else if (cmd == "PrintJSON") print(p);
        else if (cmd == "LocationInfo") scout_info(p);
        else if (cmd == "InvalidPacket") {
            if (p.value("original_cmd", Json()) != "Say") throw std::runtime_error("AP rejected a command: " + text(p.at("text"), 2048));
            // The room accepts chat only if Python calls it printable, which excludes a nonbreaking space.
            log("The room rejected your chat message: it accepts printable characters only.");
        }
        else if (cmd == "ConnectionRefused") {
            std::string reason = "AP connection refused";
            if (p.contains("errors")) for (const auto& error : array(p.at("errors"), 32)) reason += ": " + text(error);
            throw std::runtime_error(reason);
        }
    }

    void outbound(Json p) {
        const auto& cmd = p.at("cmd");
        if (cmd == "LocationScouts") {
            for (Id id : p.at("locations")) requested_scouts.insert(id);
        } else if (cmd == "DeathLink") {
            if (!staged.option("death_link")) return;
            double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            own_death = now;
            p = {{"cmd", "Bounce"}, {"tags", {"DeathLink"}},
                 {"data", {{"time", now}, {"source", config.player}, {"cause", "Buzz Lightyear has fallen!"}}}};
        }
        send(std::move(p));
    }

    void tick() {
        auto now = Clock::now();
        flush_messages();
        if (!live) return;
        if (reply_due != Clock::time_point{} && now >= reply_due) throw net::TransportError("Room stopped answering heartbeat");
        if (now >= heartbeat) {
            heartbeat_id = random_id();
            send({{"cmd", "Get"}, {"keys", {marker_key, status_key}}, {"pc_heartbeat", heartbeat_id}});
            heartbeat = now + 10s;
            reply_due = now + 8s;
        }
        if (sync_size) return;
        const auto& saved = committed_progress();
        std::vector<Id> checks;
        for (Id id : saved.pending) {
            const auto sent = check_ack_due.find(id);
            if (sent == check_ack_due.end()) {
                checks.push_back(id);
            } else if (now >= sent->second) {
                // The server may omit acknowledgements for known IDs. Reconcile against Connected before resending.
                throw net::TransportError("No check acknowledgement; refreshing the room's checked list");
            }
        }
        if (!checks.empty()) {
            send({{"cmd", "LocationChecks"}, {"locations", checks}});
            const auto due = Clock::now() + 15s;
            for (Id id : checks) check_ack_due.emplace(id, due);
        }
        if (saved.goal && !remote_goal && now >= goal_retry) {
            send({{"cmd", "StatusUpdate"}, {"status", status_goal}});
            goal_retry = Clock::now() + 5s;
        }
        const auto& local = saved.local;
        if (!coins_key.empty() && local.contains("coins")) {
            Json updates = Json::object();
            for (const auto& [key, value] : local.at("coins").items()) {
                if (remote_coins.contains(key)) continue;
                auto& next_send = coin_retry[key];
                if (now >= next_send) {
                    updates[key] = value;
                    next_send = now + 5s;
                }
            }
            if (!updates.empty()) send(set_value(coins_key, Json::object(), "update", std::move(updates)));
        }
        if (!shortcuts_key.empty()) {
            const int mask = local.value("shortcuts", 0);
            const int missing = mask & ~remote_shortcuts;
            if (missing && ((missing & ~sent_shortcuts) || now >= shortcut_retry)) {
                send(set_value(shortcuts_key, 0, "or", mask));
                sent_shortcuts = mask;
                shortcut_retry = Clock::now() + 5s;
            }
        }
        if (!rex_hints_key.empty() && local.contains("rex_hints")) {
            Json updates = Json::object();
            for (const auto& [level, spot] : staged.options.at("rex_spots").items()) {
                if (!local.at("rex_hints").contains(level) || rex_hints.contains(level)) continue;
                auto& next_send = rex_retry[level];
                if (now >= next_send) {
                    updates[level] = spot;
                    next_send = now + 5s;
                }
            }
            if (!updates.empty()) send(set_value(rex_hints_key, Json::object(), "update", std::move(updates)));
        }
        std::vector<Json> queued;
        {
            std::lock_guard lock(world_mutex);
            if (!world.online) return;
            if (deaths && !world.incoming_death) {
                world.incoming_death = true;
                --deaths;
            }
            // Keep in-flight packets in the bounded queue so later scouts can coalesce with them.
            queued = world.outgoing;
            if (world.tracker_tab != sent_tab) {
                sent_tab = world.tracker_tab;
                queued.push_back(set_value("ts2_current_level_" + std::to_string(staged.slot), "", "replace", sent_tab));
            }
            const int mode = local.value("pending_feed_mode", -1);
            if (mode >= 0 && !feed_query && sent_feed < 0 && world.local.value("pending_feed_mode", -1) == mode) {
                feed_query = item_feed_revision();
                queued.push_back({{"cmd", "Get"}, {"keys", {feed_key}}, {"pc_feed", *feed_query}});
            }
        }
        for (const auto& packet : queued) {
            outbound(packet);
            std::lock_guard lock(world_mutex);
            auto sent = std::find(world.outgoing.begin(), world.outgoing.end(), packet);
            if (sent != world.outgoing.end()) world.outgoing.erase(sent);
        }
    }

    void run(net::ConnectionPermission& permission) {
        const auto deadline = Clock::now() + 45s;
        auto next_tick = Clock::now();
        while (permission.allowed) {
            auto bytes = socket.receive(50ms);
            permission.check();
            if (bytes) {
                auto packets = parse_json(*bytes);
                bool after_connect = false;
                for (const auto& p : array(packets, 4096)) {
                    permission.check();
                    packet(p);
                    const auto& cmd = p.at("cmd");
                    // Stock AP bundles a nonempty login history immediately after Connected in the same message.
                    if (after_connect && cmd == "ReceivedItems" && !staged.receipts.empty())
                        bundled_history = checked_on_connect.empty() ? 0 : staged.receipts.size();
                    after_connect = cmd == "Connected";
                }
                if (!live && storage_read && !marker.empty() && !sync_size) activate(permission);
            }
            const auto now = Clock::now();
            if (!live && now >= deadline) throw net::TransportError("Timed out authenticating the Toy Story 2 slot");
            if (now >= next_tick) {
                checkpoint(config);
                tick();
                next_tick = now + 100ms;
            }
        }
    }
};

void disconnected() { // world_mutex held
    world.online = false;
    world.incoming_death = false;
    world.npc_scouts.clear();
    world.outgoing.clear();
}

bool log_if_allowed(const net::ConnectionPermission& visit, std::string_view message) {
    if (!visit.allowed) return false;
    log(message);
    return visit.allowed;
}

std::unique_ptr<net::WebSocket> connect(const Config& config, const std::shared_ptr<net::ConnectionPermission>& visit) {
    // A canceled DNS, TLS or HTTP upgrade can still be unwinding when the next title visit starts.
    std::packaged_task open([endpoint = config.endpoint, visit] { return std::make_unique<net::WebSocket>(endpoint, visit); });
    auto result = open.get_future();
    std::thread(std::move(open)).detach();
    while (visit->allowed) {
        if (result.wait_for(100ms) == std::future_status::ready) return result.get();
        checkpoint(config);
    }
    return {};
}
}

void suspend_connection() { // world_mutex orders revocation with Room::activate's publication.
    retry_allowed = false;
    if (connection_permission) {
        connection_permission->revoke();
        connection_permission.reset();
    }
    disconnected();
    connection_changed.notify_one();
}

void set_connection_mode(ConnectionMode mode) {
    std::lock_guard lock(world_mutex);
    if (mode == ConnectionMode::retry) {
        if (!connection_permission) connection_permission = std::make_shared<net::ConnectionPermission>();
        retry_allowed = true;
        connection_changed.notify_one();
    } else if (mode == ConnectionMode::keep_online && world.online) {
        retry_allowed = false;
    } else if (connection_permission) suspend_connection();
}

// A TransportError reconnects with backoff. Any other exception stops the client until the game restarts.
void run_network(const Config& config) {
    try {
        const std::string client_id = random_id();
        for (;;) {
            std::unique_lock lock(world_mutex);
            connection_changed.wait(lock, [] { return retry_allowed; });
            const auto visit = connection_permission;
            lock.unlock();
            auto delay = 1s;
            while (log_if_allowed(*visit, "Connecting to the Archipelago server...")) {
                try {
                    auto socket = connect(config, visit);
                    if (!socket || !visit->allowed) break;
                    Room room{config, *socket, client_id};
                    try { room.run(*visit); }
                    catch (...) {
                        if (!visit->allowed) break;
                        room.flush_messages(visit.get());
                        if (room.live) delay = 1s;
                        throw;
                    }
                } catch (const net::TransportError& error) {
                    {
                        std::lock_guard guard(world_mutex);
                        if (!visit->allowed) break;
                        disconnected();
                        if (!retry_allowed) break;
                    }
                    const auto message = std::string(error.what()) + ". Reconnecting in " + std::to_string(delay.count()) + "s.";
                    if (!log_if_allowed(*visit, message)) break;
                    const auto retry = Clock::now() + delay;
                    while (visit->allowed && Clock::now() < retry) {
                        checkpoint(config);
                        std::unique_lock guard(world_mutex);
                        const auto wake = world.slot < 0 ? retry : std::min(retry, Clock::now() + 200ms);
                        connection_changed.wait_until(guard, wake, [&] { return !visit->allowed; });
                    }
                    delay = std::min(delay * 2, 15s);
                } catch (...) {
                    if (visit->allowed) throw;
                }
            }
            checkpoint(config);
        }
    } catch (const std::exception& error) {
        {
            std::lock_guard lock(world_mutex);
            world.ready = false;
            suspend_connection();
        }
        log(std::string("Archipelago stopped: ") + error.what());
        try { checkpoint(config); }
        catch (const std::exception& save_error) { log(save_error.what()); }
    }
}
}
