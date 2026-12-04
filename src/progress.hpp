#pragma once

#include <cstdint>
#include <string>

namespace ap {
struct Game;
struct World;
enum class ConnectionMode;

// What Prospector Showdown requires in Open mode, indexed by the goal_conditions option.
enum GoalCondition { goal_tokens = 1, goal_bosses = 2, goal_unlock = 4 };
inline constexpr int goal_conditions[] = {goal_tokens, goal_bosses, goal_unlock, goal_tokens | goal_bosses,
                                          goal_tokens | goal_unlock, goal_bosses | goal_unlock,
                                          goal_tokens | goal_bosses | goal_unlock};

// Takes the PC file number. Boss souls gate the encounter separately from map access.
bool level_accessible(const World& state, int file);
// Before a native gameplay update of a locked level. An existing transition keeps its own countdown.
void eject_locked_level(Game& game);
bool install_title_display(Game& game, std::string& reason);
bool install_profile_menu(Game& game, std::string& reason);
bool install_progress_display(Game& game, std::string& reason);
void set_title_connection(ConnectionMode mode);

// For a ready world in the selector, before it reads the starting story index. Returns its packed menu progress:
// bits 0-7: last navigable story index; 8-15: tokens needed there; 16-23: tokens held.
std::uint32_t progress_map(Game&, World&);
}
