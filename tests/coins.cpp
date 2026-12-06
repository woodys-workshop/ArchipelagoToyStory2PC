#include "../src/coins.cpp"
#include "../src/state.hpp"

#include <cassert>

namespace ap {
int Game::file() const { std::abort(); }
std::uintptr_t Game::address(std::string_view) const { std::abort(); }
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { std::abort(); }
bool coinlog_enabled() { return false; }
void log(std::string_view, std::string_view) { std::abort(); }
void moves_committed(const World&) { std::abort(); }
}

void test_received_wallet() {
    using namespace ap;
    bind_level(coin_map::levels[6]); // Elevator Hop has 63 physical sources.
    World state;
    state.inventory["Coin Bundle - Andy's House"] = 5;
    auto& received = state.inventory["Coin Bundle - Elevator Hop"];
    Sources physical;
    for (int i = 1; i <= level.map->sources; ++i) physical.set(i);

    constexpr struct { int check_size, received_size, total, bundles_to_fill; } cases[] = {
        {1, 5, 63, 13}, {25, 1, 99, 99}, {0, 50, 99, 2}, {0, 50, 1, 1},
    };
    for (const auto& c : cases) {
        tick.bundle_size = c.check_size;
        tick.cap = c.total;
        state.options["coinsanity_received_bundle_size"] = c.received_size;
        received = 0;
        assert(wallet(state, physical) == 0);
        received = c.bundles_to_fill - 1;
        assert(wallet(state, physical) == received * c.received_size);
        for (int n : {c.bundles_to_fill, c.bundles_to_fill + 1, static_cast<int>(max_history)}) {
            received = n;
            assert(wallet(state, physical) == c.total);
        }
    }
}

void test_final_partial_bundle() {
    using namespace ap;
    constexpr Id last_bundle = 1966214091; // Andy's House: 93 coins in bundles of five make 19 checks.
    World state;
    state.ready = true;
    for (Id id = last_bundle - 18; id <= last_bundle; ++id) state.active_ids.insert(id);
    state.checked_ids = state.active_ids;
    state.checked_ids.erase(last_bundle);
    bind_level(coin_map::levels[0]);
    tick = {};
    tick.bundle_size = 5;
    for (int source = 1; source <= 92; ++source) {
        tick.owned.set(source);
        state.local["coins"]["0:" + std::to_string(source)] = 1;
    }
    tick.earned.set(92);
    report_coins(state);
    assert(state.pending_ids.empty());
    tick.earned.set(93);
    report_coins(state);
    assert(state.pending_ids == std::set<Id>{last_bundle});
    assert(state.local.at("coins").size() == 93 && state.local.at("coins").at("0:93") == 1);
}

void test_all_coins() {
    using namespace ap;
    bind_level(coin_map::levels[3]); // Alleys has 103 physical sources and a 99-coin wallet.
    World state;
    state.ready = true;
    state.active_ids = {level.bundles + 1};
    state.options["coinsanity_received_bundle_size"] = 50;
    state.inventory[level.bundle_item] = 3;
    tick = {};
    tick.bundle_size = 0;
    for (int i = 1; i <= 103; ++i) {
        if (i >= 88 && i <= 90) tick.present.set(i);
        else tick.owned.set(i);
    }
    assert(wallet(state, tick.owned) == 99);
    PickupTable table{};
    for (int i = 0; i < 3; ++i) {
        report_coins(state);
        assert(state.pending_ids.empty());
        table.records[18 + i].y = hidden; // Floor 3 Windowsills, second zipline, in PC DAT order.
        ground_events(table);
        assert(tick.earned[88 + i] && tick.earned.count() == static_cast<std::size_t>(i + 1));
    }
    report_coins(state);
    assert(state.pending_ids == state.active_ids && state.local.at("coins").size() == 3);
    tick.bundle_size = -1;
    assert(current_balance() == 99); // Coinsanity off counts the same physical sources up to the wallet cap.
}

int main() {
    test_received_wallet();
    test_final_partial_bundle();
    test_all_coins();
}
