#pragma once

#include <string>

namespace ap {
struct Game;

bool install_extras(const Game&, std::string& reason);
void reset_extra_buttons();
}
