#pragma once

#include "api.hpp"

namespace ap {
// Validate Connected slot data against the room's location catalog and active IDs.
bool validate_slot(const World& state, std::string& reason);
}
