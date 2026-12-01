#include "../src/collectibles.cpp"

#include <cassert>

namespace ap {
static PickupTable table{};
int Game::file() const { return 2; }
std::uintptr_t Game::address(std::string_view name) const {
    assert(name == "Toy2::Collectables::g_pickupTable");
    return reinterpret_cast<std::uintptr_t>(&table);
}
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { std::abort(); }
bool save_binding_ready() { return true; }
void moves_committed(const World&) { std::abort(); }
}

// A Lifesanity pickup reports its check and takes the category that grants no native life.
int main() {
    using namespace ap;
    constexpr Id swing = 1966212297;
    Game target;
    game = &target;
    World state;
    state.ready = true;
    state.active_ids = {swing};
    state.locations = {{"Andy's Neighborhood - Life - Top of Swing", swing}};
    table.count = 1;
    table.records[0].link = 58;
    native_classify = [](int link) { return link == 58 ? 3 : 0; };
    visit.file = target.file();
    bind_checks(state);
    assert(classify_touch(58) == 3); // Outside an AP update the native life category passes through.
    visit.in_frame = true;
    assert(classify_touch(58) == check_only);
    collectibles_frame(target, state, true);
    assert(state.pending_ids == std::set<Id>{swing});
    assert(classify_touch(58) == 3);
}
