#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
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
std::string explain(const World& state, std::string_view location, bool show_media, std::vector<std::string>& links);
std::string rex_spot_area(std::string_view level, int spot);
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
        auto [end, ec] = std::from_chars(port.data(), port.data() + port.size(), n);
        if (ec != std::errc{} || end != port.data() + port.size() || n == 0 || n > 65535) return false;
        authority = authority.substr(0, colon);
    }
    return !authority.empty() && std::isalnum(authority.front()) && std::isalnum(authority.back()) &&
           authority.find("..") == authority.npos && std::all_of(authority.begin(), authority.end(),
               [](char c) { return std::isalnum(c) || c == '.' || c == '-'; });
}

// Separate from parsing and display so offline tests can supply the four CSV responses.
std::string download_sheet(const char* url);
}
