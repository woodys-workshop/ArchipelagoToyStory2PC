#include "../src/coins.cpp"
#include "../src/missions.hpp"
#include "../src/npcs.hpp"
#include "../src/russian_subtitle.hpp"
#include "../src/state.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>

namespace ap {
namespace {

int current_file, dialog, subtitles, anim, part, racing;
int given;
PickupTable pickups{};
int script[23];
std::int16_t buzz[80];
std::uintptr_t cursor;
char wrapped[540];
std::array<std::int16_t, 72> cells;
int column, row, scroll, font, mode, wraps;
std::uintptr_t reader;
std::string last_text;

int wrap(const char* text) {
    last_text = text;
    ++wraps;
    assert(!last_text.empty() && last_text.size() <= 250 && last_text.back() != '^');
    assert(std::count(last_text.begin(), last_text.end(), '^') % 2 == 0);
    std::string out;
    std::size_t start = 0;
    while (start < last_text.size()) {
        auto end = start;
        for (int width = 0; end < last_text.size() && width < 36; ++end) width += text[end] != '^';
        if (end == last_text.size()) {
            out.append(text + start, end - start);
            break;
        }
        if (text[end] != ' ') end = last_text.rfind(' ', end - 1);
        assert(end != std::string::npos && end > start); // The native wrapper must find a space in this row.
        out.append(text + start, end - start);
        const auto visible = std::count_if(text + start, text + end, [](char c) { return c != '^'; });
        out.append(36 - visible, ' ');
        start = end + 1;
    }
    assert(out.size() < sizeof(wrapped));
    std::fill(std::begin(wrapped), std::end(wrapped), ' ');
    std::copy_n(out.c_str(), out.size() + 1, wrapped);
    return 0;
}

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
    current_file = 1;
    cursor = reinterpret_cast<std::uintptr_t>(script);
    return w;
}

void begin(int actor, int cinematic = 1) {
    script[6] = actor;
    dialog = cinematic;
    subtitles = 1;
    anim = column = row = font = mode = 0;
    scroll = -72;
    reader = reinterpret_cast<std::uintptr_t>(wrapped);
    cells.fill(0x20);
}

void talk(Game& game, World& w, int actor, int cinematic = 1) {
    dialog = subtitles = 0;
    missions_frame(game, w, false);
    begin(actor, cinematic);
    missions_frame(game, w, true);
}

void contact_hamm(Game& game, World& w, int coins, int native_reward) {
    dialog = subtitles = 0;
    missions_frame(game, w, false);
    pc = &game;
    bind_level(coin_map::levels[0]);
    tick = {};
    tick.active = true;
    tick.bundle_size = 1;
    tick.money = coins;
    tick.hamm_mode = w.option("hamm_checks");
    tick.hamm_checked = w.checked(level.hamm_token);
    native_dialogue = [](int actor, int record, const char* text, int angle, int camera, int reward) {
        assert(actor == 30 && record == 29 && angle == 3600 && camera == 1760 && (reward == -1 || reward == 0));
        begin(actor, reward < 0 ? 1 : 10);
        wrap(text);
    };
    hamm(30, 29, "pizza planet ^token^.", 3600, 1760, native_reward);
}

void frame(Game& game, World& w) {
    missions_frame(game, w, false);
    missions_frame(game, w, true);
}

void expect_scout(World& w, std::vector<Id> ids, int hint) {
    assert(w.outgoing.size() == 1 && w.outgoing[0]["cmd"] == "LocationScouts");
    assert(w.outgoing[0]["create_as_hint"] == hint && w.outgoing[0]["locations"] == ids);
    w.outgoing.clear();
}

void type_glyphs(int count) {
    auto* text = reinterpret_cast<const unsigned char*>(reader);
    while (count-- && !mode) {
        assert(*text && column < 36);
        if (!column) {
            std::fill_n(cells.begin() + row, 36, 0x20);
            scroll = (scroll + 36) % 72;
        }
        while (*text == '^') {
            font ^= 0x100;
            ++text;
        }
        cells[row + column++] = font + *text++;
        if (!*text) mode = 2;
        else if (column == 36) {
            column = 0;
            row = 36 - row;
            if (!row) mode = 1;
        }
    }
    reader = reinterpret_cast<std::uintptr_t>(text);
}

void jump() {
    assert(anim == 4096);
    if (mode == 2) anim = -4096;
    else if (mode == 1) mode = 0;
    else type_glyphs(72);
}

void checks_and_goal(Game& game) {
    auto w = seed();
    current_file = 4;
    dialog = 0;
    w.check("Race Token");
    assert(w.pending_ids.empty());
    w.check(race);
    w.check(race);
    missions_frame(game, w, true);
    assert((w.pending_ids == std::set<Id>{10, 100})); // The House race queues its check, and the frame its star.
    assert(w.checked(race) && !w.checked(yard_race));
    assert(MissionProgress(w).missing_stars == 2);

    w.checked_ids = {10, 20, 100}; // A different client checked the Yard race.
    w.pending_ids.clear();
    record_scene(w, 16);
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
    w.checked_ids = {100}; // One race, with three other categories still open.
    w.items["Mission Star"] = 90;
    std::vector<Receipt> history = {{90, 100, w.slot, 1}, {90, 200, w.slot, 1}};
    assert(receive_items(w, 0, history));
    assert(MissionProgress(w).missing_stars == 3); // The room sends the second race's star before it acknowledges the check.
    w.checked_ids.insert(200);
    assert(MissionProgress(w).missing_stars == 3);
    history.push_back({90, -1, 0, 1}); // Console send.
    history.push_back({90, 300, 2, 1}); // Another slot's location, with the ID of the toys star.
    assert(receive_items(w, 0, history));
    const MissionProgress progress(w);
    assert(progress.completed == 2 && progress.extra_stars == 2 && progress.missing_stars == 1);
    history.push_back({90, -2, 0, 1}); // Server item.
    assert(receive_items(w, 0, history));
    assert(MissionProgress(w).missing_stars == 0 && w.checked_ids.size() == 2 && w.pending_ids.empty());
    w.options["mission_required"] = {{"combined", 5}};
    assert(MissionProgress(w).missing_stars == 0);
}

void tracker(Game& game) {
    auto w = seed();
    auto expect = [&](int new_file, const char* tab) {
        current_file = new_file;
        missions_frame(game, w, true);
        assert(w.tracker_tab == tab && w.outgoing.empty());
    };
    expect(1, house);
    expect(3, "Bosses");
    expect(15, "Bosses");
    expect(16, "Level Select");
    w.online = false; // The worker publishes the recorded scene when it reconnects.
    expect(4, yard);
}

void offers(Game& game) {
    auto w = seed();
    w.inventory["Mission Star"] = 5; // The goal can be paid before these NPCs' missions are checked.
    w.options.update(Json{{"missing_toy_reward_hint", 0}, {"potato_head_reward_hint", 1},
                          {"hamm_checks", 2}, {"hamm_shop_items", 3}, {"hamm_shop_hints", 0}});
    cursor = reinterpret_cast<std::uintptr_t>(script + 2);
    assert(!reveal_npc_item(w, toy) && !reveal_npc_item(w, upper) && reveal_npc_item(w, ear));
    assert(!reveal_npc_item(w, "Andy's House - Star Command Mission - Missing Toys Token"));
    w.outgoing.assign(128, Json{{"cmd", "Say"}});
    talk(game, w, 1);
    assert(w.npc_scouts.empty());
    assert(!w.npc_dialogue.shop && last_text == "bring back my ^five^ ^sheep^. waiting for the room...");
    w.outgoing.clear();
    frame(game, w);
    expect_scout(w, {30}, 0);
    assert(w.npc_dialogue.reward == 30);
    talk(game, w, 1);
    assert(w.outgoing.empty() && w.npc_dialogue.reward == 30);
    w.options["potato_head_reward_hint"] = 0;
    part = 1;
    assert(!reveal_npc_item(w, ear));
    talk(game, w, 31);
    expect_scout(w, {40}, 0);
    assert(last_text.find("bring back my ^ear^.") != last_text.npos);
    w = seed();
    w.options.update(Json{{"potato_head_reward_hint", 1}, {"hamm_checks", 2},
                          {"hamm_shop_items", 3}, {"hamm_shop_hints", 0}});
    w.options["missing_toy_reward_hint"] = 1;
    w.checked_ids.insert(30);
    w.npc_rewards[30] = {"1 Life", 9, false};
    talk(game, w, 1, 11); // A hand-in names the reward without publishing a hint.
    expect_scout(w, {30}, 0);
    assert(last_text == "thanks for finding my ^five^ ^sheep^! pick up your reward. the reward for player 9 is ^1 life^. you also earn a ^mission star^.");
    talk(game, w, 1);
    expect_scout(w, {300}, 2);
    assert(!w.npc_dialogue.reward);
    assert(last_text == "thanks, buzz! you already returned my ^five^ ^sheep^.");
    missions_frame(game, w, true);
    assert(w.outgoing.empty());
    part = 0;
    talk(game, w, 31);
    assert(w.outgoing.empty() && !w.npc_dialogue.reward);
    assert(last_text == "thanks, buzz! you already returned my ^ear^.");
    part = 1;
    talk(game, w, 31);
    expect_scout(w, {40, 400}, 2);
    cursor = 0; // Another script may show subtitles while the last speaker index is still in RAM.
    int before = wraps;
    talk(game, w, 30);
    assert(w.outgoing.empty());
    assert(wraps == before && !w.npc_dialogue.file);
    cursor = reinterpret_cast<std::uintptr_t>(script);
    contact_hamm(game, w, 25, 0);
    assert(tick.shop_opened && dialog == 1 && given);
    w.check(lower); // coins_frame pays affordable slots before missions_frame opens the shop.
    buzz[0x9e / 2] = 25;
    missions_frame(game, w, true);
    expect_scout(w, {50, 52}, 0);
    assert(w.npc_dialogue.rows.size() == 1 && w.npc_dialogue.rows.front().first == 52);
    const std::string fallback = "hamm's shop. you keep your coins.";
    assert(w.npc_dialogue.shop && w.npc_dialogue.coins == 25 && last_text == fallback);
    before = wraps;
    frame(game, w);
    assert(std::string_view(wrapped) == fallback && wraps == before && w.outgoing.empty());
    w = seed();
    w.options.update(Json{{"hamm_checks", 2}, {"hamm_shop_items", 3}, {"hamm_shop_hints", 1}});
    talk(game, w, 30);
    expect_scout(w, {50, 52}, 2);
    assert(last_text == fallback && w.npc_dialogue.shop && w.pending_ids.empty());
    game.region = "russian";
    talk(game, w, 30);
    assert(last_text == russian_subtitle(u"лавка хэмма. монеты остаются у тебя."));
    before = wraps;
    frame(game, w);
    assert(w.npc_dialogue.shop && w.npc_dialogue.rows.size() == 2 && wraps == before && w.outgoing.empty());
    game.region.clear();
    current_file = 2;
    talk(game, w, 6);
    assert(last_text == "bring back my ^five^ ^troops^. look for their ^flares^.");
}

void late_reward(Game& game) {
    auto w = seed();
    dialog = subtitles = 0;
    part = -1;
    missions_frame(game, w, false);
    part = 0; // The game takes the part during the native update.
    begin(31);
    missions_frame(game, w, true);
    assert(last_text.find("thanks for finding my ^ear^!") != last_text.npos);
    assert(w.outgoing.size() == 1 && w.outgoing[0]["locations"] == Json::array({40}) && w.outgoing[0]["create_as_hint"] == 0);
    const auto scout = w.outgoing.front();
    anim = 4096;
    type_glyphs(23); // The first highlighted letter in "^ear^".
    const auto first_cells = cells;
    const auto first_reader = reader;
    w.online = false;
    w.npc_scouts.clear();
    w.outgoing.clear();
    missions_frame(game, w, false);
    assert(last_text == "thanks for finding my ^ear^! room offline." && cells == first_cells && reader == first_reader);
    assert(font == 0x100 && column == 23 && !row && scroll == -36 && !mode);
    missions_frame(game, w, true);
    assert(w.outgoing.empty());
    w.online = true;
    w.command_room = std::make_shared<CommandRoom>();
    w.command_room->aliases[8] = u8"R^enÉ of Sector Four"; // With this name the item starts the second page.
    frame(game, w);
    assert(w.outgoing.size() == 1 && w.outgoing[0] == scout);
    assert(last_text.find("waiting for the room...") != last_text.npos && cells == first_cells && reader == first_reader);
    w.outgoing.clear();
    jump();
    assert(mode == 2);

    const int before = wraps;
    w.npc_rewards[40] = {"useful item", 8, false};
    missions_frame(game, w, false); // The reward arrives before the final Jump on the waiting message.
    assert(last_text.find("the reward for r?en? of sector four is ^useful item^. you also earn a ^mission star^.") != last_text.npos);
    assert(reader == reinterpret_cast<std::uintptr_t>(wrapped) && row == 0 && column == 0 && scroll == -72 && !font && !mode);
    assert(std::all_of(cells.begin(), cells.end(), [](auto c) { return c == 0x20; }));
    jump();
    assert(mode == 1 && anim == 4096);
    missions_frame(game, w, true);
    frame(game, w);
    assert(wraps == before + 1 && w.outgoing.empty());
    const auto full_page = cells;
    const auto next_page = reader;
    w.npc_rewards[40].label = "progressive item";
    missions_frame(game, w, false);
    assert(mode == 1 && !row && !column && !font && !scroll && cells == full_page && reader == next_page);
    jump();
    jump();
    assert(mode == 2 && anim == 4096);
    missions_frame(game, w, true);
    assert(wraps == before + 2 && w.outgoing.empty());
    assert(w.pending_ids.empty() && w.checked_ids.empty());
}

void closing_dialogue(Game& game) {
    auto w = seed();
    w.options.update(Json{{"hamm_checks", 2}, {"hamm_shop_items", 3}});
    part = 1;
    for (const char* region : {"us", "russian"}) {
        game.region = region;
        talk(game, w, 30);
        assert(anim == 0 && mode == 2 && column == (game.region == "russian" ? 36 : 33));
        assert(!row && !font && scroll == -36 && reader == reinterpret_cast<std::uintptr_t>(wrapped + column));
        for (int i = 0; i < 72; ++i) assert(cells[i] == (i < column ? static_cast<unsigned char>(wrapped[i]) : ' '));
        anim = 4096; // First frame that accepts Jump.
        jump();
        assert(anim == -4096);
    }
    game.region.clear();
    w.outgoing.clear();
    anim = -2048;
    frame(game, w);
    assert(w.npc_dialogue.shop && w.outgoing.empty());
    anim = -256;
    part = -1;
    missions_frame(game, w, false);
    assert(w.npc_dialogue.shop);
    begin(31); // The shop closes and Potato Head takes the part in this update.
    part = 0;
    missions_frame(game, w, true);
    assert(!w.npc_dialogue.shop && w.npc_dialogue.reward == 40 && last_text.find("thanks for finding my ^ear^!") == 0);
    assert(w.outgoing.size() == 1 && w.outgoing[0]["locations"] == Json::array({40}));
    w.outgoing.clear();

    anim = 4096;
    missions_frame(game, w, false);
    anim = -4096; // Fire dismisses the box, even while typing.
    w.npc_rewards[40] = {"useful item", 8, false};
    const int before = wraps;
    missions_frame(game, w, true);
    frame(game, w);
    missions_frame(game, w, false);
    assert(wraps == before);
    begin(9);
    wrap("another speaker.");
    missions_frame(game, w, true);
    frame(game, w);
    assert(!w.npc_dialogue.file && wraps == before + 1 && std::string_view(wrapped) == "another speaker.");
    assert(w.outgoing.empty());

    part = -1;
    talk(game, w, 31);
    part = 0;
    anim = -256;
    missions_frame(game, w, false);
    begin(31); // A second accepted talk with the same actor has its own return state.
    missions_frame(game, w, true);
    assert(!w.npc_dialogue.reward && last_text == "thanks, buzz! you already returned my ^ear^.");
    assert(w.outgoing.empty());

    talk(game, w, 30);
    anim = -256;
    missions_frame(game, w, false);
    dialog = subtitles = 0;
    missions_frame(game, w, true);
    assert(!w.npc_dialogue.file && !w.npc_dialogue.shop && w.outgoing.empty());
}

void alias_during_dialogue(Game& game) {
    auto w = seed();
    w.options["missions"] = Json::array();
    w.options["potato_head_reward_hint"] = 1;
    w.command_room = std::make_shared<CommandRoom>();
    auto& alias = w.command_room->aliases[8];
    alias = "Bo";
    w.npc_rewards[40] = {"^Space Ranger Medal^.", 8, false};
    part = 1;
    talk(game, w, 31);
    anim = 4096;
    type_glyphs(36);
    assert(cells[34] == 'b' && cells[35] == 'o');

    alias = "Bobby (Bo)"; // The longer name moves to the second row.
    frame(game, w);
    const auto start = reinterpret_cast<std::uintptr_t>(wrapped);
    assert(reader == start && !row && !column && !mode && scroll == -72);
    jump();
    assert(row == 36 && column == 36 && mode == 2 && reader == start + std::string_view(wrapped).size());
    assert(last_text.find("^?space ranger medal?.^.") != last_text.npos);

    alias = "Bo";
    frame(game, w);
    assert(reader == start && !row && !column && !mode && scroll == -72);
    jump();
    assert(mode == 2 && column < 36);
    jump();
    assert(anim == -4096);
}

void reward_names(Game& game) {
    auto w = seed();
    w.command_room = std::make_shared<CommandRoom>();
    const std::string owner = "star conductor \x8fmusicpeer\x90 is ^";
    const std::string item = "stop at the affected part and melt quickly - madness udine quarter";
    const std::string star = "^. you also earn a ^mission star^.";
    w.npc_rewards[40] = {item, 8, false};
    part = 1;
    talk(game, w, 31);
    assert(last_text.find("player 8 is ^" + item + "^.") != last_text.npos);
    w.command_room->aliases[8] = "Star Conductor (MusicPeer)";
    frame(game, w);
    assert(last_text.find(owner + item + "^.") != last_text.npos);
    w.outgoing.clear();
    const std::string long_item = item + " followed by the extended version of the original song";
    w.npc_rewards[40].label = long_item;
    frame(game, w);
    assert(last_text.find(owner + long_item + "^.") != last_text.npos);
    w.npc_rewards[40].label = ":;?!/\\<>()";
    frame(game, w);
    assert(last_text.find("^\x87\x88?!\x8b\x8c\x8d>\x8f\x90^.") != last_text.npos);
    for (const char* region : {"czech", "polish"}) {
        game.region = region;
        talk(game, w, 31);
        assert(last_text.find("star conductor ?musicpeer? is ^???" "!???" ">??^.") != last_text.npos);
    }
    game.region.clear();
    w.npc_rewards[40].label = std::string(512, 'X');
    w.command_room->aliases[8] = std::string(256, 'A');
    talk(game, w, 31);
    assert(last_text.size() == 250);
    assert(last_text.find(std::string(30, 'a') + " " + std::string(30, 'a')) != last_text.npos);
    assert(last_text.find("... is ^") != last_text.npos);
    assert(last_text.find(std::string(30, 'x') + " " + std::string(30, 'x')) != last_text.npos);
    assert(last_text.substr(last_text.size() - star.size() - 3) == "..." + star);
    w.npc_rewards[40].label = std::string("^Map\0", 5) + u8"\t\n~Width🌟^";
    w.standalone = true; // The Standalone Randomizer names no player.
    frame(game, w);
    assert(last_text == "bring back my ^ear^. the reward is ^?map ?width??" + star);
    assert(w.outgoing.empty() && part == 1 && dialog == 1 && subtitles == 1);

    game.region = "russian";
    w.command_room->aliases[8] = "Space Ranger (BuzzPC)";
    w.npc_rewards[40].label = "filler item";
    part = -1;
    talk(game, w, 31);
    const auto prompt = russian_subtitle(u"спасибо, что нашёл ^ухо^!");
    assert(w.npc_dialogue.class_only && last_text == prompt + russian_subtitle(u" тебя ждёт награда - ^обычный предмет^. ты также получишь ^звезду миссии^."));
    w.standalone = false;
    w.options["potato_head_reward_hint"] = 1;
    talk(game, w, 31);
    assert(!w.npc_dialogue.class_only && last_text == prompt + russian_subtitle(u" награда для игрока 8. ты также получишь ^звезду миссии^."));
    const int before = wraps;
    w.npc_rewards[40].label = "An Artificial Flower Has No Right to Wilt";
    w.command_room.reset();
    frame(game, w);
    assert(wraps == before);
    w.npc_rewards.clear();
    frame(game, w);
    assert(last_text.find(russian_subtitle(u"жду ответа сервера...")) != last_text.npos);
    assert(w.outgoing.empty() && w.pending_ids.empty());
    game.region.clear();
}

void ordinary_hamm(Game& game) {
    auto w = seed();
    w.locations["Andy's House - Hamm's 50 Coins Token"] = 60;
    w.active_ids.insert(60);
    auto expect = [&](int cinematic, bool paid, const char* english, const char16_t* translation) {
        const int before = wraps;
        missions_frame(game, w, true);
        assert(dialog == cinematic && given == paid && wraps == before && !w.npc_dialogue.file);
        assert(last_text == (game.region == "russian" ? russian_subtitle(translation) : english));
        assert(w.outgoing.empty() && w.pending_ids.empty());
    };
    for (const char* region : {"us", "french", "russian"}) {
        game.region = region;
        w.options["hamm_checks"] = 1;
        w.checked_ids.clear();
        contact_hamm(game, w, 49, 0);
        expect(1, false, "bring me ^fifty coins^ for an ^ap reward^.", u"принеси ^пятьдесят монет^ за ^награду ап^.");
        contact_hamm(game, w, 50, -1);
        w.checked_ids.insert(60); // The room acknowledges Hamm after contact, before the post-update.
        expect(10, true, "well done, buzz! pick up your ^ap reward^.", u"молодец, базз! забери ^награду ап^.");
        contact_hamm(game, w, 50, 0);
        expect(1, true, "you already have my reward, buzz!", u"базз, ты уже получил мою награду!");
        w.checked_ids.clear();
        w.options["hamm_checks"] = 0;
        contact_hamm(game, w, 50, 0);
        expect(1, true, "hello, buzz! keep your ^coins^. i have nothing to sell today.", u"привет, базз! оставь ^монеты^ себе. сегодня я ничего не продаю.");
    }
}

void races(Game& game) {
    auto w = seed();
    game.region = "us";
    w.locations.insert({{"Al's Toy Barn - Race Token", 70}, {"Al's Toy Barn - Chick - Complete Race", 71},
                        {"Tarmac Trouble - Race Token", 72}});
    w.active_ids.insert({70, 71, 72});
    w.options["race_giver_reward_hint"] = 1;
    racing = 1; // The offer of a race that is a mission hints the token and its star.
    talk(game, w, 29);
    expect_scout(w, {10, 100}, 2);
    assert(w.npc_dialogue.reward == 10 && !w.npc_dialogue.class_only);
    assert(last_text == "race me for ^3^ laps around the car. waiting for the room...");
    for (int state : {0, 2, 3}) { // Every other line of the giver stays native.
        racing = state;
        const int before = wraps;
        talk(game, w, 29);
        assert(wraps == before && !w.npc_dialogue.file && w.outgoing.empty() && racing == state);
    }
    w.options["race_giver_reward_hint"] = 0; // Off: the class of the reward and no hint.
    w.npc_scouts.clear();
    assert(!reveal_npc_item(w, race) && !reveal_npc_item(w, "Al's Toy Barn - Chick - Complete Race"));
    racing = 1;
    talk(game, w, 29);
    expect_scout(w, {10}, 0);
    assert(w.npc_dialogue.class_only);
    w.options["race_giver_reward_hint"] = 1;
    w.checked_ids.insert(10); // A checked race names no reward. Its unchecked star is still hinted.
    talk(game, w, 29);
    expect_scout(w, {100}, 2);
    assert(!w.npc_dialogue.reward && last_text == "race me for ^3^ laps around the car. you already have my reward.");

    current_file = 7; // The chick's race has bars 1 and the token's race bars 12.
    talk(game, w, 13);
    expect_scout(w, {71}, 2);
    assert(last_text.find("reach my hatching ^egg^ in time, then come back. waiting") == 0);
    talk(game, w, 13, 12);
    expect_scout(w, {70}, 2);
    assert(last_text.find("this time my ^egg^ hatches faster. reach it in time. waiting") == 0);
    current_file = 14;
    const int before = wraps;
    talk(game, w, 38); // Slinky's hurry line.
    assert(wraps == before && w.outgoing.empty());
    talk(game, w, 38, 12);
    expect_scout(w, {72}, 2);

    current_file = 4; // Racing Parts Sanity holds the idle state of a giver without his five parts.
    racing = 0;
    frame(game, w);
    assert(racing == 0);
    w.options["racing_parts_sanity"] = 1;
    w.inventory["Wrench"] = 4;
    talk(game, w, 26);
    expect_scout(w, {20, 200}, 2);
    assert(racing == -1 && w.npc_dialogue.reward == 20);
    assert(last_text == "i can't race without my ^5 wrenches^. you have ^4^. waiting for the room...");
    game.region = "russian";
    talk(game, w, 26);
    assert(last_text.find(russian_subtitle(u"без моих ^5 ключей^ гонки не будет. у тебя ^4^.")) == 0);
    w.inventory = {{"Wrench", 1}, {"5 Wrenches", 1}, {"Bone", 5}}; // A level's bundle or its five parts release the giver.
    for (auto [file, held] : {std::pair{4, 0}, {5, 0}, {11, -1}, {13, -1}, {1, 0}}) {
        current_file = file;
        racing = -1;
        frame(game, w);
        assert(racing == held);
    }

    w.options["racing_parts_sanity"] = 0; // The wrapper takes the eleven offers in both languages: nine with bars 1, two with bars 12.
    racing = 1;
    for (const auto& cast : casts) for (int bars : {1, 12}) for (const char* region : {"us", "russian"}) {
        current_file = cast.file;
        game.region = region;
        const int shown = wraps;
        talk(game, w, cast.role[RaceGiver].slot, bars);
        assert(wraps - shown == (bars == 1 ? cast.file != 14 : cast.file == 7 || cast.file == 14));
    }
    assert(last_text.find(russian_subtitle(u"добеги до конца дорожки")) == 0 && w.outgoing.empty());
}
} // namespace

int Game::file() const { return current_file; }

std::uintptr_t Game::address(std::string_view name) const {
    if (name == "Renderer::g_enableCinematicBars") return reinterpret_cast<std::uintptr_t>(&dialog);
    if (name == "Toy2::Dialogue::g_unk50A518") return reinterpret_cast<std::uintptr_t>(&subtitles);
    if (name == "Toy2::Dialogue::g_subtitleBoxAnim") return reinterpret_cast<std::uintptr_t>(&anim);
    if (name == "Toy2::Dialogue::g_dialogueScript") return reinterpret_cast<std::uintptr_t>(script);
    if (name == "Toy2::Camera::g_unk50A294") return reinterpret_cast<std::uintptr_t>(&cursor);
    if (name == "Toy2::Gadget::g_unk830D48") return reinterpret_cast<std::uintptr_t>(&part);
    if (name == "Toy2::g_unk52F2F8") return reinterpret_cast<std::uintptr_t>(&racing);
    if (name == "Toy2::Gadget::g_unk830D1C") return reinterpret_cast<std::uintptr_t>(&given);
    if (name == "Toy2::Collectables::g_pickupTable") return reinterpret_cast<std::uintptr_t>(&pickups);
    if (name == "Toy2::g_buzzActor") return reinterpret_cast<std::uintptr_t>(buzz);
    if (name == "Toy2::Dialogue::WrapSubtitleText") return reinterpret_cast<std::uintptr_t>(&wrap);
    if (name == "Toy2::Dialogue::g_subtitleBuffer") return reinterpret_cast<std::uintptr_t>(cells.data());
    if (name == "Toy2::Dialogue::g_subtitleText") return reinterpret_cast<std::uintptr_t>(&reader);
    if (name == "Toy2::Dialogue::g_subtitleWrapBuffer") return reinterpret_cast<std::uintptr_t>(wrapped);
    if (name == "Toy2::Dialogue::g_subtitleColumn") return reinterpret_cast<std::uintptr_t>(&column);
    if (name == "Toy2::Dialogue::g_subtitleRowStart") return reinterpret_cast<std::uintptr_t>(&row);
    if (name == "Toy2::Dialogue::g_subtitleScroll") return reinterpret_cast<std::uintptr_t>(&scroll);
    if (name == "Toy2::Dialogue::g_subtitleFontPage") return reinterpret_cast<std::uintptr_t>(&font);
    if (name == "Toy2::Dialogue::g_subtitleMode") return reinterpret_cast<std::uintptr_t>(&mode);
    std::abort();
}

void moves_committed(const World&) {}
bool coinlog_enabled() { return false; }
void log(std::string_view, std::string_view) { std::abort(); }
bool register_game_call(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::string&) { std::abort(); }

} // namespace ap

int main() {
    ap::Game game;
    ap::checks_and_goal(game);
    ap::received_stars();
    ap::tracker(game);
    ap::offers(game);
    ap::late_reward(game);
    ap::closing_dialogue(game);
    ap::alias_during_dialogue(game);
    ap::reward_names(game);
    ap::ordinary_hamm(game);
    ap::races(game);
}
