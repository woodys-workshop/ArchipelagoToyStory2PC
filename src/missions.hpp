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

// Class-only offers hide the randomized item name even when a private scout returns it.
bool reveal_npc_item(const World& state, std::string_view location);

// Also records the scene and queues the Mission Star of every checked mission. Requires a ready world.
void publish_tracker_tab(World& state, int file);
}
