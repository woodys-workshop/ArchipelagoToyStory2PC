#include "save_binding.hpp"
#include "api.hpp"
#include "hooks.hpp"

#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace ap {
namespace {
// A stream belongs to the executable's VC6 runtime, not the ASI's CRT.
struct GameFile;
GameFile* (__cdecl *native_open)(const char*, const char*);
void (__cdecl *native_load)(void*);
void (__cdecl *native_set_ratio)();
std::uint32_t (__cdecl *native_progress)();
const std::uint8_t* saved_story_index;
const int* demo_mode;
const int* attract_timer;

std::mutex binding_mutex;
std::array<std::string, 8> slot_paths;
bool bound = false;
bool clean_title = false;
std::atomic<bool> ready{false};
bool unbound_save = false; // Game thread, from the save button through the writer's fopen.
std::array<bool, 8> unbound_label{}; // Game thread: the menu last read this slot's label without the bound profile.

std::uint32_t __cdecl slot_progress() {
    std::lock_guard lock(world_mutex);
    unbound_save = !ready.load() || !world.ready;
    if (unbound_save) return native_progress();
    const int tokens = std::clamp(world.count("Pizza Planet Token"), 0, 99);
    // The menu formats bytes 2 and 0. Use the one-based card restored by LoadProgressData.
    const int card = std::min<int>(*saved_story_index, 14) + 1;
    return (tokens << 16) | card;
}

void __cdecl load_title_progress(void* save) {
    native_load(save);
    std::lock_guard lock(binding_mutex);
    clean_title = *attract_timer < 0;
    ready.store(clean_title && bound);
}

void __cdecl enter_level() {
    {
        std::scoped_lock lock(binding_mutex, world_mutex);
        clean_title = false;
        if (!world.ready || *demo_mode || *attract_timer >= 0) ready.store(false);
    }
    native_set_ratio();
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
    std::string_view name(filename);
    if (name == "Toy200.sav" || name == "Toy299.sav") return native_open(filename, mode); // Settings and controls stay in the game folder.
    if (name.size() != 10 || name.substr(0, 5) != "Toy20" ||
        name[5] < '1' || name[5] > '8' || name.substr(6) != ".sav") return nullptr;
    const int slot = name[5] - '1';
    const bool reading = std::strcmp(mode, "rb") == 0;
    bool unbound = !ready.load();
    if (!unbound) {
        std::lock_guard lock(world_mutex);
        unbound = !world.ready;
    }
    if (reading) unbound_label[slot] = unbound;
    if (unbound) return nullptr;

    const auto& path = slot_paths[slot];
    if (!reading && unbound_label[slot]) log("Profile save refused: this menu was opened before the client connected. Reopen it to save.");
    if (!reading && (unbound_save || unbound_label[slot] || std::strcmp(mode, "wb") != 0)) return nullptr;
    if (reading && std::filesystem::exists(path) && !valid_slot(path)) {
        log("Invalid or incomplete profile save: " + std::string(name));
        return nullptr;
    }
    auto* file = native_open(path.c_str(), mode);
    if (!reading && !file) log("Could not write profile save: " + std::string(name));
    return file;
}
}

bool install_save_binding(const Game& game, std::string& reason) {
    auto fopen_address = game.address("_fopen");
    native_open = reinterpret_cast<decltype(native_open)>(fopen_address);
    auto enter = game.address("Toy2::EnterLevel");
    native_load = reinterpret_cast<decltype(native_load)>(game.address("SaveManager::LoadProgressData"));
    native_set_ratio = reinterpret_cast<decltype(native_set_ratio)>(game.address("Renderer::SetVirtualRatioTo54"));
    demo_mode = reinterpret_cast<const int*>(game.address("Toy2::g_demoMode"));
    attract_timer = reinterpret_cast<const int*>(game.address("Toy2::g_attractModeTimer"));
    auto writer = game.address("SaveManager::SaveToFile");
    auto menu = game.address("Toy2::TickSaveMenuMachine");
    auto progress = game.address("Toy2::ComputeTokenProgress");
    native_progress = reinterpret_cast<decltype(native_progress)>(progress);
    saved_story_index = &game.at<std::uint8_t[392]>("SaveManager::g_save0Data")[0x139];
    auto run = game.address("Toy2::Run");
    if (menu != writer + 0x1b0) return refuse(reason, "Missing native save routines");

    // The shared load, save and label helpers precede the menu's three inline readers.
    unsigned opens = 0, labels = 0;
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
        }
    }
    if (opens != 6 || labels != 1) return refuse(reason, "Expected six native player save opens and one save label");
    if (!register_game_call(run + 0x105, native_load, load_title_progress, reason) ||
        !register_game_call(enter + 0x1b, native_set_ratio, enter_level, reason)) return false;

    // A late install on Start Game is safe. Continue Game can hold an ordinary slot.
    clean_title = game.at<std::int16_t>("Toy2::g_pastInitialBoot") != 0 && game.file() == 0 && game.at<int>("Toy2::g_saveLoaded") == 0;
    return true;
}

bool authenticate_save_binding(const std::filesystem::path& profile, std::string& reason) {
    std::lock_guard lock(binding_mutex);
    auto directory = profile / "saves";
    try {
        std::filesystem::create_directories(directory);
        for (std::size_t i = 0; i < slot_paths.size(); ++i) {
            auto path = directory / ("Toy20" + std::to_string(i + 1) + ".sav");
            auto narrow = path.string();
            if (narrow.size() >= MAX_PATH || std::filesystem::path(narrow) != path) return refuse(reason, "The profile save path exceeds the game's ANSI path limits");
            slot_paths[i] = std::move(narrow);
        }
    } catch (const std::exception& e) {
        return refuse(reason, std::string("Cannot prepare native save directory: ") + e.what());
    }
    bound = true;
    ready.store(clean_title);
    if (!clean_title) log("Profile saves become available at the title screen. If a game is already running, restart the game.");
    return true;
}

bool save_binding_ready() {
    return ready.load();
}
}
