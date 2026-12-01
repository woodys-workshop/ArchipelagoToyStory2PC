#pragma once

#include "api.hpp"

namespace ap {
namespace move_effects {
inline constexpr char journal[] = "move_effects", saved_lives[] = "move_lives", saved_health[] = "move_health";
inline constexpr const char* names[] = {
    "Freeze Buzz Trap", "Damage Buzz Trap", "Cutscene Trap", "Invincible Enemies Trap", "Narrow Vision Trap",
    "Dizzy Buzz", "Eject Buzz Trap", "No Time to Lose Trap", "WHOA! Trap", "Buzz Is Hearing Voices Trap", "Jump Scare Trap",
    "1 Life", "Extra Battery", "Invincible Buzz", "Buzz Quip",
};
}

// Register on the game thread before networking starts.
bool install_move_hooks(Game&, std::string& reason);

// Call with world_mutex after the map confirms an accessible level (file 1-15) for a ready,
// save-bound world, before its native movie/entry.
void moves_map_enter(World&, int file);

// Game thread with world_mutex held and world.ready. Includes an unspent receipt or Zurg's remaining film.
bool movie_trap_pending(World&);

// Notify after the worker durably saves this exact profile snapshot. No game access or world_mutex needed.
void moves_committed(const World& saved);
}
