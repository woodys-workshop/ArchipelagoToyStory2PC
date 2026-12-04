#pragma once

#include <filesystem>
#include <string>

namespace ap {
struct Game;

// Stage the profile's native slot redirects on the game thread.
bool install_save_binding(const Game& game, std::string& reason);

// Run the native title's Load / Save Options with a clean temporary record until an AP slot is claimed.
bool run_profile_menu(int mode, bool claimed, std::string& reason);

// Prepare all eight slot paths before the worker publishes world.ready.
bool prepare_save_binding(const std::filesystem::path& profile, std::string& reason);

// The game thread selected AP play or opened the authenticated profile's Load Game screen.
bool save_binding_ready();
}
