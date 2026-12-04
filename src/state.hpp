#pragma once

#include "api.hpp"

namespace ap {
inline constexpr std::size_t max_locations = 1978; // Locations in the pinned catalog.
inline constexpr std::size_t max_history = 65536;  // Items a slot can receive.
inline constexpr int all_shortcuts = 16383;        // Bit 0 rope, 1-3 lift switches, 4-5 fans, 6 power, 7 cup, 8-13 cannons.
bool valid_coin_wallet(const Json& coins);

// The absolute save and journal directory is derived from the room's marker and the authenticated seed, team and slot.
std::filesystem::path profile_directory(const Config& config, const World& state);

// The worker opens the profile with the slot's full receipt history and room_id. Success holds the writer lock.
// A new profile adopts its initial one-shots as spent only if Connected already reported checks.
bool initialize_profile(const Config& config, World& state, bool checked_on_connect, std::string& reason);
void close_profile();

// Save ordered snapshots on that worker, including while offline, before sending their checks or goal.
// Drop pending IDs only on a room acknowledgement. A failure must stop gameplay and sends.
bool persist_profile(const Config& config, const World& state, std::string& reason);

struct Progress {
    std::set<Id> checked, pending;
    std::vector<Receipt> items;
    Json local;
    bool goal;
};
// The last snapshot this worker saved, which is what the journal file holds. Valid on its thread once the profile is open.
const Progress& committed_progress();

enum class ReceiptResult { ok, gap, invalid };
// On a gap, request a full Sync. An index-zero batch is the entire server history.
ReceiptResult receive_items(World& state, std::size_t index, const std::vector<Receipt>& items,
                            std::string& reason);
}
