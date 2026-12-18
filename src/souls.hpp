#pragma once

#include "api.hpp"
#include "level_records.hpp"

namespace ap {
// Install before the first gameplay update. Boss arenas remain playable while their scripts wait.
bool install_soul_hooks(Game& game, std::string& reason);
bool boss_souls_ready(const World& state, int file);
int missing_final_souls(const World& state);
// NPC Shuffle. forget_npcs clears the record of moved NPCs at every level entry. For a ready world place_npcs then
// moves the entered level's NPCs to their spots of npc_spots, after the game has set the level's countdowns.
void forget_npcs();
void place_npcs(Game& game, const World& state);
// Moves a pickup with its model. A record that is not shown stays hidden.
void move_pickup(Game& game, PickupRecord& record, Point to);
}
