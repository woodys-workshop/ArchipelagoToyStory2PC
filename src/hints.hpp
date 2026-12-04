#pragma once

#include "overlay.hpp"

namespace ap {
// The [Client] HintsMenu setting. Call before the hooks are installed.
void enable_hints_menu(bool enabled);
void close_hints_menu();

std::vector<HudLine> mission_table(const World& state);

// Call once per paused frame on the game thread with world_mutex held, after the game samples the buttons and
// before its pause menu reads them. Returns the text to draw: the row under the native menu, or a page, title first.
std::vector<HudLine> hints_menu_frame(const Game& game, World& state);
}
