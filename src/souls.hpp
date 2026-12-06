#pragma once

#include "api.hpp"

namespace ap {
// Install before the first gameplay update. Boss arenas remain playable while their scripts wait.
bool install_soul_hooks(Game& game, std::string& reason);
bool boss_souls_ready(const World& state, int file);
int missing_final_souls(const World& state);
}
