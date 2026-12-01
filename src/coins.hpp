#pragma once

#include <string>

namespace ap {
struct Game;

// Register coin drop, dialogue and sound calls before gameplay starts.
bool install_coin_hooks(Game&, std::string& reason);
void prepare_coin_hud();
}
