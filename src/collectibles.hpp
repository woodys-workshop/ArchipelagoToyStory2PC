#pragma once

#include <string>

namespace ap {
struct Game;

// Register the ten toy removals, the contact classifier and the level-entry geometry call.
bool install_collectible_hooks(Game&, std::string& reason);
}
