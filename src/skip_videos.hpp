#pragma once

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
bool valid_url(std::string_view url);

// Separate from parsing and display so offline tests can supply the four CSV responses.
std::string download_sheet(const char* url);
}
