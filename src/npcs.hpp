#pragma once

#include <algorithm>
#include <string_view>

namespace ap {
enum Role { Hamm, ToyOwner, Potato, Rex, RaceGiver };
inline constexpr const char* role_names[] = {"hamm", "mt", "potato", "rex", "race"}; // A role's key in npc_spots, and the id of its own spot.
struct Speaker { int slot, record; };
// The NPCs of a regular level: the actor slot and first talk record that its script passes for Hamm, the Missing Toys giver,
// Mr. Potato Head (slot -1: none), Rex and the race giver, and the mission dialogue's words for the toys and the part.
struct Cast {
    int file;
    Speaker role[5];
    const char* toys;
    const char* part;
    const char16_t* russian_toys;
    const char16_t* russian_part;
};
inline constexpr Cast casts[] = {
    {1, {{30,29}, {1,28}, {31,25}, {35,39}, {29,27}}, "sheep", "Ear", u"овечек", u"ухо"},
    {2, {{15,8}, {6,7}, {-1,0}, {27,11}, {29,5}}, "troops", "", u"солдат", u""},
    {4, {{20,29}, {18,32}, {21,30}, {17,35}, {26,31}}, "little tikes", "Eye", u"малышей", u"глаз"},
    {5, {{20,15}, {19,16}, {-1,0}, {34,20}, {18,14}}, "ducklings", "", u"утят", u""},
    {7, {{1,3}, {12,4}, {14,2}, {31,11}, {13,8}}, "chicks", "Arm", u"цыплят", u"руку"},
    {8, {{0,10}, {2,11}, {-1,0}, {41,5}, {1,12}}, "aliens", "", u"пришельцев", u""},
    {10, {{6,29}, {0,30}, {7,37}, {23,38}, {22,33}}, "mice", "Foot", u"мышат", u"ногу"},
    {11, {{0,15}, {1,17}, {-1,0}, {12,20}, {2,18}}, "critters", "", u"зверьков", u""},
    {13, {{6,29}, {7,33}, {8,31}, {33,34}, {5,30}}, "passenger tikes", "Mouth", u"пассажиров", u"рот"},
    {14, {{39,2}, {40,3}, {-1,0}, {47,10}, {38,4}}, "pieces of luggage", "", u"чемоданов", u""},
};
inline const Cast* cast_of(int file) {
    for (const auto& cast : casts) if (cast.file == file) return &cast;
    return nullptr;
}
// A spot id of npc_spots: 0-4 for the place where that role normally stands, 5-9 for Rex's hiding spots, -1 otherwise.
inline int spot_index(std::string_view id) {
    for (int role = 0; role < 5; ++role) if (id == role_names[role]) return role;
    return id.size() == 4 && id.substr(0, 3) == "rex" && id[3] >= '1' && id[3] <= '5' ? 4 + id[3] - '0' : -1;
}
// The number of a hiding spot of Rex, or 0 for the place of a role.
inline int hiding_spot(std::string_view id) { return std::max(0, spot_index(id) - 4); }
}
