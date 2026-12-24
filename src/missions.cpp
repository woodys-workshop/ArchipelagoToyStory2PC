#include "missions.hpp"
#include "collectible_map.hpp"
#include "npcs.hpp"
#include "russian_subtitle.hpp"

#include <algorithm>
#include <iterator>

namespace ap {
namespace {

// validate_slot checks each tuple's types, its level, the star's active DataPackage ID and that the check is active in that level.
struct Mission {
    const std::string& category;
    const std::string& underlying;
    Id star;

    explicit Mission(const Json& tuple)
        : category(tuple.at(0).get_ref<const std::string&>()),
          underlying(tuple.at(2).get_ref<const std::string&>()),
          star(tuple.at(5).get<Id>()) {}
};

void reconcile_missions(World& state) {
    for (const auto& tuple : state.options.at("missions")) {
        const Mission mission(tuple);
        if (state.checked(mission.underlying)) state.check(mission.star);
    }
}

void shop_dialogue(NpcDialogue& page, const World& state, const std::string& level, int coins) {
    page.shop = true;
    page.coins = coins;
    page.hint_mode = state.option("hamm_shop_hints") ? 2 : 0;
    const auto& prices = state.options.at("hamm_shop_prices").at(level);
    for (int slot = 1; slot <= state.option("hamm_shop_items"); ++slot) {
        const auto name = level + " - Hamm's Shop - Slot " + std::to_string(slot);
        const Id id = state.active(name);
        if (!id) continue;
        page.scouts.push_back(id); // The shop hints its whole stock, including claimed slots.
        if (!state.checked(id)) {
            auto price = std::to_string(prices.at(slot - 1).get<int>());
            page.rows.emplace_back(id, "Slot " + std::to_string(slot) + ", " + price + " coins: ");
        }
    }
}

enum class Talk { offer, hand_in, returned };

std::string subtitle_name(std::string_view name, std::string_view region = "us") {
    constexpr std::string_view glyphs = "abcdefghijklmnopqrstuvwxyz0123456789.,?!'-*";
    constexpr std::string_view punctuation = ":;?!/\\<>()"; // Native font bytes 0x87-0x90.
    const bool extended = region != "czech" && region != "polish";
    std::string out;
    int word = 0;
    for (unsigned char c : name) {
        if ((c & 0xc0) == 0x80) continue; // One replacement per unsupported UTF-8 character.
        if (c <= ' ') {
            if (word) out += ' ';
            word = 0;
            continue;
        }
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (glyphs.find(c) == glyphs.npos && c != '>') {
            const auto index = punctuation.find(c);
            c = extended && index != punctuation.npos ? static_cast<unsigned char>(0x87 + index) : '?';
        }
        if (word == 30) { // The wrapper searches backward for a space. Leave room for an ellipsis and punctuation.
            out += ' ';
            word = 0;
        }
        out += static_cast<char>(c);
        ++word;
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? "?" : out;
}

void fit_name(std::string& name, std::size_t limit) {
    if (name.size() > limit) name.replace(limit - 3, name.npos, "...");
}

// The Star location of the mission on this check, or 0.
Id mission_star_for_event(const World& state, std::string_view underlying) {
    for (const auto& tuple : state.options.at("missions")) {
        const Mission mission(tuple);
        if (mission.underlying == underlying) return mission.star;
    }
    return 0;
}

// The reward, its hint and the Mission Star of an NPC's check.
void add_reward(NpcDialogue& page, const World& state, const std::string& name, bool complete, bool hint, bool russian) {
    page.class_only = !reveal_npc_item(state, name);
    if (hint && !page.class_only) page.hint_mode = 2;
    if (!complete) page.reward = state.active(name);
    if (page.reward) page.scouts.push_back(page.reward);
    if (const Id star = mission_star_for_event(state, name); star && state.active_ids.count(star)) {
        page.star = localized(russian, " you also earn a ^mission star^.", u" ты также получишь ^звезду миссии^.");
        if (page.hint_mode && !state.checked_ids.count(star)) page.scouts.push_back(star);
    }
}

void quest_dialogue(NpcDialogue& page, const World& state, const Cast& scene, bool toy, Talk talk, bool russian) {
    const std::string level(level_name(scene.file));
    const auto name = level + (toy ? " - Missing Toys Token" : std::string(" - Give Potato Head His ") + scene.part);
    std::string target;
    if (toy) target = localized(russian, "^five^ ^", u"^пять^ ^") + localized(russian, scene.toys, scene.russian_toys) + "^";
    else target = "^" + (russian ? russian_subtitle(scene.russian_part) : subtitle_name(scene.part)) + "^";
    const bool complete = talk == Talk::returned || (talk == Talk::offer && state.checked(name));
    if (complete) {
        page.prompt = localized(russian, "thanks, buzz! you already returned my ", u"спасибо, базз! ты уже вернул мне ") + target + ".";
    } else if (talk == Talk::hand_in) {
        page.prompt = localized(russian, "thanks for finding my ", u"спасибо, что нашёл ") + target + "!";
        if (toy) page.prompt += localized(russian, " pick up your reward.", u" забери награду.");
    } else {
        page.prompt = localized(russian, "bring back my ", u"верни мне ") + target + ".";
        if (toy && scene.file == 2) page.prompt += localized(russian, " look for their ^flares^.", u" ищи их ^сигнальные огни^.");
    }
    add_reward(page, state, name, complete, talk == Talk::offer, russian);
}

// A race offer, found by its level and the cinematic bars of its dialogue. Al's Toy Barn offers the chick's race first.
struct Race { int file, bars; const char* offer; const char16_t* russian_offer; };
constexpr Race races[] = {
    {1, 1, "race me for ^3^ laps around the car.", u"погоняемся? ^3^ круга вокруг машины."},
    {2, 1, "race me for ^3^ laps around the garden.", u"погоняемся? ^3^ круга по саду."},
    {4, 1, "bring me ^five^ ^wrenches^ in time.", u"принеси мне ^пять^ ^ключей^ вовремя."},
    {5, 1, "bring me ^five^ ^bones^ in time.", u"принеси мне ^пять^ ^косточек^ вовремя."},
    {7, 1, "reach my hatching ^egg^ in time, then come back.", u"успей добраться до ^яйца^ вовремя, потом приходи ко мне."},
    {7, 12, "this time my ^egg^ hatches faster. reach it in time.", u"это ^яйцо^ вылупится быстрее. успей до него добраться."},
    {8, 1, "beat me to the end of the ^zipline^ course.", u"обгони меня в гонке по ^веревкам^."},
    {10, 1, "beat the ^token^ to the bottom of the shaft.", u"долети до дна шахты быстрее, чем ^жетон^."},
    {11, 1, "bring me ^five^ ^horseshoes^ in time.", u"принеси мне ^пять^ ^подков^ вовремя."},
    {13, 1, "bring me ^five^ ^weights^ in time.", u"принеси мне ^пять^ ^гирь^ вовремя."},
    {14, 12, "reach the end of this path without ^jumping^ or touching the ^green^ slime.",
     u"добеги до конца дорожки, не ^прыгая^ и не наступая в ^зеленую^ жижу."},
};

// The racing parts that the level's race giver still waits for, or null.
const collectibles::RacePart* locked_parts(const World& state, int file) {
    if (!state.option("racing_parts_sanity")) return nullptr;
    for (const auto& part : collectibles::race_parts) {
        if (part.file == file && !state.count(part.bundle) && state.count(part.item) < 5) return &part;
    }
    return nullptr;
}

void race_dialogue(NpcDialogue& page, const World& state, const Race& race, bool russian) {
    const std::string level(level_name(race.file));
    const auto name = level + (race.file == 7 && race.bars == 1 ? " - Chick - Complete Race" : " - Race Token");
    page.prompt = localized(russian, race.offer, race.russian_offer);
    if (const auto* part = locked_parts(state, race.file)) {
        page.prompt = localized(russian, "i can't race without my ^", u"без моих ^") +
                      (russian ? russian_subtitle(part->russian) : subtitle_name(part->bundle)) +
                      localized(russian, "^. you have ^", u"^ гонки не будет. у тебя ^") + std::to_string(state.count(part->item)) + "^.";
    }
    const bool complete = state.checked(name);
    if (complete) page.prompt += localized(russian, " you already have my reward.", u" ты уже получил мою награду.");
    add_reward(page, state, name, complete, true, russian);
}

void wrap_subtitle(Game& game, const char* text) {
    auto& wrapped = game.at<char[540]>("Toy2::Dialogue::g_subtitleWrapBuffer");
    const auto start = reinterpret_cast<std::uintptr_t>(wrapped);
    auto& reader = game.at<std::uintptr_t>("Toy2::Dialogue::g_subtitleText");
    const auto consumed = reader - start;
    const std::string typed(wrapped, std::min<std::size_t>(consumed, sizeof wrapped));
    auto wrap = reinterpret_cast<int (*)(const char*)>(game.address("Toy2::Dialogue::WrapSubtitleText"));
    wrap(text);
    if (!consumed) return;

    auto& mode = game.at<int>("Toy2::Dialogue::g_subtitleMode");
    if (consumed < sizeof wrapped && wrapped[consumed] && mode != 2 &&
        std::equal(typed.begin(), typed.end(), wrapped)) return;

    auto& column = game.at<int>("Toy2::Dialogue::g_subtitleColumn");
    auto& row = game.at<int>("Toy2::Dialogue::g_subtitleRowStart");
    auto& cells = game.at<std::int16_t[72]>("Toy2::Dialogue::g_subtitleBuffer");
    std::fill(std::begin(cells), std::end(cells), 0x20);
    reader = start;
    column = row = mode = 0;
    game.at<int>("Toy2::Dialogue::g_subtitleScroll") = -72;
    game.at<int>("Toy2::Dialogue::g_subtitleFontPage") = 0;
}

void shop_subtitle(Game& game, bool russian) {
    constexpr char english[] = "hamm's shop. you keep your coins.";
    constexpr char16_t translation[] = u"лавка хэмма. монеты остаются у тебя.";
    static_assert(std::size(english) - 1 <= 36 && std::size(translation) - 1 <= 36);
    const auto text = localized(russian, english, translation);
    wrap_subtitle(game, text.c_str());

    // The pager checks for the terminator before advancing to the next row, even at column 36.
    auto& cells = game.at<std::int16_t[72]>("Toy2::Dialogue::g_subtitleBuffer");
    int column = 0;
    for (unsigned char glyph : text) cells[column++] = glyph;
    game.at<int>("Toy2::Dialogue::g_subtitleColumn") = column;
    game.at<std::uintptr_t>("Toy2::Dialogue::g_subtitleText") = game.address("Toy2::Dialogue::g_subtitleWrapBuffer") + column;
    game.at<int>("Toy2::Dialogue::g_subtitleScroll") = -36;
    game.at<int>("Toy2::Dialogue::g_subtitleMode") = 2;
}

void native_dialogue(Game& game, const World& state, NpcDialogue& page) {
    const bool russian = game.region == "russian";
    std::string text = page.prompt;
    if (page.reward) {
        auto it = state.npc_rewards.find(page.reward);
        if (it == state.npc_rewards.end()) {
            text += state.online ? localized(russian, " waiting for the room...", u" жду ответа сервера...")
                                 : localized(russian, " room offline.", u" нет связи с сервером.");
        } else if (russian) {
            const auto& reward = it->second;
            text += state.standalone ? russian_subtitle(u" тебя ждёт награда")
                                     : russian_subtitle(u" награда для игрока ") + std::to_string(reward.player);
            if (page.class_only) {
                std::u16string_view label = u"обычный предмет";
                if (reward.label == "progressive item") label = u"важный предмет";
                else if (reward.label == "useful item") label = u"полезный предмет";
                text += " - ^" + russian_subtitle(label) + "^";
            }
            text += '.' + page.star;
        } else {
            const auto& reward = it->second;
            auto who = "player " + std::to_string(reward.player);
            if (state.command_room) who = subtitle_name(state.command_room->player_name(reward.player), game.region);
            if (state.standalone) who.clear();
            auto label = subtitle_name(reward.label, game.region);
            text += who.empty() ? " the reward" : " the reward for ";
            const std::string verb = " is ^", end = "^." + page.star;
            // Two wrapped rows consume at least 36 source columns: 2*250+36+1 fits the native 540 bytes.
            const auto budget = 250 - text.size() - verb.size() - end.size();
            fit_name(who, budget - std::min(label.size(), budget / 2));
            fit_name(label, budget - who.size());
            text += who + verb + label + end;
        }
    }
    if (text == page.subtitle) return;
    wrap_subtitle(game, text.c_str());
    page.subtitle = std::move(text);
}

int part_before_dialogue;
bool box_active;

NpcDialogue open_dialogue(Game& game, const World& state, int file, int cinematic) {
    const auto* scene = cast_of(file);
    if (!scene) return {};

    // A token pickup can also show subtitles. Only the NPC script contains a speaker index.
    auto script = game.address("Toy2::Dialogue::g_dialogueScript");
    auto cursor = game.at<std::uintptr_t>("Toy2::Camera::g_unk50A294");
    if (cursor < script || cursor >= script + 23 * sizeof(int)) return {};
    int actor = reinterpret_cast<const int*>(script)[6];
    if (actor < 0) return {};

    NpcDialogue page;
    const bool russian = game.region == "russian";
    if (actor == scene->role[Hamm].slot && cinematic == 1 && state.option("hamm_checks") == 2) {
        const auto coins = *reinterpret_cast<const std::int16_t*>(game.address("Toy2::g_buzzActor") + 0x9e);
        shop_dialogue(page, state, std::string(level_name(file)), coins);
        shop_subtitle(game, russian);
    } else if (actor == scene->role[ToyOwner].slot && (cinematic == 1 || cinematic == 11)) {
        quest_dialogue(page, state, *scene, true, cinematic == 11 ? Talk::hand_in : Talk::offer, russian);
    } else if (actor == scene->role[Potato].slot && cinematic == 1) {
        auto talk = Talk::offer;
        if (part_before_dialogue == 0) talk = Talk::returned;
        if (part_before_dialogue < 0) talk = Talk::hand_in;
        quest_dialogue(page, state, *scene, false, talk, russian);
    } else if (actor == scene->role[RaceGiver].slot) {
        const auto* race = std::find_if(std::begin(races), std::end(races), [&](const Race& row) {
            return row.file == file && row.bars == cinematic;
        });
        // The race state is 1 while an offer is open, and -1 while a giver without his parts says his hurry line.
        const int racing = game.at<int>("Toy2::g_unk52F2F8");
        if (race == std::end(races) || (racing != 1 && racing != -1)) return {};
        race_dialogue(page, state, *race, russian);
    } else return {};

    page.file = file;
    if (!page.shop) native_dialogue(game, state, page);
    return page;
}

void npc_dialogue_frame(Game& game, World& state, int file, bool after) {
    const int cinematic = game.at<int>("Renderer::g_enableCinematicBars");
    auto& page = state.npc_dialogue;
    const bool open = cinematic && game.at<int>("Toy2::Dialogue::g_unk50A518");
    const bool active = open && game.at<int>("Toy2::Dialogue::g_subtitleBoxAnim") >= 0;
    const bool was_active = std::exchange(box_active, active);
    if (page.file && (!open || page.file != file)) page = {};
    if (!after) {
        if (!active) part_before_dialogue = game.at<int>("Toy2::Gadget::g_unk830D48");
        else if (page.reward) native_dialogue(game, state, page);
        return;
    }
    if (!active) return;
    if (!was_active) page = open_dialogue(game, state, file, cinematic);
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
    if (location.find(" - Race Token") != location.npos || location == "Al's Toy Barn - Chick - Complete Race")
        return state.option("race_giver_reward_hint") != 0;
    return true;
}

MissionProgress::MissionProgress(const World& state) {
    const auto required = state.options.find("mission_required");
    if (required == state.options.end() || required->empty()) return;

    for (const auto& tuple : state.options.at("missions")) {
        const Mission mission(tuple);
        // The room sends a star's item before it acknowledges the star's check. Either one completes the mission.
        const auto from_star = [&](const Receipt& item) { return item.player == state.slot && item.location == mission.star; };
        if (state.checked_ids.count(mission.star) || std::any_of(state.receipts.begin(), state.receipts.end(), from_star)) {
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

void record_scene(World& state, int file) {
    state.current_file = file;
    // The selector may receive a remote check or reconnect while no gameplay frames are running.
    reconcile_missions(state);
    state.tracker_tab = "Level Select";
    if (file >= 1 && file <= 15) state.tracker_tab = file % 3 == 0 ? "Bosses" : level_name(file);
}

void missions_frame(Game& game, World& state, bool after) {
    if (!state.ready) return;
    const int file = game.file();
    if (after) record_scene(state, file);
    else if (auto& racing = game.at<int>("Toy2::g_unk52F2F8"); racing == 0 || racing == -1) {
        // Without his parts the giver has state -1: a touch opens only his hurry line, and no race starts.
        racing = locked_parts(state, file) ? -1 : 0;
    }
    npc_dialogue_frame(game, state, file, after);
}

} // namespace ap
