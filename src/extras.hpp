#pragma once

#include <string>

namespace ap {
struct Game;

bool install_extras(const Game&, std::string& reason);
void reset_extra_buttons();

// Called at the nonfinal boss results screen, before testing its movie flag.
bool extras_skip_boss_clear(const Game&);
}
