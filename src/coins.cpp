#include "coins.hpp"
#include "api.hpp"
#include "coin_map.hpp"
#include "commands.hpp"
#include "hooks.hpp"
#include "russian_subtitle.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <limits>

namespace ap {
namespace {
using coin_map::Level;
constexpr Id locations_base = 0x75320000 + 1000;
constexpr int hidden = std::numeric_limits<std::int32_t>::min();
constexpr int no_drop = 0x0800;
constexpr int plane_box = 0x19;
constexpr int ground_flags = 0x80 | 17; // A ground coin armed by the renderer: bit 7 plus its pickup radius of 17.
using Sources = std::bitset<104>; // One-based AP source indices, including all 103 in Alleys.

struct GroundCoin {
    std::int32_t x, y, z;
    std::uint8_t link, flags;
    std::int16_t floor;
};
struct PickupTable {
    std::uint16_t count, type;
    GroundCoin records[112];
};
struct Actor {
    std::byte transform[0x14];
    std::int16_t creature;
    std::byte model[0x2a];
    std::uint16_t flags;
    std::byte movement[0x38];
    std::int16_t respawn, cooldown, phase;
    std::byte script[0x1c];
};
static_assert(sizeof(GroundCoin) == 16 && sizeof(PickupTable) == 0x704);
static_assert(sizeof(Actor) == 0x9c && offsetof(Actor, flags) == 0x40 &&
              offsetof(Actor, respawn) == 0x7a && offsetof(Actor, phase) == 0x7e);

Game* pc;
void (*native_kill)(Actor*, int);
void (*native_dialogue)(int, int, const char*, int, int, int);
void (*native_sound)(int, const void*);

struct LevelState {
    const Level* map = nullptr;
    Id descriptors = 0, bundles = 0, shop = 0;
    int last_balance = -1;
    std::string name, bundle_item, hamm_token;
    std::array<std::string, 104> keys;
};
LevelState level;

struct Frame {
    bool active = false, shop_opened = false, hamm_checked = false;
    int hamm_mode = 1; // hamm_checks: 0 off, 1 vanilla token, 2 shop
    int bundle_size = -1; // -1 without Coinsanity; else coinsanity_checks_bundle_size: 0 all coins, 1 each coin
    int cap = 99, money = 0;
    Sources owned, present, earned;
    std::int16_t hud_timer = 0;
};
Frame tick;

void bind_level(const Level& map) {
    level.map = &map;
    level.last_balance = -1;
    const int level_index = static_cast<int>(&map - coin_map::levels);
    // The APWorld's ID blocks: named coins (_COIN_DESC_OFFSET), bundles (_COIN_BUNDLE_OFFSET), shop slots (SHOP_LOC_BASE).
    level.descriptors = locations_base + 5000 + 150 * level_index;
    level.bundles = locations_base + 2000 + 110 * level_index;
    level.shop = locations_base + 7000 + 10 * level_index;
    level.name = level_name(map.file);
    level.bundle_item = "Coin Bundle - " + level.name;
    level.hamm_token = level.name + " - Hamm's 50 Coins Token";
    for (int index = 1; index <= map.sources; ++index)
        level.keys[index] = std::to_string(level_index) + ":" + std::to_string(index);
}

bool matches_level(const PickupTable& table, const Level& map) {
    if (table.type != 63 || table.count < map.ground_count || table.count > std::size(table.records)) return false;
    std::uint32_t hash = 2166136261u;
    for (std::size_t i = 0; i < map.ground_count; ++i) {
        const auto& record = table.records[i];
        if (record.link != 16) return false;
        hash = (hash ^ static_cast<std::uint32_t>(record.x)) * 16777619u;
        hash = (hash ^ static_cast<std::uint32_t>(record.z)) * 16777619u;
    }
    return hash == map.coordinate_hash;
}

int wallet(const World& state, const Sources& owned) {
    if (tick.bundle_size < 0) return std::min(tick.cap, static_cast<int>(owned.count()));
    const int size = state.option("coinsanity_received_bundle_size");
    return std::min(tick.cap, state.count(level.bundle_item) * size);
}

void set_balance(const Game& game, int money) {
    auto& native = *reinterpret_cast<std::int16_t*>(game.address("Toy2::g_buzzActor") + 0x9e);
    if (native != money) {
        native = static_cast<std::int16_t>(money);
        game.at<std::int16_t[11]>("Toy2::g_hudWidgetTimers")[2] = 180;
    }
    if (level.last_balance >= 0 && level.last_balance < 50 && money >= 50) native_sound(79, nullptr);
    level.last_balance = money;
}

void fifty_coin_jingle(int id, const void* point) {
    if (!tick.active) native_sound(id, point);
}

void ground_events(const PickupTable& table) {
    const auto& map = *level.map;
    for (std::size_t slot = 0; slot < map.ground_count; ++slot) {
        const auto index = map.ground[slot];
        if (index && tick.present[index] && table.records[slot].y == hidden) tick.earned.set(index);
    }
}

int current_balance() {
    if (tick.bundle_size >= 0) return tick.money;
    return std::min(tick.cap, static_cast<int>((tick.owned | tick.earned).count()));
}

void restore_actors(const Game& game, const Level& map, const World& state) {
    auto& actors = game.at<Actor[64]>("Toy2::g_levelActors");
    const bool locked = state.option("lock_souls") && !state.count("Soul of Lock");
    for (std::size_t i = 0; i < map.actor_count; ++i) {
        const auto source = map.actors[i];
        auto& actor = actors[source.slot];
        if (!tick.owned[source.index] || actor.creature != source.creature) continue;
        // A remotely checked coin must not open the door while the lock's soul is absent.
        if (locked && source.creature == 0x1e) continue;
        // Jackhammer, Clown Top and Spider Gunro must still fight and reveal their tokens.
        if (source.creature == 0x16 || source.creature == 0x20 || source.creature == 0x1f) continue;
        if (source.creature == plane_box && (!tick.owned[map.actors[i + 1].index] || !tick.owned[map.actors[i + 2].index]))
            continue; // An imported partial box needs to keep launching its missing planes.

        actor.flags = (actor.flags & ~0x203u) | no_drop;
        // A box selects the first zero-phase child. Negative phases also stay out of the native active list.
        const bool first_plane = i > 0 && map.actors[i - 1].creature == plane_box;
        actor.phase = first_plane && !tick.owned[map.actors[i + 1].index] ? -1 : 0;
        if (source.creature == 0x1b || source.creature == 0x1e || source.creature == plane_box) {
            // Boats, locks and boxes have zero respawn delay. The native final removal clears their ID.
            actor.creature = 0;
            actor.respawn = 0;
        } else {
            // UpdateActors counts down only delays below 5000. It rebuilds the active list after this write.
            actor.respawn = 10000;
        }
    }
}

void report_coins(World& state) {
    const int total = level.map->sources;
    for (int i = 1; i <= total; ++i) {
        if (!tick.earned[i] || tick.owned[i]) continue;
        if (tick.bundle_size == 1) state.check(level.descriptors + i);
        else state.local["coins"][level.keys[i]] = 1;
        if (coinlog_enabled()) log(level.name + ": collected coin " + std::to_string(i));
    }
    if (tick.bundle_size >= 0 && tick.bundle_size != 1) {
        const int size = tick.bundle_size == 0 ? total : tick.bundle_size;
        const int count = static_cast<int>((tick.owned | tick.earned).count());
        const int completed = (count == total) ? (total + size - 1) / size : count / size;
        for (int n = 1; n <= completed; ++n) state.check(level.bundles + n);
    }
}

void kill(Actor* actor, int mode) {
    if (tick.active && mode == 1) { // 1: a defeat, which drops the coin.
        auto& actors = pc->at<Actor[64]>("Toy2::g_levelActors");
        const auto& map = *level.map;
        for (std::size_t n = 0; n < map.actor_count; ++n) {
            const auto source = map.actors[n];
            if (actor != &actors[source.slot] || actor->creature != source.creature) continue;
            const bool already_dropped = (actor->flags & no_drop) != 0;
            actor->flags |= no_drop; // The kill itself pays. There must be no second, collectible particle.
            if (already_dropped || (tick.owned[source.index] && source.creature != plane_box)) break;
            tick.earned.set(source.index);
            if (source.creature == plane_box) {
                // The PC box controls the next two slots, including planes not launched yet. Its own coin may be owned.
                tick.earned.set(map.actors[n + 1].index);
                tick.earned.set(map.actors[n + 2].index);
            }
            break;
        }
    }
    native_kill(actor, mode);
}

// reward: the token slot this talk releases (0 is Hamm's), or -1 for none.
void hamm(int actor, int record, const char* text, int angle, int camera, int reward) {
    if (!tick.active || pc->at<int>("Renderer::g_enableCinematicBars")) {
        native_dialogue(actor, record, text, angle, camera, reward);
        return;
    }
    // The native check runs after static and particle pickups, before the frame's wallet correction.
    ground_events(pc->at<PickupTable>("Toy2::Collectables::g_pickupTable"));
    const int money = current_balance();
    auto& given = pc->at<int>("Toy2::Gadget::g_unk830D1C");
    const bool russian = pc->region == "russian";
    std::string message;
    reward = -1;
    if (tick.hamm_mode == 2) {
        tick.shop_opened = true;
    } else if (tick.hamm_checked) {
        message = localized(russian, "you already have my reward, buzz!", u"базз, ты уже получил мою награду!");
    } else if (!tick.hamm_mode) {
        message = localized(russian, "hello, buzz!", u"привет, базз!");
    } else if (money >= 50) {
        reward = 0;
        message = localized(russian, "well done, buzz! pick up your ^ap reward^.", u"молодец, базз! забери ^награду ап^.");
    } else {
        message = localized(russian, "bring me ^fifty coins^ for an ^ap reward^.", u"принеси ^пятьдесят монет^ за ^награду ап^.");
    }
    given = tick.hamm_mode != 1 || tick.hamm_checked || reward == 0;
    native_dialogue(actor, record, message.empty() ? text : message.c_str(), angle, camera, reward);
}

} // namespace

void prepare_coin_hud() {
    if (!tick.active) return;
    ground_events(pc->at<PickupTable>("Toy2::Collectables::g_pickupTable"));
    set_balance(*pc, current_balance());
    // Physical pickups do not open the counter when Coinsanity currency arrives as an AP item.
    if (tick.bundle_size >= 0 && tick.earned.any()) pc->at<std::int16_t[11]>("Toy2::g_hudWidgetTimers")[2] = tick.hud_timer;
}

bool install_coin_hooks(Game& game, std::string& reason) {
    pc = &game;
    native_kill = reinterpret_cast<decltype(native_kill)>(game.address("Toy2::Actor::Kill"));
    native_dialogue = reinterpret_cast<decltype(native_dialogue)>(game.address("Toy2::Dialogue::Begin"));
    native_sound = reinterpret_cast<decltype(native_sound)>(game.address("AudioManager::PlaySoundEffect"));
    const auto quest = game.address("Toy2::Actor::CollectQuestReward");
    return register_game_call(game.address("Toy2::Actor::HandleDamage") + 0x167, native_kill, kill, reason) &&
           register_game_call(game.address("Toy2::Game::UpdateActors") + 0x252, native_kill, kill, reason) &&
           register_game_call(quest + 0x125, native_dialogue, hamm, reason) &&
           register_game_call(quest + 0x167, native_dialogue, hamm, reason) &&
           register_game_call(game.address("Toy2::Collectables::Interactions") + 0x6d1, native_sound, fifty_coin_jingle, reason) &&
           register_game_call(game.address("Toy2::Buzz::CheckParticleCollisions") + 0x12b, native_sound, fifty_coin_jingle, reason);
}

void coins_frame(Game& game, World& state, bool after) {
    const int file = game.file();
    if (after && !tick.active) return;
    tick.active = false;
    if (!state.ready || file % 3 == 0) return;
    const Level& map = coin_map::levels[file - 1 - file / 3];
    auto& table = game.at<PickupTable>("Toy2::Collectables::g_pickupTable");
    if (!matches_level(table, map) || (after && level.map != &map)) return;
    if (after) {
        ground_events(table);
        report_coins(state);
        const int money = wallet(state, tick.owned | tick.earned);
        if (tick.shop_opened) {
            Id slot = level.shop;
            for (const auto& price : state.options.at("hamm_shop_prices").at(level.name)) {
                if (price.get<int>() <= money) state.check(slot);
                ++slot;
            }
        }
        set_balance(game, money);
        return;
    }

    if (level.map != &map) bind_level(map);
    tick = {};
    tick.active = true;
    tick.hamm_mode = state.option("hamm_checks");
    tick.cap = state.options.at("coin_totals").at(level.name).get<int>();
    if (state.option("coinsanity")) tick.bundle_size = state.option("coinsanity_checks_bundle_size");
    const auto coins = state.local.find("coins");
    for (int i = 1; i <= map.sources; ++i) {
        const Id check = level.descriptors + i;
        if (tick.bundle_size == 1) tick.owned[i] = state.pending_ids.count(check) || state.checked_ids.count(check);
        else tick.owned[i] = coins != state.local.end() && coins->contains(level.keys[i]);
    }
    for (std::size_t i = 0; i < map.ground_count; ++i) {
        const auto index = map.ground[i];
        if (!index || tick.owned[index]) table.records[i].y = hidden;
        else if (table.records[i].y != hidden && table.records[i].flags == ground_flags) tick.present.set(index);
    }
    restore_actors(game, map, state);
    tick.money = wallet(state, tick.owned);
    set_balance(game, tick.money);
    tick.hud_timer = game.at<std::int16_t[11]>("Toy2::g_hudWidgetTimers")[2];
    tick.hamm_checked = state.checked(level.hamm_token);
    if (tick.hamm_mode != 1 || tick.hamm_checked) game.at<int>("Toy2::Gadget::g_unk830D1C") = 1;
}
} // namespace ap
