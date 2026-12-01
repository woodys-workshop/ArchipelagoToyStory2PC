#include "collectibles.hpp"
#include "api.hpp"
#include "collectible_map.hpp"
#include "hooks.hpp"
#include "russian_subtitle.hpp"
#include "save_binding.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <limits>

namespace ap {
namespace {
using namespace collectibles;

struct Actor {
    std::byte transform[0x14];
    std::int16_t creature;
    std::byte movement[0x2a];
    std::uint16_t flags;
    std::byte ai[0x3c];
    std::int16_t phase;
    std::byte animation[0x1c];
};
static_assert(sizeof(Actor) == 0x9c && offsetof(Actor, flags) == 0x40 && offsetof(Actor, phase) == 0x7e);

struct Record {
    std::int32_t x, y, z;
    std::uint8_t link, flags;
    std::int16_t floor;
};
struct PickupTable {
    std::uint16_t count, type;
    Record records[112];
};
static_assert(sizeof(Record) == 16 && sizeof(PickupTable) == 0x704);
struct LevelGadget { std::uint8_t node, mask; };

constexpr int hidden = std::numeric_limits<std::int32_t>::min();
constexpr int grapple_bit = 16;
// An unhandled category takes the normal disappear-and-sparkle path without granting anything.
constexpr int check_only = 17;
constexpr int categories[] = {3, 0, 10, 4}; // Collectables::Classify results, in Kind order.
constexpr const char* pickup_names[] = {"Life - ", "Battery - ", "Green Laser", "Hint Block - "};

struct Check {
    Id id = 0;
    bool done = false;
    bool touched = false;
};
struct LinkedCheck {
    const Pickup* source;
    Record* record;
    Check check;
};
struct Visit {
    int file = 0;
    bool in_frame = false;
    const ToyLevel* toys = nullptr;
    std::string toy_reward;
    std::array<Check, 5> toy_checks{};
    std::vector<LinkedCheck> pickups;
    const Part* part = nullptr;
    std::string part_item, part_return;
    Record* part_record = nullptr;
    Check found;
    bool returned = false, can_return = false;
    std::uint8_t native_reward = 0;
    int gadget_bits = 0;
    std::vector<std::pair<Record*, std::uint8_t>> grapple_refills;
};
Visit visit;
Game* game = nullptr;
void (*native_kill)(Actor*, int) = nullptr;
int (*native_classify)(int) = nullptr;
void (*native_geometry)() = nullptr;

Check location(const World& state, const std::string& name) {
    auto it = state.locations.find(name);
    if (it == state.locations.end() || !state.active_ids.count(it->second)) return {};
    return {it->second};
}

void refresh(Check& check, const World& state) {
    check.done = state.checked_ids.count(check.id) || state.pending_ids.count(check.id);
}

void report(Check& check, World& state) {
    if (check.touched) {
        state.check(check.id);
        check.touched = false;
    }
}

Record* find_record(int link, int expected_category) {
    auto& table = game->at<PickupTable>("Toy2::Collectables::g_pickupTable");
    if (table.count > std::size(table.records)) return nullptr;
    Record* found = nullptr;
    for (unsigned i = 0; i < table.count; ++i) {
        if (table.records[i].link != link) continue;
        if (found) return nullptr;
        found = &table.records[i];
    }
    return found && native_classify(link) == expected_category ? found : nullptr;
}

void hide(Record& record) {
    if (record.y == hidden) return;
    record.y = hidden;
    auto scale = reinterpret_cast<void (*)(int, int, int, int)>(game->address("Nu3D::Link::SetScaleFromFixedOffsets"));
    scale(record.link, 0, 0, 0);
}

void place_battery(const World& state) {
    const int option = state.option("easier_battery_placement");
    const bool tree = visit.file == 2 && (option & 2);
    const bool arena = visit.file == 5 && (option & 1);
    if (!tree && !arena) return;
    auto* record = find_record(tree ? 57 : 94, 0);
    if (!record || record->y == hidden) return;
    if (tree) {
        record->x = 8792;
        record->y = -15391;
        record->z = 7372;
    } else {
        record->y = -21731;
    }
    auto move = reinterpret_cast<void (*)(int, int, int, int)>(game->address("Nu3D::Link::SetPositionRawAndCommit"));
    move(record->link, record->x, record->y, record->z);
}

void bind_checks(const World& state) {
    const std::string prefix = std::string(level_name(visit.file)) + " - ";
    for (const auto& level : toy_levels) {
        if (level.file != visit.file) continue;
        visit.toys = &level;
        visit.toy_reward = prefix + "Missing Toys Token";
        for (unsigned i = 0; i < visit.toy_checks.size(); ++i)
            visit.toy_checks[i] = location(state, prefix + level.item + " - " + level.toys[i].place);
    }
    for (const auto& part : parts) {
        if (part.file != visit.file) continue;
        visit.part = &part;
        visit.part_item = std::string("Missing ") + part.name;
        visit.part_return = prefix + "Give Potato Head His " + part.name;
        visit.found = location(state, prefix + visit.part_item);
        visit.part_record = find_record(part.link, -1);
    }
    for (const auto& pickup : pickups) {
        if (pickup.file != visit.file) continue;
        int kind = static_cast<int>(pickup.kind);
        Check check = location(state, prefix + pickup_names[kind] + pickup.place);
        if (!check.id) continue;
        if (auto* record = find_record(pickup.link, categories[kind]))
            visit.pickups.push_back({&pickup, record, check});
    }
}

LevelGadget& native_part() {
    return game->at<LevelGadget[16]>("Toy2::Gadget::g_levelGadgets")[visit.file - 1];
}

int gadget_bits(const World& state) {
    int bits = 0;
    for (const auto& gadget : gadgets) {
        if (state.count(std::string(gadget.name) + " - " + std::string(level_name(visit.file)))) bits |= gadget.bit;
    }
    return bits;
}

void set_bits(int bits) {
    auto& unlocks = game->at<std::uint16_t>("Toy2::g_playerUnlocks");
    unlocks = static_cast<std::uint16_t>((unlocks & ~31u) | bits);
}

void lock_grapple_refills() {
    if ((visit.file != 5 && visit.file != 10) || (visit.gadget_bits & grapple_bit)) return;
    auto& table = game->at<PickupTable>("Toy2::Collectables::g_pickupTable");
    if (table.count > std::size(table.records)) return;
    for (unsigned i = 0; i < table.count; ++i) {
        auto& record = table.records[i];
        // Native geometry locks the boxed pack. Loose grapple packs keep their authored radius.
        if (record.link < 48 || !(record.flags & 0x7f) || native_classify(record.link) != 6) continue;
        visit.grapple_refills.emplace_back(&record, record.flags & 0x7f);
        record.flags &= 0x80;
    }
}

void apply_new_gadgets(const World& state) {
    int bits = gadget_bits(state);
    int added = bits & ~visit.gadget_bits;
    for (const auto& gadget : gadgets) {
        if (!(added & gadget.bit)) continue;
        auto apply = reinterpret_cast<void (*)(const void*, int)>(game->address("Toy2::Gadget::ApplyUnlockToGeometry"));
        apply(reinterpret_cast<const void*>(game->address(gadget.table)), gadget.scale);
    }
    if (added & grapple_bit) {
        for (auto [record, radius] : visit.grapple_refills) record->flags |= radius;
        visit.grapple_refills.clear();
    }
    visit.gadget_bits = bits;
    set_bits(bits);
}

void restore_part(const World& state) {
    if (!visit.part) return;
    refresh(visit.found, state);
    if (visit.found.done && visit.part_record && visit.part_record->link == visit.part->link) hide(*visit.part_record);

    const int node = native_part().node;
    const bool returned = state.checked(visit.part_return);
    if (returned && !visit.returned) {
        auto show = reinterpret_cast<void (*)(int, int)>(game->address("Toy2::ShowModelNode"));
        show(9, node);
        if (node == 1) {
            for (int arm_node : {11, 12, 15}) show(9, arm_node);
        }
    }
    visit.returned = returned;
    visit.can_return = !returned && state.count(visit.part_item) > 0;
    int held = visit.can_return ? -node : node;
    game->at<int>("Toy2::Gadget::g_unk830D48") = returned ? 0 : held;
}

int received_toys(const World& state) {
    return state.count(visit.toys->bundle) ? 5 : std::min(5, state.count(visit.toys->item));
}

void geometry() {
    const int file = game->file();
    std::lock_guard lock(world_mutex);
    visit = {};
    if (!world.ready || !save_binding_ready() || file < 1 || file > 15) {
        native_geometry();
        return;
    }
    visit.file = file;
    bind_checks(world);
    visit.gadget_bits = gadget_bits(world);
    set_bits(visit.gadget_bits);
    // The same mask normally hides the world part on entry and grants the gadget at turn-in.
    auto& mask = native_part().mask;
    const auto saved = mask;
    mask = 0;
    native_geometry();
    mask = saved;
    lock_grapple_refills();
    restore_part(world);
    // The HUD plays the five-toy sound when its previous displayed count differs from five.
    if (visit.toys) game->at<int>("Toy2::g_unk830E38") = received_toys(world);
    place_battery(world);
}

void collect_toy(Actor* actor, int mode) {
    if (visit.in_frame && visit.toys && mode == 2) {
        // Each hooked pickup branch has just incremented the NPC's toy counter.
        --game->at<int>("Toy2::g_collectionCount");
        auto& actors = game->at<Actor[64]>("Toy2::g_levelActors");
        for (unsigned i = 0; i < visit.toy_checks.size(); ++i) {
            const auto& toy = visit.toys->toys[i];
            if (actor != &actors[toy.slot] || actor->creature != toy.creature || actor->phase != 102) continue;
            auto& check = visit.toy_checks[i];
            check.touched = check.id && !check.done;
            break;
        }
    }
    native_kill(actor, mode);
}

int classify_touch(int link) {
    int category = native_classify(link);
    if (!visit.in_frame) return category;
    if (visit.part && category == -1) {
        if (visit.part_record && link == visit.part->link && link == visit.part_record->link)
            visit.found.touched = visit.found.id && !visit.found.done;
        return check_only;
    }
    for (auto& pickup : visit.pickups) {
        const auto kind = pickup.source->kind;
        if (pickup.source->link != link || pickup.record->link != link || categories[static_cast<int>(kind)] != category) continue;
        if (kind == Kind::Hint) {
            if (!game->at<int>("Renderer::g_enableCinematicBars")) pickup.check.touched = true;
            return category;
        }
        if (!pickup.check.done) pickup.check.touched = true;
        if (kind == Kind::Life || pickup.check.done) return check_only;
        break;
    }
    return category;
}

void hint_dialogue(LinkedCheck& hint) {
    hint.check.touched = false;
    if (game->at<int>("Renderer::g_enableCinematicBars") != 1 || !game->at<int>("Toy2::Dialogue::g_unk50A518")) return;
    int remaining = 0;
    for (const auto& other : visit.pickups) {
        if (other.source->kind == Kind::Hint && other.source != hint.source && !other.check.done) ++remaining;
    }
    // Text and spacing match the PS1 client.
    const char* text = hint.check.done ? "you've already found ^all^ of us in   ^this level^ buzz!" : "you found me buzz! have an ^ap item^!";
    char progress[96];
    std::string translated;
    if (game->region == "russian") {
        if (hint.check.done && !remaining) translated = russian_subtitle(u"базз, ты уже нашёл ^все блоки^ на ^этом уровне^!");
        else {
            translated = russian_subtitle(hint.check.done ? u"ты уже нашёл меня, базз!" : u"ты нашёл меня, базз! вот ^предмет ап^!");
            if (remaining) translated += russian_subtitle(u" осталось блоков с подсказками: ^") + std::to_string(remaining) + "^.";
        }
        text = translated.c_str();
    } else if (remaining) {
        const char* format = hint.check.done ? "you already found me buzz! you're   still missing ^%d^ %s."
                                             : "you found me buzz! have an ^ap item^! only ^%d^ more %s to go!";
        std::snprintf(progress, sizeof(progress), format, remaining, remaining == 1 ? "hint block" : "hint blocks");
        text = progress;
    }
    // The native cinematic has opened its subtitle box and has not started typing yet.
    auto wrap = reinterpret_cast<int (*)(const char*)>(game->address("Toy2::Dialogue::WrapSubtitleText"));
    wrap(text);
    hint.check.touched = !hint.check.done;
}

void restore_toys(const World& state) {
    if (!visit.toys) return;
    const auto& level = *visit.toys;
    auto& actors = game->at<Actor[64]>("Toy2::g_levelActors");
    for (unsigned i = 0; i < visit.toy_checks.size(); ++i) {
        auto& check = visit.toy_checks[i];
        refresh(check, state);
        auto& actor = actors[level.toys[i].slot];
        if (check.done && actor.creature == level.toys[i].creature && actor.phase == 102) {
            // UpdateActors rebuilds its active list from these slots before any toy behaviour runs.
            actor.creature = 0;
            actor.phase = 0;
            actor.flags &= ~0x203u;
        }
    }
    auto& count = game->at<int>("Toy2::g_collectionCount");
    if (count < 0) return; // The NPC has already accepted the toys during this visit.
    count = state.checked(visit.toy_reward) ? 0 : received_toys(state);
}

} // namespace

bool install_collectible_hooks(Game& target, std::string& reason) {
    game = &target;
    native_kill = reinterpret_cast<decltype(native_kill)>(game->address("Toy2::Actor::Kill"));
    native_classify = reinterpret_cast<decltype(native_classify)>(game->address("Toy2::Collectables::Classify"));
    native_geometry = reinterpret_cast<decltype(native_geometry)>(game->address("Toy2::Gadget::InitLevelUnlockGeometry"));
    const auto pickup_update = game->address("Toy2::Collectables::Interactions");
    const auto level_entry = game->address("Toy2::EnterLevel");
    for (const auto& toys : toy_levels) {
        if (!register_game_call(game->address(toys.behaviour) + toys.collect_call, native_kill, &collect_toy, reason)) return false;
    }
    return register_game_call(pickup_update + 0x2ef, native_classify, &classify_touch, reason) &&
           register_game_call(level_entry + 0x2a0, native_geometry, &geometry, reason);
}

void collectibles_frame(Game& target, World& state, bool after) {
    if (after && visit.in_frame) {
        visit.in_frame = false;
        if (visit.part) native_part().mask = visit.native_reward;
        if (!state.ready || target.file() != visit.file) return;
        for (auto& toy : visit.toy_checks) report(toy, state);
        for (auto& pickup : visit.pickups) {
            if (pickup.source->kind == Kind::Hint && pickup.check.touched) hint_dialogue(pickup);
            report(pickup.check, state);
        }
        report(visit.found, state);
        if (visit.can_return && target.at<int>("Toy2::Gadget::g_unk830D48") == 0) state.check(visit.part_return);
        return;
    }
    if (after || !state.ready || visit.file != target.file()) return;
    apply_new_gadgets(state);
    restore_part(state);
    restore_toys(state);
    for (auto& pickup : visit.pickups) {
        refresh(pickup.check, state);
        if (pickup.check.done && pickup.source->kind != Kind::Hint && pickup.record->link == pickup.source->link) hide(*pickup.record);
    }
    if (visit.part) {
        visit.native_reward = native_part().mask;
        native_part().mask = 0;
    }
    visit.in_frame = true;
}

} // namespace ap
