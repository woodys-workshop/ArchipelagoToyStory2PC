#include "skip_videos.hpp"
#include "api.hpp"
#include "souls.hpp"
#include "text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <ctime>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <thread>

namespace ap::skip_videos {
namespace {
struct RequiredSoul { const char *item, *option; };
struct VideoRoute {
    const char *key, *sheet_name, *level;
    const char* rules[4]; // Base, Easy, Hard, Insane
    std::initializer_list<RequiredSoul> souls;
};
#include "skip_video_routes.inc"

constexpr const char* tiers[] = {"Base", "Easy", "Hard", "Insane"};
constexpr size_t max_rows = 4096, max_columns = 128, max_cells = 8;
constexpr size_t max_cache_bytes = 12 * 1024 * 1024;
using Cells = std::vector<std::string>;
using Tab = std::map<std::string, Cells, std::less<>>;
struct Sheet {
    std::array<Tab, 4> tabs;
    std::time_t fetched = 0;
};
std::mutex mutex;
std::shared_ptr<const Sheet> sheet;
std::filesystem::path cache;
bool started = false, running = false;
std::string last_error;

bool alnum(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

std::string clean_note(std::string_view cell) {
    if (cell.find("://") != cell.npos) return {};
    std::string note;
    int chars = 0;
    for (unsigned char c : cell) {
        if (c <= 32 || c == 127) {
            if (note.empty() || note.back() == ' ') continue;
            c = ' ';
        }
        if (note.size() == 240 || ((c & 0xc0) != 0x80 && ++chars > 60)) break;
        note += static_cast<char>(c);
    }
    if (!note.empty() && note.back() == ' ') note.pop_back();
    if (note.empty() || note.front() == '#') return {};
    const auto prefix = lower(std::string_view(note).substr(0, 11));
    if (prefix.find("javascript:") == 0 || prefix.find("data:") == 0) return {};
    return note;
}

void add_row(Tab& tab, std::string_view name, const Cells& cells) {
    name = trim(name);
    if (name.empty() || name.size() > 512) return;
    Cells entries, notes;
    for (const auto& cell : cells) {
        const auto value = trim(cell);
        if (valid_url(value)) entries.emplace_back(value);
        else if (auto note = clean_note(value); !note.empty()) notes.push_back(std::move(note));
    }
    if (!entries.empty()) {
        entries.insert(entries.end(), notes.begin(), notes.end());
        tab[std::string(name)] = std::move(entries);
    }
}

// A quoted Google Sheets cell can contain commas, doubled quotes and line breaks.
Cells csv_row(std::string_view& text) {
    Cells row;
    for (;;) {
        if (row.size() == max_columns) throw std::runtime_error("Too many CSV columns");
        auto& field = row.emplace_back();
        if (!text.empty() && text.front() == '"') {
            text.remove_prefix(1);
            for (;;) {
                auto quote = text.find('"');
                if (quote == text.npos) throw std::runtime_error("Incomplete quoted CSV field");
                field += text.substr(0, quote);
                text.remove_prefix(quote + 1);
                if (text.empty() || text.front() != '"') break;
                field += '"';
                text.remove_prefix(1);
            }
        } else {
            auto end = text.find_first_of(",\r\n");
            field = text.substr(0, end);
            text.remove_prefix(field.size());
        }
        if (text.empty()) return row;
        const char next = text.front();
        text.remove_prefix(1);
        if (next == ',') continue;
        if (next == '\r' && !text.empty() && text.front() == '\n') text.remove_prefix(1);
        if (next == '\r' || next == '\n') return row;
        throw std::runtime_error("Invalid CSV delimiter");
    }
}

Tab parse_tab(std::string_view text) {
    if (text.substr(0, 3) == "\xef\xbb\xbf") text.remove_prefix(3);
    auto header = csv_row(text);
    size_t name = header.size();
    std::vector<size_t> videos;
    for (size_t i = 0; i < header.size(); ++i) {
        const auto key = lower(trim(header[i]));
        if (key == "name" && name == header.size()) name = i;
        if (key.find("video") == 0) videos.push_back(i);
    }
    if (name == header.size() || videos.empty() || videos.size() > max_cells)
        throw std::runtime_error("Expected Name and Video columns on the skip-video sheet");
    Tab tab;
    for (size_t count = 0; !text.empty(); ++count) {
        if (count == max_rows) throw std::runtime_error("Too many CSV rows");
        auto row = csv_row(text);
        if (row.size() <= name) continue;
        Cells cells;
        for (auto i : videos) if (i < row.size()) cells.push_back(std::move(row[i]));
        add_row(tab, row[name], cells);
    }
    return tab;
}

std::string status() { // caller holds mutex
    if (!sheet) {
        if (running) return "Downloading the skip-video sheet. Run /skipvideos again in a moment.";
        return last_error + ". Use /skipvideos refresh to retry.";
    }
    size_t count = 0;
    for (const auto& tab : sheet->tabs) count += tab.size();
    char when[32] = "never";
    if (sheet->fetched > 0) {
        std::tm local{};
#ifdef _WIN32
        if (localtime_s(&local, &sheet->fetched) == 0)
#else
        if (localtime_r(&sheet->fetched, &local))
#endif
            std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &local);
    }
    std::string result = std::to_string(count) + (count == 1 ? " route" : " routes") + " with videos (last downloaded: " + when + ")";
    if (running) result = "Already downloading. " + result;
    if (!last_error.empty()) result += ". " + last_error;
    return result + '.';
}

std::shared_ptr<const Sheet> snapshot(std::string* unavailable = nullptr) {
    std::lock_guard lock(mutex);
    if (!sheet && unavailable) *unavailable = status();
    return sheet;
}

void save_cache(const Sheet& data, const std::filesystem::path& path) {
    Json blob{{"fetched_at", data.fetched}};
    for (size_t i = 0; i < data.tabs.size(); ++i) blob["videos"][tiers[i]] = data.tabs[i];
    const auto bytes = blob.dump(-1, ' ', false, Json::error_handler_t::replace);
    if (bytes.size() > max_cache_bytes) throw std::runtime_error("Video cache exceeds its size limit");
    auto temp = path;
    temp += ".tmp";
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) throw std::runtime_error("Cannot create the video cache");
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    std::error_code error;
    if (file) std::filesystem::rename(temp, path, error);
    if (!file || error) {
        std::filesystem::remove(temp, error);
        throw std::runtime_error("Cannot replace the video cache");
    }
}

void download(bool manual, std::filesystem::path path) {
    std::string error;
    std::shared_ptr<Sheet> next;
    try {
        auto fresh = std::make_shared<Sheet>();
        for (size_t i = 0; i < fresh->tabs.size(); ++i)
            fresh->tabs[i] = parse_tab(download_sheet(video_sheet_urls[i]));
        fresh->fetched = std::time(nullptr);
        next = std::move(fresh);
        save_cache(*next, path);
    } catch (const std::exception& e) {
        error = next ? "Could not save the offline copy: " : "Download failed: ";
        error += e.what();
    }
    std::string reply;
    {
        std::lock_guard lock(mutex);
        if (next) sheet = std::move(next);
        last_error = std::move(error);
        running = false;
        if (manual) reply = status();
    }
    if (manual) log("Skip videos: " + reply);
}

const Cells* entries(const Sheet& data, const VideoRoute& route, int tier) {
    auto it = data.tabs[tier].find(route.sheet_name);
    return it == data.tabs[tier].end() ? nullptr : &it->second;
}

void print_media(std::ostringstream& out, const Cells& cells, std::vector<std::string>& links) {
    size_t urls = 0;
    while (urls < cells.size() && cells[urls].find("https://") == 0) ++urls;
    for (size_t i = 0; i < urls; ++i) {
        out << "\n  [video";
        if (urls > 1) out << ' ' << static_cast<char>('A' + i);
        out << "] " << cells[i];
        links.push_back(cells[i]);
    }
    if (urls < cells.size()) {
        for (size_t i = urls; i < cells.size(); ++i) out << (i == urls ? "\n  (" : "; ") << cells[i];
        out << ')';
    }
}

bool matches_location(std::string_view key, std::string_view name) {
    if (key == name) return true;
    // Some registered pickups use " - Place" where logic_data uses " (Place)".
    const auto paren = key.find(" (");
    if (paren == key.npos || key.back() != ')') return false;
    std::string registered(key.substr(0, key.size() - 1));
    registered.replace(paren, 2, " - ");
    return name == registered;
}
} // namespace

bool valid_url(std::string_view url) {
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
    return !authority.empty() && alnum(authority.front()) && alnum(authority.back()) &&
           authority.find("..") == authority.npos && std::all_of(authority.begin(), authority.end(),
               [](char c) { return alnum(c) || c == '.' || c == '-'; });
}

void load_cache(const std::filesystem::path& directory) {
    const auto path = directory / "skip_videos.json";
    std::shared_ptr<Sheet> saved;
    try {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        auto size = file.tellg();
        if (size > 0 && size <= static_cast<std::streamoff>(max_cache_bytes)) {
            std::string bytes(static_cast<size_t>(size), '\0');
            if (!file.seekg(0).read(bytes.data(), size)) throw std::runtime_error("Incomplete cache");
            const auto blob = parse_json(bytes);
            auto data = std::make_shared<Sheet>();
            const double stamp = blob.at("fetched_at").get<double>();
            if (stamp > 0 && stamp <= static_cast<double>(std::time(nullptr))) data->fetched = static_cast<std::time_t>(stamp);
            for (size_t i = 0; i < data->tabs.size(); ++i) {
                const auto& tab = blob.at("videos").at(tiers[i]);
                if (!tab.is_object() || tab.size() > max_rows) throw std::runtime_error("Invalid video tab");
                for (const auto& [key, cells] : tab.items()) {
                    if (cells.is_array() && cells.size() <= max_cells) add_row(data->tabs[i], key, cells.get<Cells>());
                }
            }
            saved = std::move(data);
        }
    } catch (const std::exception&) {} // A missing or unreadable copy is optional.
    std::lock_guard lock(mutex);
    cache = path;
    sheet = std::move(saved);
}

std::string refresh(bool manual) {
    std::lock_guard lock(mutex);
    if (cache.empty()) return "Skip videos are unavailable. Check ToyStory2AP.ini and restart the game.";
    if (!manual && started) return {};
    if (running) return status();
    started = running = true;
    last_error.clear();
    try { std::thread(download, manual, cache).detach(); }
    catch (const std::system_error&) {
        running = false;
        last_error = "Could not start the download";
        return status();
    }
    return "Downloading the skip-video sheet...";
}

std::string explain(const World& state, std::string_view location, bool show_media, std::vector<std::string>& links) {
    const int skips = state.option("skips");
    auto row = std::find_if(std::begin(video_routes), std::end(video_routes), [&](const VideoRoute& route) {
        return matches_location(route.key, location);
    });
    if (row == std::end(video_routes)) return {};
    auto data = snapshot();
    std::ostringstream out;
    for (const auto& soul : row->souls) {
        if (state.option(soul.option)) out << '\n' << soul.item << ": " << (state.count(soul.item) ? "received." : "missing.");
    }
    for (int tier = 0; tier <= skips; ++tier) {
        const std::string_view rule = row->rules[tier];
        if (tier && rule.empty()) continue;
        if (tier) out << '\n' << tiers[tier] << " skip: ";
        else out << "\nBase route: ";
        out << (rule.empty() || rule == "(always)" ? "no moves or gadgets required" : rule);
        if (show_media && data) {
            if (auto media = entries(*data, *row, tier)) print_media(out, *media, links);
        }
    }
    return out.str();
}

std::string list(int file, int skips, size_t page, std::vector<std::string>& links) {
    std::string unavailable;
    auto data = snapshot(&unavailable);
    if (!data) return unavailable;
    const auto level = level_name(file);
    std::map<std::string_view, size_t> counts;
    std::vector<std::pair<const VideoRoute*, int>> rows;
    for (const auto& route : video_routes) {
        if (!level.empty() && level != route.level) continue;
        for (int tier = 0; tier <= skips; ++tier) {
            if (!entries(*data, route, tier)) continue;
            if (level.empty()) ++counts[route.level];
            else rows.emplace_back(&route, tier);
        }
    }
    std::ostringstream out;
    if (rows.empty() && page > 1) return "Page out of range. Last page: 1.";
    if (level.empty()) {
        out << "Skip videos by level: ";
        if (counts.empty()) out << "none yet";
        bool first = true;
        for (int i = 1; i <= 15; ++i) {
            const auto name = level_name(i);
            if (auto found = counts.find(name); found != counts.end()) {
                out << (first ? "" : ", ") << name << " (" << found->second << ')';
                first = false;
            }
        }
        out << ". Use /skipvideos <level> to list them.";
    } else if (rows.empty()) {
        out << "No skip videos for " << level << " yet (Base";
        for (int t = 1; t <= skips; ++t) out << ", " << tiers[t];
        out << ").";
    } else {
        // Page by text size: a short URL and a 2 KiB URL take different amounts of F8 history.
        std::vector<size_t> offsets{0};
        size_t used = 0;
        for (size_t i = 0; i < rows.size(); ++i) {
            auto [row, tier] = rows[i];
            size_t bytes = std::string_view(row->key).size() + 128;
            for (const auto& cell : *entries(*data, *row, tier)) bytes += cell.size() + 16;
            if (used + bytes > 32 * 1024) { offsets.push_back(i); used = 0; }
            used += bytes;
        }
        const auto pages = offsets.size();
        offsets.push_back(rows.size());
        if (page > pages) return "Page out of range. Last page: " + std::to_string(pages) + '.';
        out << "Skip videos for " << level;
        if (pages > 1) out << " (page " << page << '/' << pages << ')';
        out << ". Click a video URL to open it.";
        for (size_t i = offsets[page - 1]; i < offsets[page]; ++i) {
            const auto [row, tier] = rows[i];
            const std::string_view key = row->key;
            out << '\n' << key;
            if (key.find(" - Talk to Rex - Hiding Spot ") != key.npos) out << " (" << rex_spot_area(level, key.back() - '0') << ')';
            out << " -- " << tiers[tier];
            if (tier && !*row->rules[tier]) out << " (not in logic)";
            out << ':';
            print_media(out, *entries(*data, *row, tier), links);
        }
        if (page < pages) out << "\nNext: /skipvideos " << level << " --page " << page + 1;
    }
    return out.str();
}
} // namespace ap::skip_videos
