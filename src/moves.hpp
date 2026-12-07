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

struct MoviePlayer {
    std::uintptr_t transition;
    int* mpeg_disabled;
    int (*by_id)(int);
};
// Empty unless the live movie path matches the regional original or recognized Fix and LiveSplit edits.
MoviePlayer original_movie_player(std::uintptr_t unlock);
MoviePlayer movie_player_in_transition(std::uintptr_t transition);

bool install_move_hooks(Game&, std::string& reason);
// A failed restoration write keeps the gate owned for the next teardown attempt.
void stop_moves();

// Call with world_mutex held when the map confirms an accessible level, before its native movie and entry.
void moves_map_enter(World&, int file);

// Game thread with world_mutex held and world.ready. Includes an unspent receipt or Zurg's remaining film.
bool movie_trap_pending(World&);

// Notify after the worker durably saves this exact profile snapshot. No game access or world_mutex needed.
void moves_committed(const World& saved);
}
