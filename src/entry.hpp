#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace ap {
// Log the full line with credentials redacted. Return its sanitized label for the panel.
std::optional<std::string> write_log_line(std::string_view label, std::string_view public_url);
}
