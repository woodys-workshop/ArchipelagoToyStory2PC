#pragma once

#include <filesystem>
#include <string>

namespace ap {
struct Game;

// Stage the profile's native slot redirects on the game thread.
bool install_save_binding(const Game& game, std::string& reason);

// The title browser only allows saving when native progress belongs to the claimed game.
bool run_profile_menu(int mode, bool save_loaded, std::string& reason);
// The game thread accepted Start AP or loaded a complete AP player record.
bool profile_claimed();

// Prepare the profile's save directory before the worker publishes world.ready.
bool prepare_save_binding(const std::filesystem::path& profile, std::string& reason);

// The game thread selected AP play or opened the authenticated profile's Load Game screen.
bool save_binding_ready();
}
