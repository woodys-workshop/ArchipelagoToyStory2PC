#include "diagnostics.hpp"
#include "api.hpp"

#include <tuple>

namespace ap {
void trace_game_progress(const Game& game, const World& state, int file) {
    if (!state.ready || state.option("turn_debug_off")) return;
    std::tuple now{file, state.online, state.checked_ids.size(), state.pending_ids.size(), state.receipts.size(), state.finished};
    static decltype(now) previous; // No caller passes file 0, so the first sample is logged.
    if (now == previous) return;
    previous = now;
    const auto name = file == 16 ? std::string_view("Level Select") : level_name(file);
    log("Game: " + game.region + ", " + std::string(name) + (state.online ? ", online" : ", offline") +
        ", checks=" + std::to_string(state.checked_ids.size()) + ", pending=" + std::to_string(state.pending_ids.size()) +
        ", received=" + std::to_string(state.receipts.size()) + (state.finished ? ", goal reached" : ""));
}
}
