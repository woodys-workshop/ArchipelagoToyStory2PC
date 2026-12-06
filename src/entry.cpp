#include "commands.hpp"
#include "config.hpp"
#include "hints.hpp"
#include "text.hpp"
#include "version.h"

#include <windows.h>
#include <algorithm>
#include <fstream>

namespace ap {
namespace {
struct LogFile {
    std::mutex mutex;
    std::ofstream output;
    std::filesystem::path path;
    std::string password;
    std::uintmax_t bytes = 0;
    bool enabled = false;
} log_file;

void start(HMODULE module) {
    wchar_t name[32768];
    const DWORD length = GetModuleFileNameW(module, name, ARRAYSIZE(name));
    if (length == 0 || length >= ARRAYSIZE(name)) return;
    const auto directory = std::filesystem::path(name).parent_path();
    if (!directory.is_absolute()) return;
    const auto ini = directory / L"ToyStory2AP.ini";
    IniStatus status;
    const auto config = load_config(ini, status);
    if (!config && status.error.empty()) return;

    const Config defaults{directory};
    const auto& settings = config ? *config : defaults;
    const auto runtime = settings.runtime_directory();
    std::error_code error;
    std::filesystem::create_directory(runtime, error);
    const bool runtime_ready = std::filesystem::is_directory(std::filesystem::symlink_status(runtime, error));
    if (!runtime_ready && config) return;
    {
        auto& file = log_file;
        std::lock_guard lock(file.mutex);
        file.password = settings.password;
        file.enabled = true;
        if (runtime_ready) {
            file.path = runtime / L"ToyStory2AP.log";
            file.output.open(file.path, std::ios::binary | std::ios::app);
            const auto size = std::filesystem::file_size(file.path, error);
            if (!error) file.bytes = size;
        }
    }
    if (config) log("Archipelago enabled.");
    log("ToyStory2AP " TS2AP_VERSION);
    if (config) {
        log("Loaded configuration from " + ini.u8string());
        configure_commands(*config);
        enable_hints_menu(config->hints_menu);
    } else {
        log("Cannot load " + ini.u8string() + ": " + status.error);
        if (!status.enabled) return;
        bind_command_key(defaults.command_key);
    }

    // Installed callbacks and their game reference live until process exit.
    HMODULE pinned;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(module), &pinned)) {
        log("Archipelago startup stopped: could not pin ToyStory2AP.asi in memory.");
        return;
    }
    static Game game;
    game.bad_ini = !config;
    std::string reason;
    if (!initialize_game(game, reason) || !install_frames(game, reason)) {
        log("Archipelago startup stopped: " + reason);
        return;
    }
    if (config) run_network(*config);
}

DWORD WINAPI worker(void* module) {
    try {
        start(static_cast<HMODULE>(module));
    } catch (const std::exception& e) {
        log(std::string("Archipelago startup stopped: ") + e.what());
    }
    return 0;
}

// Log the full line with credentials redacted. Return its sanitized label for the panel.
std::optional<std::string> write_log_line(std::string_view label, std::string_view public_url) {
    auto& file = log_file;
    std::lock_guard lock(file.mutex);
    if (!file.enabled) return std::nullopt;
    std::string line(label);
    line += public_url;
    std::replace_if(line.begin(), line.end(), control_character, ' ');
    auto label_size = label.size();
    if (!file.password.empty()) {
        constexpr std::string_view replacement = "[redacted]";
        std::size_t pos = 0;
        while ((pos = line.find(file.password, pos)) != line.npos) {
            // A credential that crosses into the URL still redacts the end of the label.
            if (pos < label_size) {
                const auto inside_label = std::min(file.password.size(), label_size - pos);
                label_size = label_size - inside_label + replacement.size();
            }
            line.replace(pos, file.password.size(), replacement);
            pos += replacement.size();
        }
    }
    constexpr std::uintmax_t limit = 5 * 1024 * 1024;
    if (file.bytes >= limit && file.output.is_open()) {
        file.output.close();
        auto backup = file.path;
        backup += L".1";
        MoveFileExW(file.path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
        file.bytes = 0; // Also after a failed move, which is tried again 5 MiB later.
        file.output.open(file.path, std::ios::binary | std::ios::app);
    }
    if (file.output << line << '\n' << std::flush) file.bytes += line.size() + 1;
    line.resize(label_size);
    return line;
}
}

void log(std::string_view message, std::string_view public_url) {
    if (auto label = write_log_line(message, public_url)) command_log(*label, public_url);
}

}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        HANDLE thread = CreateThread(nullptr, 0, ap::worker, module, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
