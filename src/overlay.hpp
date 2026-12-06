#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ap {
struct Game;
struct World;

enum class OverlayCategory { sent, received, system };
// Vertex tints; stock keeps the gold glyphs. At the default gamma the renderer doubles each channel of the last three.
enum class HudColor : std::uint32_t { stock, white = 0xffffffff, red = 0xffff0000, lime = 0xff00ff00, cyan = 0xff00ffff,
                                      magenta = 0xffff00ff, green = 0xff247024, orange = 0xff7c3800, grey = 0xff484848 };
struct HudSpan { std::string text; HudColor color = HudColor::stock; };
using HudLine = std::vector<HudSpan>;
HudColor item_color(int flags);

// Stage the gameplay sprite-flush hook on the game thread during install_frames.
bool install_overlay(const Game& game, std::string& reason);
void measure_overlay_hud(); // Call on return from native RenderHUD, while its sprite layout is active.

// Call with world_mutex held. A pending choice takes precedence over the stored preference and slot default.
int feed_mode(const World& state);
void set_item_feed(World& state, int mode); // Confirm an explicit menu selection, including a re-selection.
void reset_item_feed(); // Discard queued items and invalidate delayed deliveries.

// Snapshot before waiting for item names or a journal write. Compare before queuing a delayed item.
// Read only with world_mutex held.
std::uint64_t item_feed_revision();

// Call with world_mutex held. System notices bypass item filtering.
void queue_overlay(const World& state, OverlayCategory category, std::string_view text);
// Returns true if the entry was queued.
bool queue_overlay(const World& state, OverlayCategory category, const HudLine& text);
}
