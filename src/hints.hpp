#pragma once

#include "overlay.hpp"

namespace ap {
// The [Client] HintsMenu setting. Call before the hooks are installed.
void enable_hints_menu(bool enabled);
void close_hints_menu();

// Call once per paused frame, world_mutex held, after the game samples the buttons and before its menu reads them.
std::vector<HudLine> hints_menu_frame(const Game& game, World& state);
}
