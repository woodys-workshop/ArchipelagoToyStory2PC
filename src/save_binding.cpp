#include "save_binding.hpp"
#include "api.hpp"
#include "hooks.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace ap {
namespace {
// A stream belongs to the executable's VC6 runtime, not the ASI's CRT.
struct GameFile;
GameFile* (__cdecl *native_open)(const char*, const char*);
std::size_t (__cdecl *native_read)(void*, std::size_t, std::size_t, GameFile*);
std::uint32_t (__cdecl *native_progress)();
using Record = std::array<std::uint8_t, 392>;
Record* record;
Record pending_record;
void (__cdecl *native_tint)(int, int, int, int);
int (__cdecl *native_sound)(int, int, int, int);
int (__cdecl *native_menu)(int);
bool read_record, browsing_without_progress;
std::array<std::string, 8> slot_paths; // Immutable once the room worker publishes world.ready.

// With the four cdecl arguments pushed, both callers keep the page at ESP+0x24.
#ifndef NATIVE_MENU_PAGE
#define NATIVE_MENU_PAGE static_cast<int*>(_AddressOfReturnAddress())[10]
#endif

bool can_write_slot() {
    return profile_claimed() && !browsing_without_progress;
}

void __cdecl open_menu(int blue, int green, int red, int speed) {
    if (!can_write_slot()) NATIVE_MENU_PAGE = 1; // Native load slots.
    native_tint(blue, green, red, speed);
}

int __cdecl cancel_load(int sound, int volume, int left, int right) {
    read_record = false;
    if (!can_write_slot()) {
        NATIVE_MENU_PAGE = 3; // Fade out to the title instead of opening Load / Save Options.
        native_tint(0, 0, 0, 6);
    }
    return native_sound(sound, volume, left, right);
}
#undef NATIVE_MENU_PAGE

std::uint32_t __cdecl slot_progress() {
    std::lock_guard lock(world_mutex);
    if (!world.ready || !save_binding_ready()) return native_progress();
    const int tokens = std::clamp(world.count("Pizza Planet Token"), 0, 99);
    // The menu formats bytes 2 and 0. Use the one-based card restored by LoadProgressData.
    const int card = std::min<int>((*record)[0x139], 14) + 1;
    return (tokens << 16) | card;
}

// A complete save is its label length, the label and the 392-byte progress record.
bool valid_slot(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::uint32_t label_size = 0;
    std::error_code error;
    return file.read(reinterpret_cast<char*>(&label_size), sizeof(label_size)) && label_size > 0 && label_size < 256 &&
           std::filesystem::file_size(path, error) == 4 + label_size + 392;
}

GameFile* __cdecl open_slot(const char* filename, const char* mode) {
    if (!save_binding_ready()) return native_open(filename, mode);
    std::string_view name(filename);
    if (name == "Toy200.sav" || name == "Toy299.sav") return native_open(filename, mode); // Settings and controls stay in the game folder.
    if (name.size() != 10 || name.substr(0, 5) != "Toy20" ||
        name[5] < '1' || name[5] > '8' || name.substr(6) != ".sav") return nullptr;
    {
        std::lock_guard lock(world_mutex);
        if (!world.ready) return nullptr;
    }
    const bool reading = std::strcmp(mode, "rb") == 0;
    if (!reading && (!can_write_slot() || std::strcmp(mode, "wb") != 0)) return nullptr;
    const auto& path = slot_paths[name[5] - '1'];
    if (reading) {
        std::error_code error;
        if ((std::filesystem::exists(path, error) && !valid_slot(path)) || error) {
            log("Invalid or incomplete profile save: " + std::string(name));
            return nullptr;
        }
    }
    auto* file = native_open(path.c_str(), mode);
    if (!reading && !file) log("Could not write profile save: " + std::string(name));
    return file;
}

std::size_t __cdecl read_slot(void* destination, std::size_t size, std::size_t count, GameFile* file) {
    if (destination != record) return native_read(destination, size, count, file);
    read_record = false;
    if (size != 1 || count != pending_record.size()) return 0;
    const auto bytes = native_read(pending_record.data(), size, count, file);
    read_record = bytes == pending_record.size();
    return bytes;
}
}

bool install_save_binding(const Game& game, std::string& reason) {
    auto fopen_address = game.address("_fopen");
    native_open = reinterpret_cast<decltype(native_open)>(fopen_address);
    auto writer = game.address("SaveManager::SaveToFile");
    auto menu = game.address("Toy2::TickSaveMenuMachine");
    auto fread_address = game.address("_fread");
    auto progress = game.address("Toy2::ComputeTokenProgress");
    native_progress = reinterpret_cast<decltype(native_progress)>(progress);
    record = &game.at<Record>("SaveManager::g_save0Data");
    native_menu = reinterpret_cast<decltype(native_menu)>(menu);
    native_read = reinterpret_cast<decltype(native_read)>(fread_address);
    if (menu != writer + 0x1b0) return refuse(reason, "Missing native save routines");
    std::uint8_t setup[0x42];
    native_tint = reinterpret_cast<decltype(native_tint)>(original_game_callee(menu + 0x42, setup, sizeof(setup)));
    if (std::memcmp(setup + 0x21, "\x89\x74\x24\x24", 4)) return refuse(reason, "Unrecognized load menu page");
    if (!register_game_call(menu + 0x42, native_tint, open_menu, reason)) return false;

    // The shared load, save and label helpers precede the menu's three inline readers.
    unsigned opens = 0, labels = 0, records = 0;
    for (auto site = writer - 0xb0; site + 5 <= menu + 0xa00; ++site) {
        if (*reinterpret_cast<const unsigned char*>(site) != 0xe8) continue;
        std::int32_t offset;
        std::memcpy(&offset, reinterpret_cast<const void*>(site + 1), sizeof(offset));
        auto target = site + 5 + offset;
        if (target == fopen_address) {
            if (!register_game_call(site, target, open_slot, reason)) return false;
            ++opens;
        } else if (target == progress) {
            if (!register_game_call(site, target, slot_progress, reason)) return false;
            ++labels;
        } else if (target == fread_address && site > menu && *reinterpret_cast<const unsigned char*>(site - 5) == 0x68 &&
                   !std::memcmp(reinterpret_cast<const void*>(site - 4), &record, sizeof(record))) {
            // The load page's Cancel arm stores page zero immediately before playing its sound.
            const auto cancel = site + 0x70;
            std::uint8_t args[27];
            const auto sound = original_game_callee(cancel, args, sizeof(args));
            if (sound != game.address("AudioManager::PlayOneShotSoundGlobal") || std::memcmp(args + 19, "\xc7\x44\x24\x24\0\0\0\0", 8))
                return refuse(reason, "Unrecognized load menu Cancel");
            native_sound = reinterpret_cast<decltype(native_sound)>(sound);
            if (!register_game_call(site, target, read_slot, reason) ||
                !register_game_call(cancel, native_sound, cancel_load, reason)) return false;
            ++records;
        }
    }
    if (opens != 6 || labels != 1 || records != 1) return refuse(reason, "Expected six native player save opens, one save label and one record read");
    return true;
}

bool run_profile_menu(int mode, bool save_loaded, std::string& reason) {
    read_record = false;
    browsing_without_progress = !save_loaded; // Post-level saves call native_menu directly.
    const int selected = native_menu(mode);
    browsing_without_progress = false;
    if (!selected || !read_record) return false; // The native flag alone also accepts a failed fopen.
    std::lock_guard lock(world_mutex);
    if (!world.ready) return false;
    if (!profile_claimed() && !set_game_hooks(GameHooks::gameplay, reason)) return false;
    *record = pending_record; // ShowSaveScreen restores live progress from this record on return.
    return true;
}

bool prepare_save_binding(const std::filesystem::path& profile, std::string& reason) {
    try {
        const auto directory = profile / "saves";
        std::filesystem::create_directories(directory);
        decltype(slot_paths) paths;
        for (std::size_t i = 0; i < paths.size(); ++i) {
            auto path = directory / ("Toy20" + std::to_string(i + 1) + ".sav");
            auto narrow = path.string();
            if (narrow.size() >= 260 || std::filesystem::path(narrow) != path) return refuse(reason, "The profile save path exceeds the game's ANSI path limits");
            paths[i] = std::move(narrow);
        }
        slot_paths.swap(paths);
    } catch (const std::exception& e) {
        return refuse(reason, std::string("Cannot prepare native save directory: ") + e.what());
    }
    return true;
}
}
