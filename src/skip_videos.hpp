#pragma once

#include "text.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ap { struct World; }

namespace ap::skip_videos {
constexpr size_t max_sheet_bytes = 2 * 1024 * 1024;
constexpr size_t max_url_bytes = 2048;

// Call once, before the first refresh.
void load_cache(const std::filesystem::path& directory);
// Start once on connection or first use. A download started manually reports completion in F8.
std::string refresh(bool manual = false);
std::string list(int file, int skips, size_t page, std::vector<std::string>& links);
// Lists the first soul of home and the other souls of spot: an NPC on another spot needs his own soul, not that of the spot's NPC.
std::string explain(const World& state, std::string_view location, std::string_view home, std::string_view spot,
                    bool show_media, std::vector<std::string>& links);
// The NPC who gives a check. The first soul of its route is his own.
std::string npc(std::string_view check);
// NPC Shuffle's name for the spot that a route leads to: a hiding spot of Rex, or the spot of the NPC who gives a check there.
std::string place(std::string_view route);
inline bool valid_url(std::string_view url) {
    if (url.size() > max_url_bytes || url.substr(0, 8) != "https://") return false;
    // The player opens a browser URL, never a file path, credentials, or command-line text.
    if (std::any_of(url.begin(), url.end(), [](unsigned char c) { return c <= 32 || c >= 127; }) ||
        url.find_first_of("[]\\\"<>|^`{}") != url.npos) return false;
    const auto address = url.substr(8);
    auto authority = address.substr(0, address.find_first_of("/?#"));
    const auto colon = authority.find(':');
    if (colon != authority.npos) {
        const auto port = authority.substr(colon + 1);
        unsigned n = 0;
        if (!parse_number(port, n) || n == 0 || n > 65535) return false;
        authority = authority.substr(0, colon);
    }
    return !authority.empty() && std::isalnum(authority.front()) && std::isalnum(authority.back()) &&
           authority.find("..") == authority.npos && std::all_of(authority.begin(), authority.end(),
               [](char c) { return std::isalnum(c) || c == '.' || c == '-'; });
}

// Separate from parsing and display so offline tests can supply the four CSV responses.
std::string download_sheet(const char* url);
}
