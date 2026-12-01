#include "../src/api.hpp"
#include "../src/missions.hpp"
#include "../src/state.hpp"

#include <cassert>
#include <cstdlib>

namespace ap {
namespace {

int current_file, dialog, subtitles, part;
int script[23];
std::int16_t buzz[80];
std::uintptr_t cursor;
int wrap(const char* text) { assert(std::string_view(text) == " "); return 0; }

constexpr char house[] = "Andy's House";
constexpr char yard[] = "Construction Yard";
constexpr char race[] = "Andy's House - Race Token";
constexpr char yard_race[] = "Construction Yard - Race Token";
constexpr char toy[] = "Andy's House - Missing Toys Token";
constexpr char ear[] = "Andy's House - Give Potato Head His Ear";
constexpr char lower[] = "Andy's House - Hamm's Shop - Slot 1";
constexpr char upper[] = "Andy's House - Hamm's Shop - Slot 3";

World seed() {
    World w;
    w.ready = w.online = true;
    w.slot = 7;
    w.locations = {{race, 10}, {yard_race, 20}, {toy, 30}, {ear, 40}, {lower, 50}, {upper, 52},
                   {"Andy's House - Hamm's Shop - Slot 2", 51}};
    w.active_ids = {10, 20, 30, 40, 50, 52, 100, 200, 300, 400};
    w.options["missions"] = {
        {"race", house, race, "Andy's House - Star Command Mission - Race Token", 0, 100},
        {"race", yard, yard_race, "Construction Yard - Star Command Mission - Race Token", 0, 200},
        {"missing_toys", house, toy, "Andy's House - Star Command Mission - Missing Toys Token", 0, 300},
        {"potato_head", house, ear, "Andy's House - Star Command Mission - Give Potato Head His Ear", 0, 400},
        {"hamm", house, upper, upper, 1, 52},
    };
    w.options["mission_required"] = {{"race", 1}, {"hamm", 1}};
    w.options["hamm_shop_prices"] = {{house, {12, 21, 34}}};
    return w;
}

void checks_and_goal(Game& game) {
    auto w = seed();
    current_file = 4;
    dialog = 0;
    w.check("Race Token");
    assert(w.pending_ids.empty());
    w.check(race);
    w.check(race);
    assert((w.pending_ids == std::set<Id>{10, 100})); // The House race queues its check and its star.
    assert(w.checked(race) && !w.checked(yard_race));
    assert(MissionProgress(w).missing_stars == 2);

    w.checked_ids = {10, 20, 100}; // A different client checked the Yard race.
    w.pending_ids.clear();
    publish_tracker_tab(w, 16);
    assert(w.pending_ids == std::set<Id>{200});
    missions_frame(game, w, true);
    assert(w.pending_ids == std::set<Id>{200});
    w.checked_ids.insert(200);
    w.pending_ids.clear();
    w.check(lower);
    w.check(upper);
    assert((w.pending_ids == std::set<Id>{50, 52}));
    assert(MissionProgress(w).missing_stars == 1); // A second race cannot satisfy Hamm.
    w.checked_ids.insert(52);
    assert(MissionProgress(w).missing_stars == 0);
    w.options["mission_required"] = {{"combined", 4}};
    assert(MissionProgress(w).missing_stars == 1);
    w.checked_ids.insert(400);
    assert(MissionProgress(w).missing_stars == 0);
    w.options["mission_required"] = Json::object();
    w.checked_ids.clear();
    assert(MissionProgress(w).missing_stars == 0);
}

void received_stars() {
    auto w = seed();
    w.options["mission_required"] = {{"race", 1}, {"hamm", 1}, {"missing_toys", 1}, {"potato_head", 1}};
    w.checked_ids = {100, 200}; // Two races, with three other categories still open.
    w.items["Mission Star"] = 90;
    std::string reason;
    std::vector<Receipt> history = {{90, 100, w.slot, 1}, {90, 200, w.slot, 1}};
    assert(receive_items(w, 0, history, reason) == ReceiptResult::ok);
    assert(MissionProgress(w).missing_stars == 3);
    history.push_back({90, -1, 0, 1}); // Console send.
    history.push_back({90, 120, 2, 1}); // Another slot's location.
    assert(receive_items(w, 0, history, reason) == ReceiptResult::ok);
    const MissionProgress progress(w);
    assert(progress.completed == 2 && progress.extra_stars == 2 && progress.missing_stars == 1);
    history.push_back({90, -2, 0, 1}); // Server item.
    assert(receive_items(w, 0, history, reason) == ReceiptResult::ok);
    assert(MissionProgress(w).missing_stars == 0 && w.checked_ids.size() == 2 && w.pending_ids.empty());
    w.options["mission_required"] = {{"combined", 5}};
    assert(MissionProgress(w).missing_stars == 0);
}

void tracker(Game& game) {
    auto w = seed();
    auto expect = [&](int new_file, const char* tab) {
        current_file = new_file;
        missions_frame(game, w, true);
        assert(w.outgoing.size() == 1 && w.outgoing[0]["key"] == "ts2_current_level_7");
        assert(w.outgoing[0]["operations"][0]["value"] == tab);
        w.outgoing.clear();
    };
    current_file = 1;
    w.outgoing.assign(128, Json{{"cmd", "Say"}});
    missions_frame(game, w, true);
    assert(w.tracker_tab.empty());
    w.outgoing.clear();
    expect(1, house);
    missions_frame(game, w, true);
    assert(w.outgoing.empty());
    expect(3, "Bosses");
    current_file = 15;
    missions_frame(game, w, true);
    assert(w.outgoing.empty());
    expect(16, "Level Select");
    w.online = false;
    missions_frame(game, w, true);
    assert(w.outgoing.empty());
    w.online = true;
    w.tracker_tab.clear(); // A new connection republishes the current tab.
    expect(16, "Level Select");
}

void offers(Game& game) {
    auto w = seed();
    current_file = 1;
    w.tracker_tab = house;
    w.inventory["Mission Star"] = 5; // The goal can be paid before these NPCs' missions are checked.
    w.options.update(Json{{"missing_toy_reward_hint", 0}, {"potato_head_reward_hint", 1},
                          {"hamm_checks", 2}, {"hamm_shop_items", 3}, {"hamm_shop_hints", 0}});
    auto expect = [&](std::vector<Id> ids, int hint) {
        assert(w.outgoing.size() == 1 && w.outgoing[0]["cmd"] == "LocationScouts");
        assert(w.outgoing[0]["create_as_hint"] == hint && w.outgoing[0]["locations"] == ids);
        w.outgoing.clear();
    };
    auto talk = [&](int actor, int cinematic = 1) {
        dialog = subtitles = 0;
        missions_frame(game, w, false);
        script[6] = actor;
        dialog = cinematic;
        subtitles = 1;
        missions_frame(game, w, true);
    };
    cursor = reinterpret_cast<std::uintptr_t>(script + 2);
    assert(!reveal_npc_item(w, toy) && !reveal_npc_item(w, upper) && reveal_npc_item(w, ear));
    assert(!reveal_npc_item(w, "Andy's House - Star Command Mission - Missing Toys Token"));
    w.outgoing.assign(128, Json{{"cmd", "Say"}});
    talk(1);
    assert(w.npc_scouts.empty());
    w.outgoing.clear();
    missions_frame(game, w, false);
    missions_frame(game, w, true);
    expect({30}, 0);
    assert(w.npc_dialogue.prompt.find("Mission Star") != std::string::npos && w.npc_dialogue.rows.front().first == 30);
    talk(1);
    assert(w.outgoing.empty() && w.npc_dialogue.rows.front().first == 30);
    w.options["potato_head_reward_hint"] = 0;
    part = 1;
    assert(!reveal_npc_item(w, ear));
    talk(31);
    expect({40}, 0);
    w = seed();
    w.tracker_tab = house;
    w.options.update(Json{{"potato_head_reward_hint", 1}, {"hamm_checks", 2},
                          {"hamm_shop_items", 3}, {"hamm_shop_hints", 0}});
    w.options["missing_toy_reward_hint"] = 1;
    w.checked_ids.insert(30);
    talk(1, 11); // A hand-in names the reward without publishing a hint.
    expect({30}, 0);
    talk(1);
    expect({300}, 2);
    assert(w.npc_dialogue.rows.empty());
    missions_frame(game, w, true);
    assert(w.outgoing.empty());
    part = 0;
    talk(31);
    assert(w.outgoing.empty() && w.npc_dialogue.rows.empty());
    part = 1;
    talk(31);
    expect({40, 400}, 2);
    cursor = 0; // Another script may show subtitles while the last speaker index is still in RAM.
    talk(30);
    assert(w.outgoing.empty());
    cursor = reinterpret_cast<std::uintptr_t>(script);
    w.pending_ids.insert(50);
    talk(30);
    expect({50, 52}, 0);
    assert(w.npc_dialogue.rows.size() == 1 && w.npc_dialogue.rows.front().first == 52);
    w = seed();
    w.tracker_tab = house;
    w.options.update(Json{{"hamm_checks", 2}, {"hamm_shop_items", 3}, {"hamm_shop_hints", 1}});
    talk(30);
    expect({50, 52}, 2);
    assert(w.pending_ids.empty());
}
} // namespace

int Game::file() const { return current_file; }

std::uintptr_t Game::address(std::string_view name) const {
    if (name == "Renderer::g_enableCinematicBars") return reinterpret_cast<std::uintptr_t>(&dialog);
    if (name == "Toy2::Dialogue::g_unk50A518") return reinterpret_cast<std::uintptr_t>(&subtitles);
    if (name == "Toy2::Dialogue::g_dialogueScript") return reinterpret_cast<std::uintptr_t>(script);
    if (name == "Toy2::Camera::g_unk50A294") return reinterpret_cast<std::uintptr_t>(&cursor);
    if (name == "Toy2::Gadget::g_unk830D48") return reinterpret_cast<std::uintptr_t>(&part);
    if (name == "Toy2::g_buzzActor") return reinterpret_cast<std::uintptr_t>(buzz);
    if (name == "Toy2::Dialogue::WrapSubtitleText") return reinterpret_cast<std::uintptr_t>(&wrap);
    std::abort();
}

void moves_committed(const World&) {}

} // namespace ap

int main() {
    ap::Game game;
    ap::checks_and_goal(game);
    ap::received_stars();
    ap::tracker(game);
    ap::offers(game);
}
