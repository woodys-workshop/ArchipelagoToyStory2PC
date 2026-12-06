#include "config.hpp"
#include "text.hpp"
#include "websocket.hpp"

#include <algorithm>
#include <charconv>

namespace ap {
namespace {
std::optional<Config> fail(IniStatus& status, std::string error) {
    status.error = std::move(error);
    return {};
}

std::optional<Config> parse_ini(std::string_view text, const std::filesystem::path& directory, IniStatus& status) {
    if (text.substr(0, 3) == "\xef\xbb\xbf") text.remove_prefix(3);
    std::string section;
    std::set<std::string> sections, keys;
    std::string_view server;
    Config config;
    config.directory = directory;
    bool disabled = false;

    auto parse_line = [&](std::string_view line) -> const char* {
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.find('\r') != line.npos) {
            if (trim(line).substr(0, 1) == "[") section.clear();
            return "Use LF or CRLF line endings.";
        }
        line = trim(line);
        if (line.empty() || line.front() == ';' || line.front() == '#') return nullptr;
        if (line.front() == '[') {
            section.clear();
            keys.clear();
            if (line.back() != ']') return "Missing closing ] on section header.";
            section = lower(trim(line.substr(1, line.size() - 2)));
            if (section != "archipelago" && section != "client") return "Unknown section. Use [Archipelago] or [Client].";
            if (!sections.insert(section).second) return "Duplicate section.";
            return nullptr;
        }
        const auto equals = line.find('=');
        if (equals == line.npos) return "Expected setting=value.";
        const auto name = lower(trim(line.substr(0, equals)));
        const auto value = trim(line.substr(equals + 1));
        if (section == "archipelago" && name == "enabled") {
            if (lower(value) == "true") status.enabled = true;
            else disabled = true;
        }
        if (name.empty() || std::any_of(name.begin(), name.end(), control_character)) return "Invalid setting name.";
        if (std::any_of(value.begin(), value.end(), control_character)) return "Remove control characters from the value.";
        if (!keys.insert(name).second) return "Duplicate setting.";
        if (section == "client") {
            if (name == "commandkey") {
                unsigned number = 0;
                const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), number);
                if (ec != std::errc{} || end != value.data() + value.size() || number > 254) {
                    return "Set CommandKey to a number from 0 to 254.";
                }
                config.command_key = static_cast<int>(number);
            } else if (name == "coinlog" || name == "hintsmenu") {
                const auto setting = lower(value);
                if (setting != "true" && setting != "false") return "Set the option to true or false.";
                bool& option = name == "coinlog" ? config.coin_log : config.hints_menu;
                option = setting == "true";
            } else return "Unknown [Client] setting.";
            return nullptr;
        }

        if (section != "archipelago") return "Place settings under [Archipelago] or [Client].";
        if (name == "server") server = value;
        else if (name == "slot") config.player = value;
        else if (name == "password") config.password = value;
        else if (name != "enabled") return "Unknown [Archipelago] setting. Use Enabled, Server, Slot or Password.";
        return nullptr;
    };
    for (int number = 1; !text.empty(); ++number) {
        const auto end = text.find('\n');
        const auto reason = parse_line(text.substr(0, end));
        if (reason && status.error.empty()) status.error = "Line " + std::to_string(number) + ": " + reason;
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
    }
    if (!status.enabled || disabled) {
        status = {};
        return {};
    }
    if (!status.error.empty()) return {};
    if (config.player.empty()) return fail(status, "Set Slot in [Archipelago] to your player name.");
    if (server.empty()) return fail(status, "Set Server in [Archipelago] to your room address.");
    try {
        config.endpoint = net::endpoint(server);
    } catch (const std::invalid_argument& e) {
        return fail(status, e.what());
    }
    return config;
}
}

std::optional<Config> load_config(const std::filesystem::path& ini, IniStatus& status) {
    status = {};
    std::optional<std::string> bytes;
    try {
        bytes = read_file(ini, 1024 * 1024);
    } catch (const std::exception& e) {
        return fail(status, e.what());
    }
    if (!bytes || bytes->empty()) return {};
    auto config = parse_ini(*bytes, ini.parent_path(), status);
    if (bytes->find('\0') != bytes->npos ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes->data(), static_cast<int>(bytes->size()), nullptr, 0)) {
        return fail(status, "Save ToyStory2AP.ini as UTF-8 without NUL characters.");
    }
    return config;
}
}
