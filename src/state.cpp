#include "state.hpp"
#include "coin_map.hpp"
#include "moves.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <share.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif

namespace ap {
World world;
std::mutex world_mutex;

// A journal receipt is [item, location, player, flags].
static void to_json(Json& j, const Receipt& r) { j = {r.item, r.location, r.player, r.flags}; }
static void from_json(const Json& j, Receipt& r) { r = {j.at(0).get<Id>(), j.at(1).get<Id>(), j.at(2).get<int>(), j.at(3).get<int>()}; }

namespace {
namespace fs = std::filesystem;
constexpr std::size_t max_packets = 128;
constexpr std::size_t max_file_bytes = 8 * 1024 * 1024;

void count_receipts(const World& state, decltype(World::inventory)& counts,
                    const std::vector<Receipt>& items, std::size_t first, std::size_t end) {
    require(first <= end && end <= items.size(), "Invalid receipt range");
    std::map<Id, std::string_view> names;
    for (const auto& [name, id] : state.items) names.emplace(id, name);
    for (std::size_t i = first; i < end; ++i) {
        const auto& r = items[i];
        const auto name = names.find(r.item);
        require(name != names.end(), "Unknown received item");
        require(r.player >= 0 && r.player <= 65535 && r.flags >= 0 && r.flags <= 7 &&
                r.location >= -max_id && r.location <= max_id, "Invalid received item fields");
        require(r.player != state.slot || r.location < 0 || state.active_ids.count(r.location),
                "Item came from an inactive location in this slot");
        ++counts[std::string(name->second)];
    }
}

Json identity(const World& state) {
    return {{"game", "Toy Story 2"}, {"room_id", state.local.at("room_id")}, {"seed", state.seed},
            {"team", state.team}, {"slot", state.slot}};
}

Json room_record(const Config& config, const World& state) {
    auto record = identity(state);
    record["player"] = config.player;
    record["options"] = state.options;
    record["active"] = state.active_ids;
    return record;
}

Json serialize(const Json& room, const Progress& progress) {
    return {{"version", 1}, {"room", room}, {"checked", progress.checked}, {"pending", progress.pending},
            {"items", progress.items}, {"local", progress.local}, {"goal", progress.goal}};
}

Progress deserialize(const std::string& bytes, const Json& room) {
    const Json data = parse_json(bytes);
    Progress saved{data.at("checked").get<std::set<Id>>(), data.at("pending").get<std::set<Id>>(),
                   data.at("items").get<std::vector<Receipt>>(), data.at("local"), data.at("goal").get<bool>()};
    // Only this client's output for the same room reproduces itself: another identity, key, type or duplicate does not.
    require(serialize(room, saved).dump() == data.dump(), "Journal format, identity, generated options or active locations differ from the room");
    return saved;
}

// "<regular level 0-9>:<source from 1>", for example "0:2".
bool valid_coin(std::string_view key) {
    if (key.size() < 3 || key[0] < '0' || key[0] > '9' || key[1] != ':' || key[2] == '0') return false;
    unsigned index = 0;
    const char* end = key.data() + key.size();
    auto parsed = std::from_chars(key.data() + 2, end, index);
    const auto level = static_cast<unsigned>(key[0] - '0');
    return parsed.ec == std::errc{} && parsed.ptr == end && level < std::size(coin_map::levels) &&
           index > 0 && index <= static_cast<unsigned>(coin_map::levels[level].sources);
}

void check_progress(const Progress& p, const World& state) {
    require(subset(p.checked, state.active_ids) && subset(p.pending, state.active_ids), "Journal contains an inactive location");
    for (Id id : p.pending) require(!p.checked.count(id), "Journal location is both pending and acknowledged");
    if (auto coins = p.local.find("coins"); coins != p.local.end()) {
        require(valid_coin_wallet(*coins), "Invalid journal coin data");
    }
    if (auto mask = p.local.find("shortcuts"); mask != p.local.end()) require(in_range(*mask, 0, all_shortcuts), "Invalid journal shortcut mask");
    if (auto hints = p.local.find("rex_hints"); hints != p.local.end()) require(hints->is_object(), "Invalid journal Rex hints");
    if (auto mode = p.local.find("pending_feed_mode"); mode != p.local.end()) require(in_range(*mode, 0, 3), "Invalid pending item feed mode");
    if (auto base = p.local.find("pending_feed_base"); base != p.local.end())
        require(p.local.contains("pending_feed_mode") && (base->is_null() || in_range(*base, -1, 3)), "Invalid pending item feed baseline");
    for (const auto& [key, high] : {std::pair{move_effects::saved_lives, 9}, std::pair{move_effects::saved_health, 20}}) {
        if (auto value = p.local.find(key); value != p.local.end()) require(in_range(*value, 0, high), "Invalid journal lives or health");
    }
    const auto& effects = p.local.at(move_effects::journal);
    require(effects.is_object() && effects.size() == std::size(move_effects::names), "Invalid journal item effects");
    for (const char* name : move_effects::names) {
        require(in_range(effects.at(name), 0, state.count(name)), "Invalid journal effect count for received inventory");
    }
}

void check_history(const Progress& saved, const World& state) {
    require(subset(saved.checked, state.checked_ids), "Room lost previously acknowledged locations");
    require(saved.items.size() <= state.receipts.size() &&
            std::equal(saved.items.begin(), saved.items.end(), state.receipts.begin()),
            "Indexed receipt history differs from the journal");
}

void check_transition(const Progress& saved, const World& state) {
    check_history(saved, state);
    for (Id id : saved.pending) {
        require(state.pending_ids.count(id) || state.checked_ids.count(id), "A pending location disappeared without acknowledgement");
    }
    require(!saved.goal || state.finished, "Goal disappeared from a profile snapshot");
    const auto& effects = state.local.at(move_effects::journal);
    for (const auto& [name, count] : saved.local.at(move_effects::journal).items()) {
        require(effects.at(name) >= count, "Claimed item effect disappeared from a profile snapshot");
    }
    if (auto coins = saved.local.find("coins"); coins != saved.local.end()) {
        const auto& current = state.local.at("coins");
        for (const auto& coin : coins->items()) {
            require(current.contains(coin.key()), "Coin disappeared from a profile snapshot");
        }
    }
    const int previous = saved.local.value("shortcuts", 0);
    require((state.local.value("shortcuts", 0) & previous) == previous, "Shortcut disappeared from a profile snapshot");
}

struct CloseFile { void operator()(std::FILE* file) const { std::fclose(file); } };
using File = std::unique_ptr<std::FILE, CloseFile>;

void file_error(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

void sync_file(std::FILE* file) {
    if (std::fflush(file)) file_error("Flush profile data");
#ifdef _WIN32
    if (_commit(_fileno(file))) file_error("Sync profile data");
#else
    if (::fsync(fileno(file))) file_error("Sync profile data");
#endif
}

void ensure_directory(const fs::path& path) {
    fs::create_directory(path);
    require(fs::is_directory(fs::symlink_status(path)), "Profile path is not a directory");
}

File lock_profile(const fs::path& directory) {
    const auto path = directory / "writer.lock";
    const auto status = fs::symlink_status(path);
    require(!fs::exists(status) || fs::is_regular_file(status), "Invalid profile lock file");
#ifdef _WIN32
    File file(_wfsopen(path.c_str(), L"a+b", _SH_DENYRW));
    if (!file) file_error("Profile in use or cannot open writer lock");
#else
    File file(std::fopen(path.c_str(), "a+b"));
    if (!file || ::flock(fileno(file.get()), LOCK_EX | LOCK_NB) != 0) file_error("Profile in use or cannot open writer lock");
#endif
    return file;
}

bool committed_marker(std::FILE* lock) {
    if (std::fseek(lock, 0, SEEK_SET)) file_error("Read profile marker");
    const int marker = std::fgetc(lock);
    require(marker == EOF || (marker == '1' && std::fgetc(lock) == EOF), "Unrecognized profile lock file");
    if (std::ferror(lock)) file_error("Read profile marker");
    return marker == '1';
}

void write_file(const fs::path& target, const std::string& bytes) {
    require(bytes.size() <= max_file_bytes, "Journal exceeds its size limit");
    // An interrupted stage is never authoritative. The next save overwrites it.
    const auto stage = target.parent_path() / "journal.tmp";
#ifdef _WIN32
    File file(_wfsopen(stage.c_str(), L"wb", _SH_DENYRW));
#else
    File file(std::fopen(stage.c_str(), "wb"));
#endif
    if (!file) file_error("Create journal stage");
    if (std::fwrite(bytes.data(), 1, bytes.size(), file.get()) != bytes.size()) file_error("Write journal stage");
    sync_file(file.get());
    if (std::fclose(file.release())) file_error("Close journal stage");
#ifdef _WIN32
    if (!MoveFileExW(stage.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Replace journal");
#else
    fs::rename(stage, target);
#endif
}

struct Writer {
    fs::path journal;
    File lock;
    bool marked;
    Json room;
    std::optional<Progress> previous;
    std::optional<std::string> bytes;

    Writer(const fs::path& directory, Json record)
        : journal(directory / "journal.json"), lock(lock_profile(directory)), marked(committed_marker(lock.get())), room(std::move(record)) {}

    void commit(const World& state, bool verify_writable = false) {
        Progress next{state.checked_ids, state.pending_ids, state.receipts, state.local, state.finished};
        check_progress(next, state);
        if (previous) check_transition(*previous, state);
        require(!fs::is_symlink(journal), "Journal is not a regular file");
        require(read_file(journal, max_file_bytes) == bytes, "Journal changed outside this writer");
        auto text = serialize(room, next).dump();
        if (verify_writable || bytes != text) write_file(journal, text);
        // A missing journal in a previously committed profile must never replay one-shot items as new.
        if (!marked) {
            if (std::fputc('1', lock.get()) == EOF) file_error("Write profile marker");
            sync_file(lock.get());
            marked = true;
        }
        bytes = std::move(text);
        previous = std::move(next);
        moves_committed(state);
    }
};

// A worker owns one profile for the session, including disconnects. Process or thread exit releases its OS lock.
thread_local std::unique_ptr<Writer> writer;
} // namespace

const Progress& committed_progress() { return *writer->previous; }

bool valid_coin_wallet(const Json& coins) {
    if (!coins.is_object()) return false;
    for (const auto& [key, value] : coins.items()) {
        if (!valid_coin(key) || !in_range(value, 1, 1)) return false;
    }
    return true;
}

std::filesystem::path profile_directory(const Config& config, const World& state) {
    // The FNV-1a hash only names the directory. Opening it also compares the full stored identity.
    std::uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : identity(state).dump()) hash = (hash ^ c) * 1099511628211ull;
    char name[17];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash));
    return fs::absolute(config.runtime_directory()).lexically_normal() / "profiles" / name;
}

bool receive_items(World& state, std::size_t index, const std::vector<Receipt>& items) {
    try {
        require(index <= max_history && items.size() <= max_history - index, "Oversized receipt history");
        if (index > state.receipts.size()) return false;
        require(index != 0 || items.size() >= state.receipts.size(), "Full room history is shorter than earlier receipts");
        const auto overlap = std::min(items.size(), state.receipts.size() - index);
        require(std::equal(items.begin(), items.begin() + overlap, state.receipts.begin() + index),
                "Conflicting receipts at the same index");
        auto counts = state.inventory;
        count_receipts(state, counts, items, overlap, items.size());
        state.receipts.insert(state.receipts.end(), items.begin() + overlap, items.end());
        state.inventory.swap(counts);
        return true;
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("Invalid item history: ") + e.what());
    }
}

void close_profile() { writer.reset(); }

void initialize_profile(const Config& config, World& state, std::size_t history_size) {
    close_profile();
    try {
        auto room = room_record(config, state);
        const auto directory = profile_directory(config, state);
        ensure_directory(config.runtime_directory());
        ensure_directory(directory.parent_path());
        ensure_directory(directory);
        auto session = std::make_unique<Writer>(directory, std::move(room));
        session->bytes = read_file(session->journal, max_file_bytes);
        state.inventory.clear();
        if (session->bytes) {
            const auto saved = deserialize(*session->bytes, session->room);
            check_history(saved, state);
            // Claims are bounded by the receipts in the same journal, before any new room items.
            history_size = saved.items.size();
            count_receipts(state, state.inventory, saved.items, 0, history_size);
            check_progress(saved, state);
            state.pending_ids = saved.pending;
            for (Id id : state.checked_ids) state.pending_ids.erase(id);
            state.local = saved.local;
            state.finished = saved.goal;
        } else {
            require(!session->marked, "Committed journal is missing; restore it before restarting");
            count_receipts(state, state.inventory, state.receipts, 0, history_size);
            auto& effects = state.local[move_effects::journal] = Json::object();
            for (const char* name : move_effects::names) effects[name] = state.count(name);
        }
        count_receipts(state, state.inventory, state.receipts, history_size, state.receipts.size());
        session->commit(state, true);
        writer = std::move(session);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("Cannot open AP profile: ") + e.what());
    }
}

void persist_profile(const Config& config, const World& state) {
    try {
        require(writer && writer->room.dump() == room_record(config, state).dump(),
                "Snapshot does not belong to the authenticated writer on this thread");
        decltype(state.inventory) counts;
        count_receipts(state, counts, state.receipts, 0, state.receipts.size());
        require(state.inventory == counts, "Inventory does not match indexed receipt history");
        writer->commit(state);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("Cannot save AP progress: ") + e.what());
    }
}

int World::option(std::string_view name) const {
    return options.value(name, 0);
}

int World::count(std::string_view name) const {
    const auto it = inventory.find(name);
    return it == inventory.end() ? 0 : it->second;
}

Id World::active(std::string_view name) const {
    const auto it = locations.find(name);
    return it != locations.end() && active_ids.count(it->second) ? it->second : 0;
}

bool World::checked(std::string_view name) const {
    const auto it = locations.find(name);
    return it != locations.end() && checked(it->second);
}

void World::check(std::string_view name) {
    if (const auto it = locations.find(name); it != locations.end()) check(it->second);
}

void World::check(Id id) {
    if (ready && active_ids.count(id) && !checked_ids.count(id)) pending_ids.insert(id);
}

void World::goal() {
    if (ready) finished = true;
}

bool World::scout(const std::vector<Id>& ids, int hint_mode) {
    if (!online || !ready) return false;
    std::set<Id> locations;
    for (Id id : ids) if (active_ids.count(id)) locations.insert(id);
    if (locations.empty()) return false;
    for (auto& packet : outgoing) {
        if (packet.at("cmd") == "LocationScouts" && packet.at("create_as_hint") == hint_mode) {
            for (Id id : packet.at("locations")) locations.insert(id);
            packet["locations"] = locations;
            return true;
        }
    }
    if (outgoing.size() >= max_packets) return false;
    outgoing.push_back({{"cmd", "LocationScouts"}, {"locations", locations}, {"create_as_hint", hint_mode}});
    return true;
}
} // namespace ap
