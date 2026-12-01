#include "slot.hpp"
#include "progress.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace ap {
namespace {
struct Level {
    const char* name;
    int physical_coins;
    const char* part;
};

constexpr Level levels[] = {
    {"Andy's House", 93, "Ear"}, {"Andy's Neighborhood", 99, nullptr},
    {"Construction Yard", 72, "Eye"}, {"Alleys and Gullies", 103, nullptr},
    {"Al's Toy Barn", 71, "Arm"}, {"Al's Space Land", 89, nullptr},
    {"Elevator Hop", 63, "Foot"}, {"Al's Penthouse", 72, nullptr},
    {"Airport Infiltration", 72, "Mouth"}, {"Tarmac Trouble", 88, nullptr},
};

const Level* find_level(const Json& name) {
    for (const auto& level : levels) {
        if (name == level.name) return &level;
    }
    return nullptr;
}

struct Category { const char* key; const char* check; int capacity; };
constexpr Category categories[] = {
    {"race", "Race Token", 10}, {"hamm", "Hamm's 50 Coins Token", 10},
    {"boss", "Boss Token", 10}, {"hidden", "Hidden Token", 10},
    {"missing_toys", "Missing Toys Token", 10}, {"potato_head", "Give Potato Head His ", 5},
};

bool number_field(const Json& options, const std::string& key, int low, int high, std::string& reason) {
    auto it = options.find(key);
    if (it == options.end()) return refuse(reason, "slot_data is missing " + key);
    if (!in_range(*it, low, high)) {
        return refuse(reason, key + ": expected an integer from " + std::to_string(low) + " to " + std::to_string(high));
    }
    return true;
}

struct Range { const char* key; int low = 0, high = 1; };
constexpr Range linear_gates[] = {
    {"bombs_away_token_gate", 1, 20}, {"slime_time_token_gate", 2, 40},
    {"toy_barn_encounter_token_gate", 3, 60}, {"evil_emperor_zurg_token_gate", 4, 80},
    {"linear_final_showdown_token_gate", 5, 99},
};
constexpr Range numbers[] = {
    {"game_mode"}, {"skips", 0, 3}, {"pizza_planet_token_pool", 0, 99},
    {"omit_airport_infiltration"}, {"omit_elevator_hop"}, {"goal_conditions", 0, 6},
    {"final_showdown_token_gate", 1, 99}, {"defeated_bosses_required", 1, 4},
    {"movesanity", 0, 3}, {"coinsanity"}, {"coinsanity_checks_bundle_size", 0, 25}, {"coinsanity_checks_all_coins"},
    {"coinsanity_received_bundle_size", 1, 50}, {"coin_total_per_level", 0, 2},
    {"hamm_checks", 0, 2}, {"hamm_shop_items", 1, 6}, {"hamm_shop_price_pressure", 25, 100},
    {"hamm_shop_price_spread"}, {"hamm_shop_hints"}, {"coin_wallet"},
    {"missing_toy_bundle_size", 1, 5}, {"missing_toy_reward_hint"}, {"potato_head_reward_hint"},
    {"lifesanity"}, {"batterysanity"}, {"green_laser_sanity"}, {"rexsanity", 0, 2}, {"hint_block_sanity"},
    {"npc_souls"}, {"missing_toy_souls"}, {"enemy_souls"}, {"lock_souls"}, {"miniboss_souls"},
    {"boss_souls"}, {"require_final_showdown_souls"}, {"require_woody_jessie_souls", 0, 3},
    {"skip_cutscenes"}, {"quick_loads"}, {"disc_launcher_fill_pockets"}, {"remembered_shortcuts"},
    {"quieter_jump_scare"}, {"on_screen_item_feed", 0, 3}, {"disable_falling_animation"},
    {"start_every_level_with_full_health"}, {"never_game_over"}, {"easier_battery_placement", 0, 3},
    {"music_randomizer_mode", 0, 3}, {"oops_all_bangers_song", 0, 21}, {"skip_song"},
    {"combine_mission_pools"}, {"combined_mission_pool", 1, 55}, {"combined_missions_required", 1, 55},
    {"death_link"}, {"progressive_battery_capacity"}, {"extra_battery_capacity"},
    {"rechargeable_battery_capacity"}, {"lives_carry_more_weight"}, {"lives_carry_more_weight_spares_death_links"},
    {"turn_debug_off"}, {"filler_replaced_with_traps", 0, 100}, {"cutscene_trap_weight", 0, 3},
    {"narrow_vision_trap_weight", 0, 3}, {"damage_buzz_trap_weight", 0, 3},
    {"freeze_buzz_trap_weight", 0, 3}, {"invincible_enemies_trap_weight", 0, 3},
};

bool fields(const Json& o, std::string& reason) {
    if (!o.is_object()) return refuse(reason, "slot_data must be an object");
    for (const auto& field : numbers) {
        if (!number_field(o, field.key, field.low, field.high, reason)) return false;
    }
    for (const auto& cat : categories) {
        std::string key = cat.key;
        if (!number_field(o, key + "_missions", 0, 1, reason) ||
            !number_field(o, key + "_mission_pool", 1, cat.capacity, reason) ||
            !number_field(o, key + "_missions_required", 1, cat.capacity, reason)) return false;
    }
    for (auto key : {"starting_levels", "missions", "music_normal_map"}) {
        if (!o.contains(key) || !o.at(key).is_array()) return refuse(reason, std::string(key) + " must be an array");
    }
    for (auto key : {"coin_totals", "hamm_shop_prices", "rex_spots", "mission_required"}) {
        if (!o.contains(key) || !o.at(key).is_object()) return refuse(reason, std::string(key) + " must be an object");
    }
    if (o.at("missing_toy_bundle_size") != 1 && o.at("missing_toy_bundle_size") != 5) {
        return refuse(reason, "missing_toy_bundle_size must be 1 or 5");
    }
    if ((o.at("coinsanity_checks_bundle_size") == 0) != (o.at("coinsanity_checks_all_coins") == 1)) {
        return refuse(reason, "coinsanity_checks_bundle_size must be 0 exactly when coinsanity_checks_all_coins is on");
    }
    if (o.at("coin_wallet") == o.at("coinsanity")) return refuse(reason, "coin_wallet must be on exactly when coinsanity is off");
    if (o.at("progressive_battery_capacity") == 0 &&
        (o.at("extra_battery_capacity") == 1 || o.at("rechargeable_battery_capacity") == 1)) {
        return refuse(reason, "extra_battery_capacity and rechargeable_battery_capacity require progressive_battery_capacity");
    }
    if (o.at("lives_carry_more_weight") == 0 && o.at("lives_carry_more_weight_spares_death_links") == 1) {
        return refuse(reason, "lives_carry_more_weight_spares_death_links requires lives_carry_more_weight");
    }
    return true;
}

bool progression(const Json& o, std::string& reason) {
    const auto& starts = o.at("starting_levels");
    if (starts.empty() || starts.size() > 5) return refuse(reason, "starting_levels must contain 1 to 5 levels");
    std::set<const Level*> seen;
    for (const auto& name : starts) {
        auto level = find_level(name);
        if (!level || !seen.insert(level).second) return refuse(reason, "starting_levels contains an unknown or duplicate level");
    }
    const int tokens = o.at("pizza_planet_token_pool");
    const bool linear = o.at("game_mode") == 1;
    for (const auto& gate : linear_gates) {
        // The generator lowers an active gate below its option minimum only to the size of the token pool.
        const int low = linear && tokens > 0 ? std::min(gate.low, tokens) : gate.low;
        if (!number_field(o, gate.key, low, gate.high, reason)) return false;
        if (linear && o.at(gate.key) > tokens) {
            return refuse(reason, std::string(gate.key) + " exceeds pizza_planet_token_pool in Linear mode");
        }
    }
    if (linear) {
        if (starts != Json::array({"Andy's House", "Andy's Neighborhood"})) {
            return refuse(reason, "starting_levels does not match the Linear starting levels");
        }
    } else {
        if ((o.at("omit_airport_infiltration") == 1 && std::find(starts.begin(), starts.end(), "Airport Infiltration") != starts.end()) ||
            (o.at("omit_elevator_hop") == 1 && std::find(starts.begin(), starts.end(), "Elevator Hop") != starts.end())) {
            return refuse(reason, "starting_levels contains an omitted Open level");
        }
        int goal = o.at("goal_conditions");
        if ((goal_conditions[goal] & goal_tokens) && o.at("final_showdown_token_gate") > tokens) {
            return refuse(reason, "final_showdown_token_gate exceeds pizza_planet_token_pool for this goal");
        }
    }
    return true;
}

bool level_tables(const Json& o, std::string& reason) {
    const auto& totals = o.at("coin_totals");
    const auto& prices = o.at("hamm_shop_prices");
    const auto& spots = o.at("rex_spots");
    bool shops = o.at("hamm_checks") == 2, hiding = o.at("rexsanity") == 2;
    int total_mode = o.at("coinsanity") == 1 ? o.at("coin_total_per_level").get<int>() : 0;
    if (totals.size() != std::size(levels)) return refuse(reason, "coin_totals must cover all ten coin levels");
    if (prices.size() != (shops ? std::size(levels) : 0)) {
        return refuse(reason, "hamm_shop_prices must cover all ten shops in Shopsanity and be empty otherwise");
    }
    if (spots.size() != (hiding ? std::size(levels) : 0)) {
        return refuse(reason, "rex_spots must cover all ten levels in Hide 'n Seek and be empty otherwise");
    }
    for (const auto& level : levels) {
        auto total = totals.find(level.name);
        int minimum = o.at("hamm_checks") == 1 ? 50 : 1;
        if (total == totals.end() || !in_range(*total, minimum, 99)) {
            return refuse(reason, std::string("coin_totals: invalid total for ") + level.name);
        }
        if ((total_mode == 0 && *total != std::min(level.physical_coins, 99)) || (total_mode == 1 && *total != 99)) {
            return refuse(reason, std::string("coin_totals: total disagrees with the selected coin mode for ") + level.name);
        }
        if (shops) {
            auto row = prices.find(level.name);
            if (row == prices.end() || !row->is_array() || row->size() != o.at("hamm_shop_items").get<unsigned>()) {
                return refuse(reason, std::string("hamm_shop_prices: missing or incorrect slot count for ") + level.name);
            }
            for (const auto& price : *row) {
                if (!in_range(price, 1, total->get<int>())) {
                    return refuse(reason, std::string("hamm_shop_prices: price outside the wallet range for ") + level.name);
                }
            }
        }
        if (hiding) {
            auto spot = spots.find(level.name);
            if (spot == spots.end() || !in_range(*spot, 1, 5)) {
                return refuse(reason, std::string("rex_spots: expected a hiding spot from 1 to 5 for ") + level.name);
            }
        }
    }
    return true;
}

bool music(const Json& o, std::string& reason) {
    const auto& map = o.at("music_normal_map");
    if (o.at("music_randomizer_mode") != 1) return map.empty() || refuse(reason, "music_normal_map must be empty outside Normal mode");
    std::array<bool, 22> seen{};
    if (map.size() != seen.size()) return refuse(reason, "music_normal_map must contain 22 tracks in Normal mode");
    for (unsigned i = 0; i < map.size(); ++i) {
        if (!in_range(map[i], 0, 21)) return refuse(reason, "music_normal_map contains an invalid track ID");
        unsigned track = map[i].get<unsigned>();
        bool fixed = i == 17 || i == 20 || i == 21;
        if (seen[track] || (track == i) != fixed) {
            return refuse(reason, "music_normal_map must shuffle tracks one to one and fix only tracks 17, 20 and 21");
        }
        seen[track] = true;
    }
    return true;
}

std::string shop_name(const Level& level, std::size_t slot) {
    return std::string(level.name) + " - Hamm's Shop - Slot " + std::to_string(slot);
}

bool missions(const World& w, std::set<Id>& star_ids, std::string& reason) {
    const auto& o = w.options;
    const auto& draw = o.at("missions");
    if (draw.size() > 55) return refuse(reason, "missions exceeds the 55 available missions");
    std::map<std::string, int> counts;
    for (const auto& m : draw) {
        if (!m.is_array() || m.size() < 6 || !m[0].is_string() || !m[2].is_string() || !m[3].is_string() ||
            !in_range(m[4], 0, 1) || !in_range(m[5], 1, max_id)) {
            return refuse(reason, "missions: expected [category, level, check, star location, shop flag (0 or 1), location ID]");
        }
        const auto& key = m[0].get_ref<const std::string&>();
        const auto* cat = std::find_if(std::begin(categories), std::end(categories), [&](const auto& c) { return key == c.key; });
        const Level* level = find_level(m[1]);
        if (!level || cat == std::end(categories) || o.at(key + "_missions") == 0 ||
            (key == "potato_head" && !level->part) || (key == "hamm" && o.at("hamm_checks") == 0)) {
            return refuse(reason, "missions: invalid category or level for this slot");
        }
        bool shop = key == "hamm" && o.at("hamm_checks") == 2;
        std::string check, star;
        if (shop) {
            const auto& prices = o.at("hamm_shop_prices").at(level->name);
            std::size_t dearest = 0;
            for (std::size_t i = 1; i < prices.size(); ++i) {
                if (prices[i] >= prices[dearest]) dearest = i;
            }
            check = star = shop_name(*level, dearest + 1);
        } else {
            std::string what = cat->check;
            if (key == "potato_head") what += level->part;
            check = std::string(level->name) + " - " + what;
            star = std::string(level->name) + " - Star Command Mission - " + what;
        }
        if (m[2] != check || m[3] != star || (m[4] == 1) != shop) {
            return refuse(reason, "missions: inconsistent check, star location or shop flag for " + check);
        }
        auto source = w.locations.find(check), target = w.locations.find(star);
        Id id = m[5].get<Id>();
        if (source == w.locations.end() || target == w.locations.end() || target->second != id || !w.active_ids.count(id)) {
            return refuse(reason, "missions: check or star location does not match the active IDs for " + check);
        }
        if (!star_ids.insert(id).second) return refuse(reason, "missions: duplicate star location " + star);
        ++counts[key];
    }

    bool combined = o.at("combine_mission_pools") == 1;
    Json required = Json::object();
    int candidates = 0;
    for (const auto& cat : categories) {
        std::string key = cat.key;
        if (o.at(key + "_missions") == 0 || (key == "hamm" && o.at("hamm_checks") == 0)) continue;
        candidates += cat.capacity;
        if (!combined) {
            if (counts[key] != o.at(key + "_mission_pool").get<int>()) return refuse(reason, "missions: wrong draw size for " + key);
            required[key] = std::min(counts[key], o.at(key + "_missions_required").get<int>());
        }
    }
    if (combined && candidates) {
        int size = std::min(candidates, o.at("combined_mission_pool").get<int>());
        if (draw.size() != static_cast<unsigned>(size)) return refuse(reason, "missions: wrong combined draw size");
        required["combined"] = std::min(size, o.at("combined_missions_required").get<int>());
    }
    const auto& actual = o.at("mission_required");
    for (const auto& [key, value] : actual.items()) {
        if (!in_range(value, 1, 55)) return refuse(reason, "mission_required: invalid star count for " + key);
    }
    if (actual != required) return refuse(reason, "mission_required does not match the resolved draw");
    return true;
}

bool active_locations(const World& w, const std::set<Id>& stars, std::string& reason) {
    std::set<Id> ids;
    for (const auto& [name, id] : w.locations) ids.insert(id);
    if (w.active_ids.empty() || !std::includes(ids.begin(), ids.end(), w.active_ids.begin(), w.active_ids.end())) {
        return refuse(reason, "active location IDs are empty or absent from the location catalog");
    }

    const auto& o = w.options;
    std::set<std::string> bundles, shops;
    for (const auto& level : levels) {
        int size = o.at("coinsanity_checks_bundle_size");
        if (o.at("coinsanity") == 1 && size != 1) {
            int count = size == 0 ? 1 : (level.physical_coins + size - 1) / size;
            for (int n = 1; n <= count; ++n) bundles.insert(std::string(level.name) + " - Coin Bundle " + std::to_string(n));
        }
        if (o.at("hamm_checks") == 2) {
            for (unsigned n = 1; n <= o.at("hamm_shop_items").get<unsigned>(); ++n) shops.insert(shop_name(level, n));
        }
    }
    for (const auto& [name, id] : w.locations) {
        bool expected;
        if (name.find(" - Star Command Mission - ") != name.npos) expected = stars.count(id);
        else if (name.find(" - Hamm's Shop - Slot ") != name.npos) expected = shops.count(name);
        else if (name.find(" - Coin Bundle ") != name.npos) expected = bundles.count(name);
        else if (name.find(" - Coin - ") != name.npos) expected = o.at("coinsanity") == 1 && o.at("coinsanity_checks_bundle_size") == 1;
        else if (name.find(" - Hamm's 50 Coins Token") != name.npos) expected = o.at("hamm_checks") == 1;
        else if (name.find(" - Talk to Rex") != name.npos) expected = o.at("rexsanity") != 0;
        else if (name.find(" - Life - ") != name.npos) expected = o.at("lifesanity") == 1;
        else if (name.find(" - Battery - ") != name.npos) expected = o.at("batterysanity") == 1;
        else if (name.find(" - Green Laser") != name.npos) expected = o.at("green_laser_sanity") == 1;
        else if (name.find(" - Hint Block - ") != name.npos) expected = o.at("hint_block_sanity") == 1;
        else expected = true; // Remaining names in the pinned catalog are base checks.
        if (expected != (w.active_ids.count(id) != 0)) return refuse(reason, "active location IDs disagree with slot_data for " + name);
    }
    return true;
}

} // namespace

bool validate_slot(const World& state, std::string& reason) {
    reason.clear();
    const auto& options = state.options;
    if (!fields(options, reason)) return false;
    if (options.value("seed_name", Json()) != state.seed) return refuse(reason, "slot_data seed_name does not match the room seed");
    std::set<Id> stars;
    return progression(options, reason) && level_tables(options, reason) && music(options, reason) &&
           missions(state, stars, reason) && active_locations(state, stars, reason);
}

}
