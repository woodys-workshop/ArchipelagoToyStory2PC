#pragma once

#include "api.hpp"

namespace ap {
struct MissionProgress {
    explicit MissionProgress(const World& state);
    // A category shows its checked missions; the combined tally includes extra stars.
    std::string tally(const std::string& category, int required) const;
    int completed = 0, extra_stars = 0, missing_stars = 0;

private:
    std::map<std::string, int> completed_by_category;
};

// World::check(name) calls this for a level-qualified event before filtering inactive IDs.
// An ordinary mission queues its active star ID. Hamm's shop slot holds the star itself.
void mission_event(World& state, std::string_view underlying);

// The star location of the ordinary mission on this check, or 0.
Id mission_star_for_event(const World& state, std::string_view underlying);

// Class-only offers hide the randomized item name even when a private scout returns it.
bool reveal_npc_item(const World& state, std::string_view location);

// Records the scene, pays Mission Stars for checks made elsewhere, then publishes the tracker tab.
// Requires a ready world. The level selector runs outside gameplay frames; pass its native file number (16) there.
void publish_tracker_tab(World& state, int file);
}
