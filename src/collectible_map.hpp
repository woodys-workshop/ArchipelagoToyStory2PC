#pragma once

namespace ap::collectibles {

struct Toy { int slot, creature; const char* place; };
struct ToyLevel {
    int file;
    const char* item;
    const char* bundle;
    Toy toys[5];
    const char* behaviour;
    unsigned collect_call;
};

// Slots are indices in the PC actor array. The call is the native removal in that toy's pickup branch.
constexpr ToyLevel toy_levels[] = {
    {1, "Sheep", "5 Sheep", {{6, 6, "Basement"}, {7, 6, "Living Room"}, {4, 6, "Kitchen"}, {3, 6, "Attic"}, {5, 6, "Garage"}},
        "Toy2::CreatureBehaviour::Sheep", 0x45},
    {2, "Soldier", "5 Soldiers", {{4, 13, "Molehill"}, {2, 13, "Clothes Line"}, {5, 13, "Swing"}, {1, 13, "Pool Plant"}, {3, 13, "Tree"}},
        "Toy2::CreatureBehaviour::Army", 0x6f},
    {4, "Worker Tike", "5 Worker Tikes", {{16, 19, "Wheelbarrow"}, {25, 19, "Filing Cabinets"}, {15, 19, "Bulldozer"},
        {19, 19, "Construction Floor 1"}, {22, 19, "Boss Arena"}},
        "Toy2::CreatureBehaviour::LTyke", 0x92},
    {5, "Duck", "5 Ducks", {{24, 43, "Pool Behind Construction"}, {25, 43, "Hidden Near Race"}, {23, 43, "Incline Parasol"},
        {21, 43, "Window Sill"}, {26, 43, "Rain Gutter"}},
        "Toy2::CreatureBehaviour::Ducks", 0xa1},
    {7, "Chick", "5 Chicks", {{6, 28, "Complete Race"}, {4, 28, "Gumball Machines"}, {5, 28, "Shipping Boxes"},
        {2, 28, "Near Basketballs"}, {3, 28, "End of Long Aisle"}},
        "Toy2::CreatureBehaviour::Chick", 0x94},
    {8, "Alien", "5 Aliens", {{5, 38, "Ballpit"}, {6, 38, "Planet Mobile"}, {3, 38, "End of Race"},
        {7, 38, "Middle of Zurg Aisle"}, {4, 38, "End of Zurg Aisle"}},
        "Toy2::CreatureBehaviour::Martian", 0x9b},
    {10, "Mouse", "5 Mice", {{1, 23, "Electrical Room"}, {5, 23, "Next to Rex"}, {3, 23, "Control Room"},
        {2, 23, "Side of Elevator Shaft"}, {4, 23, "Top of Elevator"}},
        "Toy2::CreatureBehaviour::Mouse", 0xb8},
    {11, "Critter", "5 Critters", {{3, 40, "Living Room"}, {6, 40, "Kitchen"}, {5, 40, "Bathroom"}, {7, 40, "Train Bed"}, {4, 40, "Woody Room"}},
        "Toy2::CreatureBehaviour::Rabid", 0x9a},
    {13, "Passenger Tike", "5 Passenger Tikes", {{4, 50, "Near Start"}, {0, 50, "Top of Conveyor Belts"}, {2, 52, "Near Boss Arena"},
        {3, 51, "Top of Jet"}, {1, 51, "Scaffolding"}},
        "Toy2::CreatureBehaviour::Pilot", 0x9b},
    {14, "Luggage", "5 Luggage", {{43, 59, "Top of Plane"}, {41, 59, "Zone 2 Cart"}, {44, 59, "Zone 8"},
        {42, 59, "Zone 6 Conveyor Belt"}, {45, 59, "Zone 4"}},
        "Toy2::CreatureBehaviour::Luggage", 0x4c},
};

struct Part { int file, link; const char* name; };
constexpr Part parts[] = {
    {1, 70, "Ear"}, {4, 109, "Eye"}, {7, 63, "Arm"}, {10, 111, "Foot"}, {13, 63, "Mouth"},
};

// With racing_parts_sanity, a level's race starts once its five parts are received.
struct RacePart { int file; const char* item; const char* bundle; const char16_t* russian; };
constexpr RacePart race_parts[] = {
    {4, "Wrench", "5 Wrenches", u"5 ключей"}, {5, "Bone", "5 Bones", u"5 косточек"},
    {11, "Horseshoe", "5 Horseshoes", u"5 подков"}, {13, "Dumbbell", "5 Dumbbells", u"5 гантелей"},
};

struct Gadget {
    const char* name;
    const char* table;
    int bit, scale;
};
constexpr Gadget gadgets[] = {
    {"Cosmic Shield", "Toy2::Gadget::g_shieldUnlockTable", 1, 8},
    {"Rocket Boots", "Toy2::Gadget::g_rocketUnlockTable", 2, 4},
    {"Disc Launcher", "Toy2::Gadget::g_discUnlockTable", 4, 4},
    {"Hover Boots", "Toy2::Gadget::g_hoverUnlockTable", 8, 4},
    {"Grappling Hook", "Toy2::Gadget::g_grappleUnlockTable", 16, 4},
};

enum class Kind { Life, Battery, Laser, Hint };
struct Pickup { int file, link; Kind kind; const char* place; };
constexpr Pickup pickups[] = {
    {1, 80, Kind::Life, "Crib"}, {1, 61, Kind::Life, "Living Room"}, {1, 56, Kind::Life, "Garage"},
    {1, 52, Kind::Battery, "Andy's Room"}, {1, 51, Kind::Battery, "Attic"}, {1, 50, Kind::Battery, "Basement"},
    {1, 55, Kind::Battery, "Garage"}, {1, 53, Kind::Battery, "Living Room"}, {1, 54, Kind::Battery, "Handrail"},
    {1, 81, Kind::Laser, ""},
    {1, 64, Kind::Hint, "Andy's Room Bookshelf"}, {1, 68, Kind::Hint, "Andy's Room Bed"},
    {1, 69, Kind::Hint, "Andy's Room Dresser Shelf"}, {1, 66, Kind::Hint, "Andy's Room Crib"},
    {1, 65, Kind::Hint, "Top of Stairs"}, {1, 71, Kind::Hint, "Attic"}, {1, 67, Kind::Hint, "Bottom of Stairs"},
    {1, 62, Kind::Hint, "Top of Garage"}, {1, 63, Kind::Hint, "Living Room Recliner"},

    {2, 58, Kind::Life, "Top of Swing"}, {2, 100, Kind::Laser, ""},
    {2, 54, Kind::Battery, "Lawnmower Yard"}, {2, 55, Kind::Battery, "Washing Machine"},
    {2, 53, Kind::Battery, "Pool Yard"}, {2, 56, Kind::Battery, "Swing"}, {2, 57, Kind::Battery, "Top of Tree"},
    {2, 70, Kind::Hint, "Lawnmower Yard"},

    {3, 50, Kind::Laser, ""},
    {4, 115, Kind::Life, "Top of Bulldozer"}, {4, 106, Kind::Life, "Roof of Green Building"}, {4, 122, Kind::Laser, ""},
    {4, 105, Kind::Battery, "Bulldozer"}, {4, 103, Kind::Battery, "Boss Arena Front Left"},
    {4, 101, Kind::Battery, "Boss Arena Back Left"}, {4, 102, Kind::Battery, "Boss Arena Back Right"},
    {4, 116, Kind::Hint, "Paint Can Room"},

    {5, 91, Kind::Life, "Pool Behind Construction"}, {5, 93, Kind::Life, "Lily Pad Behind Race"}, {5, 92, Kind::Life, "Window Sill"},
    {5, 110, Kind::Laser, ""}, {5, 95, Kind::Battery, "Behind Construction"}, {5, 96, Kind::Battery, "Balcony Fence"},
    {5, 94, Kind::Battery, "Boss Arena"},
    {6, 51, Kind::Battery, "Back Right"}, {6, 50, Kind::Battery, "Back Left"},
    {6, 49, Kind::Battery, "Front Left"}, {6, 48, Kind::Battery, "Front Right"},

    {7, 58, Kind::Life, "Tennis Ball Isle"}, {7, 100, Kind::Laser, ""},
    {7, 53, Kind::Battery, "Gumball Machine"}, {7, 55, Kind::Battery, "Ventilation Shaft"}, {7, 54, Kind::Battery, "Between Bicycles"},
    {7, 56, Kind::Battery, "Cardboard Boxes"}, {7, 57, Kind::Battery, "Boss Arena"}, {7, 70, Kind::Hint, "Hay Bale Ride"},

    {8, 54, Kind::Life, "Planet Mobile"}, {8, 100, Kind::Laser, ""},
    {8, 59, Kind::Battery, "Boss Arena"}, {8, 58, Kind::Battery, "Arcade Cabinet"}, {8, 56, Kind::Battery, "Blue Shelves"},
    {8, 57, Kind::Battery, "Red Shelf"}, {8, 55, Kind::Battery, "Race Blue Shelf"},
    {9, 49, Kind::Battery, "South"}, {9, 51, Kind::Battery, "North"}, {9, 50, Kind::Battery, "East"}, {9, 48, Kind::Battery, "West"},

    {10, 120, Kind::Laser, ""}, {10, 114, Kind::Hint, "East Shortcut Fan"}, {10, 113, Kind::Hint, "West Shortcut Fan"},
    {10, 112, Kind::Hint, "Control Room"},

    {11, 112, Kind::Life, "Fireplace"}, {11, 118, Kind::Laser, ""}, {11, 107, Kind::Battery, "Under Table"},
    {11, 111, Kind::Battery, "Bathroom"}, {11, 109, Kind::Battery, "Kitchen"}, {11, 108, Kind::Battery, "Train Bed"},
    {11, 110, Kind::Battery, "Television"}, {11, 120, Kind::Hint, "Bathtub"}, {11, 119, Kind::Hint, "Train Bed"},

    {13, 69, Kind::Laser, ""}, {13, 54, Kind::Battery, "Luggage Pile"}, {13, 55, Kind::Battery, "Near Hidden Token"},
    {13, 53, Kind::Battery, "Boss Arena"},
    {14, 114, Kind::Life, "Zone 6"}, {14, 170, Kind::Laser, ""}, {14, 106, Kind::Battery, "Road Opposite Zone 8"},
    {14, 111, Kind::Battery, "Helicopter Pad"}, {14, 108, Kind::Battery, "Zone 3"}, {14, 107, Kind::Battery, "Green Slime Maze"},
    {14, 105, Kind::Battery, "Boss Arena"}, {14, 150, Kind::Hint, "Light Puzzle"},
};

}
