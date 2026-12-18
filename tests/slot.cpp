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
using ap::collectibles::toy_levels;

constexpr const char* house = "Andy's House";
constexpr const char* race = "Andy's House - Race Token";

// One location of each family that both fixtures leave off, with the options that turn it on in the solo room.
struct Family { const char* location; Json on; };
const Family families[] = {
    {"Andy's House - Life - Crib", {{"lifesanity", 1}}},
    {"Andy's House - Green Laser", {{"green_laser_sanity", 1}}},
    {"Andy's House - Battery - Andy's Room", {{"batterysanity", 1}}},
    {"Andy's House - Hint Block - Andy's Room Bookshelf", {{"hint_block_sanity", 1}}},
    // Individual coins also need the solo room's bundle size of 1.
    {"Andy's House - Coin - Andy's Room - On Chair", {{"coinsanity", 1}, {"coin_wallet", 0}}},
};

// Coin Bundle checks per level in the mixed room: five coins each, with a final partial bundle. The catalog holds one more.
constexpr int bundle_checks[] = {19, 20, 15, 21, 15, 18, 13, 15, 15, 18};

Id location(const World& w, int file, const char* check) {
    return w.locations.at(std::string(ap::level_name(file)) + " - " + check);
}

// The locations of the solo and mixed-slot fixtures, numbered in order. Mission stars keep their slot_data IDs.
World room(const Json& fixtures, bool mixed) {
    World w;
    w.options = fixtures.at("solo");
    if (mixed) w.options.update(fixtures.at("mixed_changes"));
    w.seed = w.options.at("seed_name");
    auto add = [&](const std::string& name, bool active, Id id = 0) {
        if (!id) id = w.locations.size() + 1;
        w.locations.emplace(name, id);
        if (active) w.active_ids.insert(id);
    };
    for (const auto& toys : toy_levels) {
        std::string prefix = std::string(ap::level_name(toys.file)) + " - ";
        add(prefix + "Hamm's 50 Coins Token", !mixed);
        for (auto token : {"Missing Toys Token", "Race Token", "Hidden Token", "Boss Token"}) add(prefix + token, true);
        for (const auto& toy : toys.toys) add(prefix + toys.item + " - " + toy.place, true);
        for (const auto& part : ap::collectibles::parts) {
            if (part.file != toys.file) continue;
            add(prefix + "Missing " + part.name, true);
            add(prefix + "Give Potato Head His " + part.name, true);
        }
        add(prefix + "Talk to Rex", mixed);
        const int bundles = bundle_checks[toys.file - 1 - toys.file / 3];
        for (int n = 1; n <= bundles + 1; ++n) add(prefix + "Coin Bundle " + std::to_string(n), mixed && n <= bundles);
        for (int n = 1; n <= 6; ++n) add(prefix + "Hamm's Shop - Slot " + std::to_string(n), mixed && n <= 3);
    }
    for (int boss = 3; boss <= 12; boss += 3) {
        add(std::string(ap::level_name(boss)) + " - Defeat Reward 1", true);
        add(std::string(ap::level_name(boss)) + " - Defeat Reward 2", true);
    }
    for (const auto& mission : fixtures.at("mixed_changes").at("missions")) add(mission[3], mixed, mission[5]);
    for (const auto& family : families) add(family.location, false);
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

void token_gate_cases(World linear) {
    linear.options.update(Json{{"pizza_planet_token_pool", 1}, {"bombs_away_token_gate", 1}, {"slime_time_token_gate", 1},
        {"toy_barn_encounter_token_gate", 1}, {"evil_emperor_zurg_token_gate", 1}, {"linear_final_showdown_token_gate", 1}});
    test(linear); // The generator lowers each gate to a one-token pool.
    changed(linear, "/linear_final_showdown_token_gate", 0, "linear_final_showdown_token_gate");
}

void option_cases(World solo, const World& mixed) {
    test(solo);
    test(mixed);
    // Slot data that neither gameplay nor the active location rules read.
    const std::set<std::string> unread = {
        "pizza_planet_token_pool", "omit_airport_infiltration", "omit_elevator_hop", "coinsanity_checks_all_coins",
        "coin_total_per_level", "hamm_shop_price_pressure", "hamm_shop_price_spread", "combine_mission_pools",
        "combined_mission_pool", "combined_missions_required", "filler_replaced_with_traps", "rex_spots",
        "keep_race_givers_home", "skip_cutscenes", "quick_loads", "remembered_shortcuts", "on_screen_item_feed", "omit_souls"};
    for (const auto& [key, value] : solo.options.items()) {
        auto missing = solo;
        missing.options.erase(key);
        const bool read = !unread.count(key) && key.find("_trap_weight") == key.npos && key.find("_mission") == key.npos;
        test(missing, read ? key : "");
    }
    solo.options["organizer_notes"] = {{"language", "da"}, {"build", 42}};
    test(solo);
    changed(solo, "/coinsanity", false, "coinsanity");
    changed(solo, "/skips", "1", "skips");
    changed(solo, "/quieter_jump_scare", 1.0, "quieter_jump_scare");
    changed(solo, "/slime_time_token_gate", 41, "slime_time_token_gate");
    changed(solo, "/goal_conditions", 7, "goal_conditions");
    changed(solo, "/seed_name", "other seed", "seed_name");
    changed(solo, "/starting_levels", 1, "starting_levels");
    changed(solo, "/starting_levels/0", "Bombs Away!", "starting_levels");
    changed(mixed, "/coin_totals/Andy's House", 103, "coin_totals");
    changed(mixed, "/hamm_shop_prices/Andy's House", {1, 2}, "hamm_shop_prices");
    changed(mixed, "/hamm_shop_prices/Elevator Hop/1", 100, "hamm_shop_prices");
    changed(mixed, "/rexsanity", 2, "rexsanity");
    changed(mixed, "/npc_shuffle", 3, "npc_shuffle");
    changed(mixed, "/npc_shuffle", 1, "npc_spots"); // Simple has no hiding spots.
    // The mixed room's Andy's House: Hamm on rex5, Bo Peep at home, Mr. Potato Head on rex4 and Rex on rex3.
    for (const Json& spot : {Json("mt"), Json("race"), Json("rex6"), Json(5)}) {
        changed(mixed, "/npc_spots/Andy's House/hamm", spot, "npc_spots");
    }
    auto cast = mixed;
    auto& placed = cast.options["npc_spots"][house];
    placed.erase("potato");
    test(cast, "npc_spots"); // Mr. Potato Head has no spot.
    placed["race"] = "rex1";
    test(cast, "npc_spots"); // No race giver of Andy's House moves.
    auto more = mixed;
    more.options["npc_spots"]["Bombs Away!"] = Json::object();
    test(more, "npc_spots"); // Every entry is a checked level, so a reader may take them all.
    auto simple = mixed;
    simple.options["npc_shuffle"] = 1;
    for (auto& level : simple.options["npc_spots"]) for (auto& [role, spot] : level.items()) spot = role;
    test(simple); // A shuffle can leave everyone at home.
    for (auto key : {"coin_totals", "hamm_shop_prices", "npc_spots"}) {
        auto partial = mixed;
        partial.options[key].erase("Al's Penthouse");
        test(partial, key);
        partial.options[key]["Al's Pent House"] = 1;
        test(partial, key);
    }
    auto no_shop = solo;
    no_shop.options.update(Json{{"hamm_checks", 0}, {"hamm_missions", 1}, {"combine_mission_pools", 1}});
    for (const auto& level : toy_levels) no_shop.active_ids.erase(location(no_shop, level.file, "Hamm's 50 Coins Token"));
    test(no_shop); // With Hamm's checks off, none of his tokens is active.
    auto music = solo;
    music.options["music_randomizer_mode"] = 1;
    music.options["music_normal_map"] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 17, 19, 0, 20, 21};
    test(music);
    changed(music, "/music_normal_map/0", true, "music_normal_map");
    changed(music, "/music_normal_map", Json::array(), "music_normal_map");

    solo.options.update(Json{{"goal_conditions", 2}, {"pizza_planet_token_pool", 0}, {"final_showdown_token_gate", 99},
        {"bombs_away_token_gate", 20}, {"slime_time_token_gate", 40}, {"toy_barn_encounter_token_gate", 60},
        {"evil_emperor_zurg_token_gate", 80}, {"linear_final_showdown_token_gate", 99}, {"defeated_bosses_required", 1},
        {"starting_levels", {house, "Construction Yard", "Al's Toy Barn", "Elevator Hop", "Airport Infiltration"}},
        {"missing_toy_bundle_size", 5}, {"coinsanity_checks_bundle_size", 25}, {"coinsanity_received_bundle_size", 50},
        {"hamm_shop_price_pressure", 100}, {"hamm_shop_items", 6}, {"filler_replaced_with_traps", 100},
        {"music_randomizer_mode", 3}, {"oops_all_bangers_song", 21}, {"skips", 3}, {"movesanity", 3},
        {"racing_parts_bundle_size", 5}});
    test(solo); // The upper end of the gate, bundle, shop, music, skips and movesanity ranges.
    solo.options["coinsanity_checks_bundle_size"] = 0;
    solo.options["coinsanity_checks_all_coins"] = 1;
    test(solo); // Bundle size 0 adds no Coin Bundle check while Coinsanity is off.
    solo.options["coinsanity"] = 1;
    solo.options["coin_wallet"] = 0;
    for (const auto& level : toy_levels) solo.active_ids.insert(location(solo, level.file, "Coin Bundle 1"));
    test(solo);
}

void mission_cases(const World& mixed) {
    changed(mixed, "/missions/0", {"race", house}, "missions");
    changed(mixed, "/missions/0/1", "Bombs Away!", "missions");
    changed(mixed, "/missions/0/2", "Andy's House - Hamm's Shop - Slot 4", "missions"); // A slot that this room does not sell.
    changed(mixed, "/missions/0/2", "Andy's House - Coin Bundle 2147483647", "missions"); // A name outside the catalog.
    changed(mixed, "/missions/0/2", "Tarmac Trouble - Race Token", "missions");
    const char* reward = "Bombs Away! - Defeat Reward 1"; // An active location outside the mission's level.
    changed(mixed, "/missions/0", {"race", house, race, reward, 0, mixed.locations.at(reward)}, "missions");
    changed(mixed, "/missions/0/3", race, "missions");
    changed(mixed, "/missions/0/4", false, "missions");
    changed(mixed, "/missions/0/5", std::numeric_limits<std::uint64_t>::max(), "missions");
    changed(mixed, "/missions/0/5", 1966220082, "missions");
    changed(mixed, "/missions/0", mixed.options.at("missions")[1], "duplicate");
    changed(mixed, "/mission_required/race", 2.0, "mission_required");
    auto w = mixed;
    w.options["missions"][0].push_back({{"description", "Race challenge"}});
    test(w);
    w.options["race_missions_required"] = 10;
    w.options["mission_required"]["race"] = 3;
    test(w);
    w.options.update(Json{{"combine_mission_pools", 1}, {"race_mission_pool", 1}, {"combined_mission_pool", 3},
        {"combined_missions_required", 55}, {"mission_required", {{"combined", 3}}}});
    test(w); // mission_required can hold one combined count.

    w.options["hamm_missions"] = 1;
    w.options["combined_mission_pool"] = 4;
    w.options["mission_required"]["combined"] = 4;
    w.options["hamm_shop_price_spread"] = 1;
    w.options["hamm_shop_prices"][house] = {65, 65, 1};
    std::string slot = "Andy's House - Hamm's Shop - Slot 2";
    w.options["missions"].push_back({"hamm", house, slot, slot, 1, w.locations.at(slot)});
    test(w); // A shop slot is both the underlying check and its star.
    w.options["coin_total_per_level"] = 2;
    w.options["coin_totals"][house] = 1;
    w.options["hamm_shop_prices"][house] = {1, 1, 1};
    slot = "Andy's House - Hamm's Shop - Slot 3";
    w.options["missions"][3] = {"hamm", house, slot, slot, 1, w.locations.at(slot)};
    test(w); // A coin total of 1, with prices of 1.
}

void id_cases(const World& solo, const World& mixed) {
    auto w = mixed;
    w.active_ids.erase(w.locations.at(race));
    test(w, "missions"); // A mission's check is an active location.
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
        const Id id = w.locations.at(family.location);
        w.active_ids.insert(id);
        test(w, family.location);
        w.options.update(family.on);
        test(w); // The location is active exactly when its options are on.
        w.active_ids.erase(id);
        test(w, family.location);
    }
    w = solo;
    w.options["rexsanity"] = 1;
    for (const auto& level : toy_levels) w.active_ids.insert(location(w, level.file, "Talk to Rex"));
    test(w); // Rexsanity has every Talk to Rex check.
}
} // namespace

int main(int argc, char** argv) {
    std::ifstream stream(argc > 1 ? argv[1] : "tests/fixtures/slot-data.json");
    Json fixtures = Json::parse(stream);
    auto solo = room(fixtures, false), mixed = room(fixtures, true);
    option_cases(solo, mixed);
    token_gate_cases(mixed);
    mission_cases(mixed);
    id_cases(solo, mixed);
}
