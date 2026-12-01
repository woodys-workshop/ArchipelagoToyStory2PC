#pragma once

#include "api.hpp"
#include <optional>

namespace ap {
struct IniStatus {
    bool enabled = false;
    std::string error; // A read failure without opt-in is log-only.
};
std::optional<Config> load_config(const std::filesystem::path& ini, IniStatus& status);
}
