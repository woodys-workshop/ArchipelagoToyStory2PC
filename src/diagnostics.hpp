#pragma once

namespace ap {
struct Game;
struct World;

void trace_game_progress(const Game& game, const World& state, int file);
}
