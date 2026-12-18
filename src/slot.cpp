#include "slot.hpp"

namespace ap {
namespace {
struct Level {
    const char* name;
    int physical_coins;
    bool potato = false, race = false; // NPC Shuffle moves a Mr. Potato Head or a race giver in this level.
};

constexpr Level levels[] = {
    {"Andy's House", 93, true}, {"Andy's Neighborhood", 99}, {"Construction Yard", 72, true, true},
    {"Alleys and Gullies", 103, false, true}, {"Al's Toy Barn", 71, true}, {"Al's Space Land", 89}, {"Elevator Hop", 63, true},
    {"Al's Penthouse", 72, false, true}, {"Airport Infiltration", 72, true, true}, {"Tarmac Trouble", 88},
};

const Level* find_level(const Json& name) {
    for (const auto& level : levels) {
        if (name == level.name) return &level;
    }
    return nullptr;
}

bool number_field(const Json& options, const std::string& key, int low, int high, std::string& reason) {
    auto it = options.find(key);
    if (it == options.end()) return refuse(reason, "slot_data is missing " + key);
    if (!in_range(*it, low, high)) {
        return refuse(reason, key + ": expected an integer from " + std::to_string(low) + " to " + std::to_string(high));
    }
    return true;
}

// Every option that gameplay or active_locations reads. The generator can lower a Linear gate to the size of its token pool.
struct Range { const char* key; int low = 0, high = 1; };
constexpr Range numbers[] = {
    {"game_mode"}, {"skips", 0, 3}, {"goal_conditions", 0, 6},
    {"final_showdown_token_gate", 1, 99}, {"defeated_bosses_required", 1, 4},
    {"bombs_away_token_gate", 1, 20}, {"slime_time_token_gate", 1, 40}, {"toy_barn_encounter_token_gate", 1, 60},
    {"evil_emperor_zurg_token_gate", 1, 80}, {"linear_final_showdown_token_gate", 1, 99},
    {"movesanity", 0, 3}, {"coinsanity"}, {"coinsanity_checks_bundle_size", 0, 25},
    {"coinsanity_received_bundle_size", 1, 50}, {"hamm_checks", 0, 2}, {"hamm_shop_items", 1, 6},
    {"hamm_shop_hints"}, {"coin_wallet"},
    {"missing_toy_bundle_size", 1, 5}, {"missing_toy_reward_hint"}, {"potato_head_reward_hint"},
    {"lifesanity"}, {"batterysanity"}, {"green_laser_sanity"}, {"rexsanity"}, {"hint_block_sanity"},
    {"npc_shuffle", 0, 2}, {"racing_parts_sanity"}, {"racing_parts_bundle_size", 1, 5}, {"race_giver_reward_hint"},
    {"npc_souls"}, {"missing_toy_souls"}, {"enemy_souls"}, {"lock_souls"}, {"miniboss_souls"},
    {"boss_souls"}, {"require_final_showdown_souls"}, {"require_woody_jessie_souls", 0, 3},
    {"disc_launcher_fill_pockets"}, {"quieter_jump_scare"}, {"disable_falling_animation"},
    {"start_every_level_with_full_health"}, {"never_game_over"}, {"easier_battery_placement", 0, 3},
    {"music_randomizer_mode", 0, 3}, {"oops_all_bangers_song", 0, 21}, {"skip_song"},
    {"death_link"}, {"progressive_battery_capacity"}, {"extra_battery_capacity"},
    {"rechargeable_battery_capacity"}, {"lives_carry_more_weight"}, {"lives_carry_more_weight_spares_death_links"},
    {"turn_debug_off"},
};

bool fields(const Json& o, std::string& reason) {
    if (!o.is_object()) return refuse(reason, "slot_data must be an object");
    for (const auto& field : numbers) {
        if (!number_field(o, field.key, field.low, field.high, reason)) return false;
    }
    for (auto key : {"starting_levels", "missions", "music_normal_map"}) {
        if (!o.contains(key) || !o.at(key).is_array()) return refuse(reason, std::string(key) + " must be an array");
    }
    for (auto key : {"coin_totals", "hamm_shop_prices", "npc_spots", "mission_required"}) {
        if (!o.contains(key) || !o.at(key).is_object()) return refuse(reason, std::string(key) + " must be an object");
    }
    for (const auto& name : o.at("starting_levels")) {
        if (!find_level(name)) return refuse(reason, "starting_levels contains an unknown level");
    }
    return true;
}

// Every NPC of the level has a spot of its own: the home of one of them or, in Hide N Seek, a hiding spot of Rex.
bool npc_placement(const Json& o, const Level& level) {
    std::set<std::string> roles{"hamm", "mt", "rex"};
    if (level.potato) roles.insert("potato");
    if (level.race) roles.insert("race");
    auto spots = roles;
    if (o.at("npc_shuffle") == 2) spots.insert({"rex1", "rex2", "rex3", "rex4", "rex5"});
    const auto placed = o.at("npc_spots").value(level.name, Json());
    if (!placed.is_object() || placed.size() != roles.size()) return false;
    for (const auto& [role, spot] : placed.items()) {
        if (!roles.count(role) || !spot.is_string() || !spots.erase(spot.get<std::string>())) return false;
    }
    return true;
}

bool level_tables(const Json& o, std::string& reason) {
    const auto& totals = o.at("coin_totals");
    const auto& prices = o.at("hamm_shop_prices");
    bool shops = o.at("hamm_checks") == 2, shuffle = o.at("npc_shuffle") != 0;
    for (const auto& level : levels) {
        auto total = totals.find(level.name);
        if (total == totals.end() || !in_range(*total, 1, 99)) {
            return refuse(reason, std::string("coin_totals: invalid total for ") + level.name);
        }
        if (shops) {
            auto row = prices.find(level.name);
            if (row == prices.end() || !row->is_array() || row->size() != o.at("hamm_shop_items").get<unsigned>()) {
                return refuse(reason, std::string("hamm_shop_prices: missing or incorrect slot count for ") + level.name);
            }
            for (const auto& price : *row) {
                if (!in_range(price, 1, 99)) return refuse(reason, std::string("hamm_shop_prices: invalid price for ") + level.name);
            }
        }
        if (shuffle && !npc_placement(o, level)) {
            return refuse(reason, std::string("npc_spots: expected a spot of its own for every NPC of ") + level.name);
        }
    }
    if (shuffle && o.at("npc_spots").size() != std::size(levels)) return refuse(reason, "npc_spots: expected the ten regular levels only");
    return true;
}

bool music(const Json& o, std::string& reason) {
    if (o.at("music_randomizer_mode") != 1) return true;
    const auto& map = o.at("music_normal_map");
    if (map.size() != 22) return refuse(reason, "music_normal_map must contain 22 tracks in Normal mode");
    for (const auto& track : map) {
        if (!in_range(track, 0, 21)) return refuse(reason, "music_normal_map contains an invalid track ID");
    }
    return true;
}

std::string shop_name(const Level& level, std::size_t slot) {
    return std::string(level.name) + " - Hamm's Shop - Slot " + std::to_string(slot);
}

bool missions(const World& w, std::set<Id>& star_ids, std::string& reason) {
    for (const auto& m : w.options.at("missions")) {
        if (!m.is_array() || m.size() < 6 || !m[0].is_string() || !find_level(m[1]) || !m[2].is_string() || !m[3].is_string() ||
            !in_range(m[4], 0, 1) || !in_range(m[5], 1, max_id)) {
            return refuse(reason, "missions: expected [category, level, check, star location, shop flag (0 or 1), location ID]");
        }
        const auto& star = m[3].get_ref<const std::string&>();
        auto target = w.locations.find(star);
        Id id = m[5].get<Id>();
        if (target == w.locations.end() || target->second != id || !w.active_ids.count(id) || !star_ids.insert(id).second) {
            return refuse(reason, "missions: inactive or duplicate star location " + star);
        }
        // /explain reads the price and the NPC spots of the star's level for the check.
        const auto check = w.locations.find(m[2].get_ref<const std::string&>());
        const auto level = m[1].get<std::string>() + " - ";
        if (check == w.locations.end() || !w.active_ids.count(check->second) || check->first.find(level) != 0 || star.find(level) != 0) {
            return refuse(reason, "missions: the check is not an active location in the level of " + star);
        }
    }
    for (const auto& [key, value] : w.options.at("mission_required").items()) {
        if (!in_range(value, 1, 55)) return refuse(reason, "mission_required: invalid star count for " + key);
    }
    return true;
}

bool active_locations(const World& w, const std::set<Id>& stars, std::string& reason) {
    std::set<Id> ids;
    for (const auto& [name, id] : w.locations) ids.insert(id);
    if (w.active_ids.empty() || !subset(w.active_ids, ids)) {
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
    return level_tables(options, reason) && music(options, reason) && missions(state, stars, reason) &&
           active_locations(state, stars, reason);
}

}
