#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace ap {
struct Game;
struct World;

enum class OverlayCategory { sent, received, system };

// Stage the gameplay sprite-flush hook on the game thread during install_frames.
bool install_overlay(const Game& game, std::string& reason);

// Call with world_mutex held. Select cycles the profile's item feed and clears old items.
void cycle_item_feed(World& state);

// Snapshot before waiting for item names or a journal write. Compare before queuing a delayed item.
// Read only with world_mutex held.
std::uint64_t item_feed_revision();

// Call with world_mutex held. System notices bypass item filtering.
void queue_overlay(const World& state, OverlayCategory category, std::string_view text);
void queue_overlay(const World& state, OverlayCategory category, std::string_view text, int item_flags);
}
