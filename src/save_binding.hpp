#pragma once

#include <filesystem>
#include <string>

namespace ap {
struct Game;

// Stage during install_frames on the game thread, before starting the network client.
bool install_save_binding(const Game& game, std::string& reason);

// Call once with the absolute profile directory before publishing world.ready. Success may
// still require returning to title. A disconnect keeps the profile bound until exit.
bool authenticate_save_binding(const std::filesystem::path& profile, std::string& reason);

// Gate every AP gameplay and map hook, including on the first frame after login.
// A preexisting game must return to the title's native progress reset first.
bool save_binding_ready();
}
