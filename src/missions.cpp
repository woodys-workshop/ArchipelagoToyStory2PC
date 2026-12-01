#include "missions.hpp"

#include <algorithm>
#include <iterator>

namespace ap {
namespace {

// validate_slot checks the draw, including the names, category, shop flag and DataPackage ID.
struct Mission {
    const std::string& category;
    const std::string& underlying;
    Id star;
    bool shop;

    explicit Mission(const Json& tuple)
        : category(tuple.at(0).get_ref<const std::string&>()),
          underlying(tuple.at(2).get_ref<const std::string&>()),
          star(tuple.at(5).get<Id>()), shop(tuple.at(4) == 1) {}
};

void reconcile_missions(World& state) {
    for (const auto& tuple : state.options.at("missions")) {
        const Mission mission(tuple);
        if (!mission.shop && state.checked(mission.underlying)) state.check(mission.star);
    }
}

struct Speakers {
    int file, hamm, toy_owner, potato;
    const char* toys;
    const char* part;
};

// Actor arguments of each level's dialogue, Hamm reward and Potato Head return calls.
constexpr Speakers speakers[] = {
    {1, 30, 1, 31, "sheep", "Ear"}, {2, 15, 6, -1, "troops", ""},
    {4, 20, 18, 21, "little tikes", "Eye"}, {5, 20, 19, -1, "ducklings", ""},
    {7, 1, 12, 14, "chicks", "Arm"}, {8, 0, 2, -1, "aliens", ""},
    {10, 6, 0, 7, "mice", "Foot"}, {11, 0, 1, -1, "critters", ""},
    {13, 6, 7, 8, "passenger tikes", "Mouth"}, {14, 39, 40, -1, "pieces of luggage", ""},
};

void shop_dialogue(NpcDialogue& page, const World& state, const std::string& level, int coins) {
    page.hint_mode = state.option("hamm_shop_hints") ? 2 : 0;
    const auto& prices = state.options.at("hamm_shop_prices").at(level);
    for (int slot = 1; slot <= state.option("hamm_shop_items"); ++slot) {
        const auto name = level + " - Hamm's Shop - Slot " + std::to_string(slot);
        if (!state.active(name)) continue;
        const Id id = state.locations.at(name);
        page.scouts.push_back(id); // The shop hints its whole stock, including claimed slots.
        if (!state.checked(name)) {
            auto price = std::to_string(prices.at(slot - 1).get<int>());
            page.rows.emplace_back(id, "Slot " + std::to_string(slot) + ", " + price + " coins: ");
        }
    }
    page.prompt = page.rows.empty() ? "My shop is empty!" : "Hamm's shop.";
    page.prompt += " You keep your " + std::to_string(coins) + " coins. " + std::to_string(page.scouts.size() - page.rows.size()) +
                   " of " + std::to_string(page.scouts.size()) + " claimed.";
}

enum class Talk { offer, hand_in, returned };

void quest_dialogue(NpcDialogue& page, const World& state, const Speakers& scene, bool toy, Talk talk) {
    const std::string level(level_name(scene.file));
    const auto name = level + (toy ? " - Missing Toys Token" : std::string(" - Give Potato Head His ") + scene.part);
    const std::string target = toy ? std::string("five ") + scene.toys : scene.part;
    const bool complete = talk == Talk::returned || (talk == Talk::offer && state.checked(name));
    if (complete) page.prompt = "Thanks, Buzz! You already returned my " + target + ".";
    else if (talk == Talk::hand_in) page.prompt = "Thanks for finding my " + target + "!" + (toy ? " Pick up your reward." : "");
    else {
        page.prompt = "Bring back my " + target + ".";
        if (toy && scene.file == 2) page.prompt += " Look for their flares.";
    }

    if (talk == Talk::offer && reveal_npc_item(state, name)) page.hint_mode = 2;
    if (!complete && state.active(name)) {
        const Id id = state.locations.at(name);
        page.rows.emplace_back(id, "Reward: ");
        page.scouts.push_back(id);
    }
    if (const Id star = mission_star_for_event(state, name); star && state.active_ids.count(star)) {
        if (!complete) page.prompt += " You also earn a Mission Star.";
        if (page.hint_mode && !state.checked_ids.count(star)) page.scouts.push_back(star);
    }
}

int part_before_dialogue;
bool box_was_open;

void open_dialogue(Game& game, World& state, int file, int cinematic) {
    const auto* scene = std::find_if(std::begin(speakers), std::end(speakers),
                                    [file](const Speakers& row) { return row.file == file; });
    if (scene == std::end(speakers)) return;

    // A token pickup can also show subtitles. Only the NPC script contains a speaker index.
    auto script = game.address("Toy2::Dialogue::g_dialogueScript");
    auto cursor = game.at<std::uintptr_t>("Toy2::Camera::g_unk50A294");
    if (cursor < script || cursor >= script + 23 * sizeof(int)) return;
    int actor = reinterpret_cast<const int*>(script)[6];
    if (actor < 0) return;

    NpcDialogue page;
    if (actor == scene->hamm && cinematic == 1 && state.option("hamm_checks") == 2) {
        const auto coins = *reinterpret_cast<const std::int16_t*>(game.address("Toy2::g_buzzActor") + 0x9e);
        shop_dialogue(page, state, std::string(level_name(file)), coins);
    } else if (actor == scene->hamm && state.option("hamm_checks") == 1 && (cinematic == 1 || cinematic == 10)) {
        if (state.checked(std::string(level_name(file)) + " - Hamm's 50 Coins Token")) return;
        page.prompt = cinematic == 10 ? "Well done, Buzz! Pick up your AP reward." : "Bring me fifty coins for an AP reward.";
    } else if (actor == scene->toy_owner && (cinematic == 1 || cinematic == 11)) {
        quest_dialogue(page, state, *scene, true, cinematic == 11 ? Talk::hand_in : Talk::offer);
    } else if (actor == scene->potato && cinematic == 1) {
        auto talk = Talk::offer;
        if (part_before_dialogue == 0) talk = Talk::returned;
        if (part_before_dialogue < 0) talk = Talk::hand_in;
        quest_dialogue(page, state, *scene, false, talk);
    } else return;

    // The original box keeps its camera, confirm key and reward action. Its regional font cannot draw every AP name.
    auto wrap = reinterpret_cast<int (*)(const char*)>(game.address("Toy2::Dialogue::WrapSubtitleText"));
    wrap(" ");
    page.file = file;
    state.npc_dialogue = std::move(page);
}

void npc_dialogue_frame(Game& game, World& state, int file, bool after) {
    const int cinematic = game.at<int>("Renderer::g_enableCinematicBars");
    auto& page = state.npc_dialogue;
    const bool open = cinematic && game.at<int>("Toy2::Dialogue::g_unk50A518");
    if (page.file && (!open || page.file != file)) page = {};
    if (!after) {
        box_was_open = open;
        if (!open) part_before_dialogue = game.at<int>("Toy2::Gadget::g_unk830D48");
        return;
    }
    if (!open) return;
    if (!box_was_open && !page.file) open_dialogue(game, state, file, cinematic);
    if (!state.online || page.scouts.empty()) return;
    std::vector<Id> ids;
    for (Id id : page.scouts) {
        auto sent = state.npc_scouts.find(id);
        if (sent == state.npc_scouts.end() || sent->second < page.hint_mode) ids.push_back(id);
    }
    if (!ids.empty() && state.scout(ids, page.hint_mode)) {
        for (Id id : ids) state.npc_scouts[id] = page.hint_mode;
    }
}

} // namespace

bool reveal_npc_item(const World& state, std::string_view location) {
    if (location.find(" - Hamm's Shop - Slot ") != location.npos) return state.option("hamm_shop_hints") != 0;
    if (location.find(" - Missing Toys Token") != location.npos) return state.option("missing_toy_reward_hint") != 0;
    if (location.find(" - Give Potato Head His ") != location.npos) return state.option("potato_head_reward_hint") != 0;
    return true;
}

Id mission_star_for_event(const World& state, std::string_view underlying) {
    auto missions = state.options.find("missions");
    if (missions == state.options.end()) return 0;
    for (const auto& tuple : *missions) {
        const Mission mission(tuple);
        if (!mission.shop && mission.underlying == underlying) return mission.star;
    }
    return 0;
}

void mission_event(World& state, std::string_view underlying) {
    if (const Id star = mission_star_for_event(state, underlying)) state.check(star);
}

MissionProgress::MissionProgress(const World& state) {
    const auto required = state.options.find("mission_required");
    if (required == state.options.end() || required->empty()) return;

    for (const auto& tuple : state.options.at("missions")) {
        const Mission mission(tuple);
        if (state.checked_ids.count(mission.star)) {
            ++completed;
            ++completed_by_category[mission.category];
        }
    }
    for (const auto& [category, need] : required->items()) {
        const int done = category == "combined" ? completed : completed_by_category[category];
        missing_stars += std::max(0, need.get<int>() - done);
    }
    // Each completed mission also sends its own star. Only receipts beyond that count cover other requirements.
    extra_stars = std::max(0, state.count("Mission Star") - completed);
    missing_stars = std::max(0, missing_stars - extra_stars);
}

std::string MissionProgress::tally(const std::string& category, int required) const {
    const int stars = category == "combined" ? completed + extra_stars : completed_by_category.at(category);
    return std::to_string(stars) + '/' + std::to_string(required);
}

void publish_tracker_tab(World& state, int file) {
    state.current_file = file;
    // The selector may receive a remote check or reconnect while no gameplay frames are running.
    reconcile_missions(state);
    if (!state.online) return;
    std::string_view tab = "Level Select";
    if (file >= 1 && file <= 15) tab = file % 3 == 0 ? "Bosses" : level_name(file);
    if (state.tracker_tab == tab) return;
    if (state.publish("ts2_current_level_" + std::to_string(state.slot), std::string(tab))) state.tracker_tab = tab;
}

void missions_frame(Game& game, World& state, bool after) {
    if (!state.ready) return;
    const int file = game.file();
    if (after) publish_tracker_tab(state, file);
    npc_dialogue_frame(game, state, file, after);
}

} // namespace ap
