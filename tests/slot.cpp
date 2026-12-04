#include "../src/slot.hpp"
#include "../src/collectible_map.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using ap::Id;
using ap::Json;
using ap::World;

constexpr const char* house = "Andy's House";
constexpr const char* race = "Andy's House - Race Token";

// DataPackage entries used by the default solo and mixed-slot fixtures.
struct Level {
    const char* name;
    int bundle_checks;
    Id hamm, rex;
    const char* part;
};
constexpr Level levels[] = {
    {house, 19, 1966212165, 1966212187, "Ear"},
    {"Andy's Neighborhood", 20, 1966212287, 1966212304, nullptr},
    {"Construction Yard", 15, 1966212383, 1966212402, "Eye"},
    {"Alleys and Gullies", 21, 1966212506, 1966212525, nullptr},
    {"Al's Toy Barn", 15, 1966212600, 1966212619, "Arm"},
    {"Al's Space Land", 18, 1966212709, 1966212726, nullptr},
    {"Elevator Hop", 13, 1966212796, 1966212809, "Foot"},
    {"Al's Penthouse", 15, 1966212882, 1966212901, nullptr},
    {"Airport Infiltration", 15, 1966212976, 1966212992, "Mouth"},
    {"Tarmac Trouble", 18, 1966213081, 1966213098, nullptr},
};

// One location of each family that both fixtures leave off, with the options that turn it on in the solo room.
struct Family { const char* location; Id id; Json on; };
const Family families[] = {
    {"Andy's House - Life - Crib", 1966212177, {{"lifesanity", 1}}},
    {"Andy's House - Green Laser", 1966212180, {{"green_laser_sanity", 1}}},
    {"Andy's House - Battery - Andy's Room", 1966212181, {{"batterysanity", 1}}},
    {"Andy's House - Hint Block - Andy's Room Bookshelf", 1966213099, {{"hint_block_sanity", 1}}},
    // Individual coins also need the solo room's bundle size of 1.
    {"Andy's House - Coin - Andy's Room - On Chair", 1966217073, {{"coinsanity", 1}, {"coin_wallet", 0}}},
};

World room(const Json& fixtures, bool mixed) {
    World w;
    w.options = fixtures.at("solo");
    if (mixed) w.options.update(fixtures.at("mixed_changes"));
    w.seed = w.options.at("seed_name");
    auto add = [&](const std::string& name, Id id, bool active) {
        w.locations.emplace(name, id);
        if (active) w.active_ids.insert(id);
    };
    for (const auto& toys : ap::collectibles::toy_levels) {
        const int index = toys.file - 1 - toys.file / 3;
        const auto& level = levels[index];
        const Id bundle = 1966214073 + index * 110, shop = 1966219072 + index * 10;
        std::string prefix = std::string(level.name) + " - ";
        add(prefix + "Hamm's 50 Coins Token", level.hamm, !mixed);
        Id id = level.hamm + 1;
        for (auto token : {"Missing Toys Token", "Race Token", "Hidden Token", "Boss Token"}) add(prefix + token, id++, true);
        for (const auto& toy : toys.toys) add(prefix + toys.item + " - " + toy.place, id++, true);
        if (level.part) {
            add(prefix + "Missing " + level.part, id++, true);
            add(prefix + "Give Potato Head His " + level.part, id, true);
        }
        add(prefix + "Talk to Rex", level.rex, mixed);
        for (int n = 0; n < level.bundle_checks; ++n) add(prefix + "Coin Bundle " + std::to_string(n + 1), bundle + n, mixed);
        for (int n = 0; n < 6; ++n) add(prefix + "Hamm's Shop - Slot " + std::to_string(n + 1), shop + n, mixed && n < 3);
    }
    const ap::Names bosses = {{"Bombs Away!", 1966212305}, {"Slime Time", 1966212526},
                              {"Toy Barn Encounter", 1966212727}, {"The Evil Emperor Zurg", 1966212902}};
    for (const auto& [boss, id] : bosses) {
        add(boss + " - Defeat Reward 1", id, true);
        add(boss + " - Defeat Reward 2", id + 1, true);
    }
    for (const auto& mission : fixtures.at("mixed_changes").at("missions")) add(mission[3], mission[5], mixed);
    for (const auto& family : families) add(family.location, family.id, false);
    if (w.active_ids.size() != (mixed ? 320 : 118)) throw std::runtime_error("incomplete generated room fixture");
    return w;
}

void test(const World& w, const std::string& expected_error = {}) {
    std::string reason = "previous error";
    bool valid = ap::validate_slot(w, reason);
    if (valid != expected_error.empty() || (valid && !reason.empty()) || reason.find(expected_error) == reason.npos) {
        std::cerr << "Expected " << (expected_error.empty() ? "a valid slot" : "error containing " + expected_error)
                  << ", got " << (valid ? "a valid slot" : reason) << '\n';
        std::exit(1);
    }
}

void changed(World w, const char* path, Json value, const std::string& error) {
    w.options.at(Json::json_pointer(path)) = std::move(value);
    test(w, error);
}

void token_gate_cases(World open, World linear) {
    open.options.update(Json{{"pizza_planet_token_pool", 1}, {"final_showdown_token_gate", 1}});
    test(open);
    changed(open, "/slime_time_token_gate", 1, "slime_time_token_gate"); // Inactive gates keep their YAML ranges.

    linear.options.update(Json{{"pizza_planet_token_pool", 1}, {"bombs_away_token_gate", 1}, {"slime_time_token_gate", 1},
        {"toy_barn_encounter_token_gate", 1}, {"evil_emperor_zurg_token_gate", 1}, {"linear_final_showdown_token_gate", 1}});
    test(linear);
    changed(linear, "/linear_final_showdown_token_gate", 0, "linear_final_showdown_token_gate");
    changed(linear, "/slime_time_token_gate", 2, "exceeds pizza_planet_token_pool");
    changed(linear, "/pizza_planet_token_pool", 2, "slime_time_token_gate"); // A below-minimum gate must equal the pool.
}

void option_cases(World solo, const World& mixed) {
    test(solo);
    test(mixed);
    auto legacy = solo;
    legacy.options.erase("omit_souls");
    changed(legacy, "/on_screen_item_feed", 0, {});
    for (const auto& [key, value] : legacy.options.items()) {
        auto missing = solo;
        missing.options.erase(key);
        test(missing, key);
    }
    solo.options["organizer_notes"] = {{"language", "da"}, {"build", 42}};
    test(solo);
    changed(solo, "/coinsanity", false, "coinsanity");
    changed(solo, "/skips", "1", "skips");
    changed(solo, "/quieter_jump_scare", 1.0, "quieter_jump_scare");
    changed(solo, "/missing_toy_bundle_size", 2, "missing_toy_bundle_size");
    changed(solo, "/slime_time_token_gate", 41, "slime_time_token_gate");
    changed(solo, "/goal_conditions", 7, "goal_conditions");
    changed(solo, "/final_showdown_token_gate", 32, "final_showdown_token_gate");
    changed(solo, "/coin_wallet", 0, "coin_wallet");
    changed(solo, "/coinsanity_checks_bundle_size", 0, "coinsanity_checks_all_coins");
    changed(solo, "/extra_battery_capacity", 1, "progressive_battery_capacity");
    changed(solo, "/seed_name", "other seed", "seed_name");
    changed(solo, "/starting_levels", 1, "starting_levels");
    changed(solo, "/starting_levels", Json::array(), "starting_levels");
    changed(solo, "/starting_levels", {house, house}, "starting_levels");
    changed(solo, "/starting_levels/0", "Bombs Away!", "starting_levels");
    changed(mixed, "/starting_levels/1", "Tarmac Trouble", "starting_levels");
    changed(mixed, "/coin_totals/Andy's House", 103, "coin_totals");
    changed(mixed, "/hamm_shop_prices/Andy's House", {1, 2}, "hamm_shop_prices");
    changed(mixed, "/hamm_shop_prices/Elevator Hop/1", 64, "hamm_shop_prices");
    changed(mixed, "/rex_spots/Andy's House", 0, "rex_spots");
    for (auto key : {"coin_totals", "hamm_shop_prices", "rex_spots"}) {
        auto partial = mixed;
        partial.options[key].erase("Al's Penthouse");
        test(partial, key);
        partial.options[key]["Al's Pent House"] = 1;
        test(partial, key);
    }
    auto no_shop = solo;
    no_shop.options.update(Json{{"hamm_checks", 0}, {"hamm_missions", 1}, {"combine_mission_pools", 1}});
    for (const auto& level : levels) no_shop.active_ids.erase(level.hamm);
    test(no_shop); // Hamm contributes no missions when his checks are off, even with missions enabled.
    auto music = solo;
    music.options["music_randomizer_mode"] = 1;
    music.options["music_normal_map"] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 17, 19, 0, 20, 21};
    test(music);
    changed(music, "/music_normal_map/17", 7, "music_normal_map");
    changed(music, "/music_normal_map/0", 21, "music_normal_map");
    changed(music, "/music_normal_map/0", true, "music_normal_map");
    changed(music, "/music_normal_map", Json::array(), "music_normal_map");

    solo.options.update(Json{{"goal_conditions", 2}, {"pizza_planet_token_pool", 0}, {"final_showdown_token_gate", 99},
        {"bombs_away_token_gate", 20}, {"slime_time_token_gate", 40}, {"toy_barn_encounter_token_gate", 60},
        {"evil_emperor_zurg_token_gate", 80}, {"linear_final_showdown_token_gate", 99}, {"defeated_bosses_required", 1},
        {"starting_levels", {house, "Construction Yard", "Al's Toy Barn", "Elevator Hop", "Airport Infiltration"}},
        {"missing_toy_bundle_size", 5}, {"coinsanity_checks_bundle_size", 25}, {"coinsanity_received_bundle_size", 50},
        {"hamm_shop_price_pressure", 100}, {"hamm_shop_items", 6}, {"filler_replaced_with_traps", 100},
        {"music_randomizer_mode", 3}, {"oops_all_bangers_song", 21}, {"skips", 3}, {"movesanity", 3}});
    test(solo); // Token-free Open goal; none of these token gates is active.
    changed(solo, "/omit_airport_infiltration", 1, "starting_levels");
    solo.options["coinsanity_checks_bundle_size"] = 0;
    solo.options["coinsanity_checks_all_coins"] = 1;
    test(solo); // The all-coins sentinel also applies with Coinsanity off.
    solo.options["coinsanity"] = 1;
    solo.options["coin_wallet"] = 0;
    for (const auto& level : levels) solo.active_ids.insert(solo.locations.at(std::string(level.name) + " - Coin Bundle 1"));
    test(solo);
}

void mission_cases(const World& mixed) {
    changed(mixed, "/missions/0", {"race", house}, "missions");
    changed(mixed, "/missions/0/0", "unknown", "missions");
    changed(mixed, "/missions/0/1", "Tarmac Trouble", "missions");
    changed(mixed, "/missions/0/2", "Andy's House - Hidden Token", "missions");
    changed(mixed, "/missions/0/3", race, "missions");
    changed(mixed, "/missions/0/4", false, "missions");
    changed(mixed, "/missions/0/5", std::numeric_limits<std::uint64_t>::max(), "missions");
    changed(mixed, "/missions/0/5", 1966220082, "missions");
    changed(mixed, "/missions/0", mixed.options.at("missions")[1], "duplicate");
    changed(mixed, "/mission_required", {{"combined", 2}}, "mission_required");
    changed(mixed, "/mission_required/race", 2.0, "mission_required");
    changed(mixed, "/mission_required/race", 4, "mission_required");
    changed(mixed, "/race_missions", 0, "missions");
    auto w = mixed;
    w.options["missions"][0].push_back({{"description", "Race challenge"}});
    test(w);
    w.options["race_missions_required"] = 10;
    w.options["mission_required"]["race"] = 3;
    test(w); // The resolved requirement is clamped; the raw option is still 10.
    w.options.update(Json{{"combine_mission_pools", 1}, {"race_mission_pool", 1}, {"combined_mission_pool", 3},
        {"combined_missions_required", 55}, {"mission_required", {{"combined", 3}}}});
    test(w); // The combined draw ignores the category's individual pool size.
    changed(w, "/mission_required", {{"combined", 3}, {"race", 1}}, "mission_required");

    w.options["hamm_missions"] = 1;
    w.options["combined_mission_pool"] = 4;
    w.options["mission_required"]["combined"] = 4;
    w.options["hamm_shop_price_spread"] = 1;
    w.options["hamm_shop_prices"][house] = {65, 65, 1};
    std::string slot = "Andy's House - Hamm's Shop - Slot 2";
    w.options["missions"].push_back({"hamm", house, slot, slot, 1, w.locations.at(slot)});
    test(w); // The last dearest shop slot is both the underlying check and its star.
    changed(w, "/missions/3/4", 0, "shop flag");
    w.options["coin_total_per_level"] = 2;
    w.options["coin_totals"][house] = 1;
    w.options["hamm_shop_prices"][house] = {1, 1, 1};
    slot = "Andy's House - Hamm's Shop - Slot 3";
    w.options["missions"][3] = {"hamm", house, slot, slot, 1, w.locations.at(slot)};
    test(w); // A random one-coin wallet can satisfy every stock threshold simultaneously.
}

void id_cases(const World& solo, const World& mixed) {
    auto w = mixed;
    w.active_ids.erase(w.locations.at(race));
    test(w, "active location IDs"); // A mission's base check is active like any other.
    w = mixed;
    w.active_ids.erase(w.options.at("missions")[0][5].get<Id>());
    test(w, "missions");
    w = solo;
    w.active_ids.insert(12345);
    test(w, "active location IDs");
    w = solo;
    w.active_ids.erase(w.locations.at("Construction Yard - Race Token"));
    test(w, "active location IDs");
    for (const auto& family : families) {
        w = solo;
        w.active_ids.insert(family.id);
        test(w, family.location);
        w.options.update(family.on);
        test(w); // The location is active exactly when its options are on.
        w.active_ids.erase(family.id);
        test(w, family.location);
    }
    w = solo;
    w.options["rexsanity"] = 1;
    for (const auto& level : levels) w.active_ids.insert(level.rex);
    test(w); // Normal Rexsanity has every Talk to Rex check and no hiding spots.
}
} // namespace

int main(int argc, char** argv) {
    std::ifstream stream(argc > 1 ? argv[1] : "tests/fixtures/slot-data.json");
    Json fixtures = Json::parse(stream);
    auto solo = room(fixtures, false), mixed = room(fixtures, true);
    option_cases(solo, mixed);
    token_gate_cases(solo, mixed);
    mission_cases(mixed);
    id_cases(solo, mixed);
}
