#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace ap {
struct Point { int x, y, z; };

// A record of Toy2::g_levelActors. The original executable is i386; its pool always contains 64 of these.
struct Actor {
    Point pos;
    std::int16_t pitch, yaw, roll, animation, creature;
    std::byte model[0x2a];
    std::uint16_t flags;
    std::int16_t visibility;
    int vx, gravity, vz;
    Point boundary, target;
    int target_yaw;
    std::int8_t area;
    std::byte ai[0xd];
    std::int16_t respawn, cooldown, phase;
    std::byte script[0x10];
    int floor;
    std::uint32_t behavior, spawn;
};
static_assert(sizeof(Actor) == 0x9c && offsetof(Actor, flags) == 0x40 && offsetof(Actor, area) == 0x6c &&
              offsetof(Actor, respawn) == 0x7a && offsetof(Actor, phase) == 0x7e && offsetof(Actor, floor) == 0x90);

// Toy2::Collectables::g_pickupTable. A collected record has the hidden y.
struct PickupRecord {
    std::int32_t x, y, z;
    std::uint8_t link, flags;
    std::int16_t floor;
};
struct PickupTable {
    std::uint16_t count, type;
    PickupRecord records[112];
};
static_assert(sizeof(PickupRecord) == 16 && sizeof(PickupTable) == 0x704);
inline constexpr int hidden = std::numeric_limits<std::int32_t>::min();
}
