// Representative APWorld routes for the host command test.
constexpr VideoRoute video_routes[] = {
    {"Andy's House - Hamm's 50 Coins Token", "Hamm's 50 Coins Token (Andy's House)", "Andy's House", "", {"Double Jump or Ledge Grab or Pole Climb", "(always)", "", ""}, {{"Soul of Hamm", "npc_souls"}}},
    {"Andy's House - Missing Toys Token", "Missing Toys Token (Andy's House)", "Andy's House", "", {"Pole Climb or (Double Jump and Ledge Grab)", "", "", ""}, {{"Soul of Bo Peep", "npc_souls"}}},
    {"Andy's House - Race Token", "Race Token (Andy's House)", "Andy's House", "", {"", "", "", ""}, {{"Soul of RC Car", "npc_souls"}}},
    {"Andy's House - Give Potato Head His Ear", "Give Potato Head His Ear", "Andy's House", "", {"", "", "", ""}, {{"Soul of Mr. Potato Head", "npc_souls"}}},
    {"Andy's House - Talk to Rex", "Talk to Rex - Andy's House", "Andy's House", "", {"", "", "", ""}, {{"Soul of Rex", "npc_souls"}}},
    {"Construction Yard - Worker Tike (Bulldozer)", "Worker Tike (Bulldozer) - Construction Yard", "Construction Yard", "", {"Double Jump and Ledge Grab", "Double Jump", "", ""}, {{"Soul of Worker Tike", "missing_toy_souls"}}},
    {"Construction Yard - Coin - SW Area - Above Cinderblock", "Construction Yard - SW Area - Above Cinderblock - Coin", "Construction Yard", "", {"Double Jump or Ledge Grab", "", "", ""}, {}},
    {"Alleys and Gullies - Coin - Floor 3 Windowsills - 2nd Zipline #1", "Alleys and Gullies - Floor 3 Windowsills - 2nd Zipline #1 - Coin", "Alleys and Gullies", "", {"Visor and Pole Climb and Rope Sliding and Grappling Hook and (Ledge Grab or Double Jump)", "", "", ""}, {}},
    {"Alleys and Gullies - Coin - Floor 3 Windowsills - 2nd Zipline #2", "Alleys and Gullies - Floor 3 Windowsills - 2nd Zipline #2 - Coin", "Alleys and Gullies", "", {"Visor and Pole Climb and Rope Sliding and Grappling Hook and (Ledge Grab or Double Jump)", "Double Jump and Ledge Grab and Pole Climb and Visor and Grappling Hook", "Double Jump and Pole Climb and Visor and Grappling Hook", ""}, {}},
    {"Alleys and Gullies - Coin - Floor 3 Windowsills - 2nd Zipline #3", "Alleys and Gullies - Floor 3 Windowsills - 2nd Zipline #3 - Coin", "Alleys and Gullies", "", {"Visor and Pole Climb and Rope Sliding and Grappling Hook and (Ledge Grab or Double Jump)", "Double Jump and Ledge Grab and Pole Climb and Visor and Grappling Hook", "Double Jump and Pole Climb and Visor and Grappling Hook", ""}, {}},
    {"Al's Toy Barn - Coin - Shipping - Tall Stack near Battery", "Al's Toy Barn - Shipping - Tall Stack near Battery - Coin", "Al's Toy Barn", "", {"Double Jump and Hover Boots", "Hover Boots", "", ""}, {}},
    {"Al's Toy Barn - Coin - Shipping - Tallest Stack near Chick", "Al's Toy Barn - Shipping - Tallest Stack near Chick - Coin", "Al's Toy Barn", "", {"Double Jump and Hover Boots", "Hover Boots and Ledge Grab", "", ""}, {}},
    {"Al's Toy Barn - Chick - Shipping Boxes", "Chick (Shipping Boxes) - Al's Toy Barn", "Al's Toy Barn", "", {"Double Jump and Hover Boots", "Hover Boots and Ledge Grab", "", ""}, {{"Soul of Chick", "missing_toy_souls"}}},
    {"Bombs Away! - Defeat Reward 1", "Defeat Bomb's Away! - Reward 1", "Bombs Away!", "", {"Laser or Spin or Stomp", "", "", ""}, {{"Soul of Bombs Away", "boss_souls"}}},
    {"Al's Penthouse - Hamm's 50 Coins Token", "Hamm's 50 Coins Token - Al's Penthouse", "Al's Penthouse", "", {"Laser and (Double Jump or Visor)", "Laser or Spin or (Double Jump and Ledge Grab and Stomp)", "", ""}, {{"Soul of Hamm", "npc_souls"}, {"Soul of Lock", "lock_souls"}}},
    {"Al's Penthouse - Missing Toys Token", "Missing Toys Token - Al's Penthouse", "Al's Penthouse", "", {"Visor and Laser and Double Jump", "", "", ""}, {{"Soul of Jessie", "npc_souls"}, {"Soul of Lock", "lock_souls"}}},
    {"Al's Penthouse - Race Token", "Race Token - Al's Penthouse", "Al's Penthouse", "", {"Ledge Grab", "Double Jump", "", ""}, {{"Soul of Bullseye", "npc_souls"}}},
    {"Al's Penthouse - Talk to Rex", "Talk to Rex - Al's Penthouse", "Al's Penthouse", "", {"", "", "", ""}, {{"Soul of Rex", "npc_souls"}}},
    {"Andy's House - Talk to Rex - Hiding Spot 1", "Talk to Rex - Andy's House - Hiding Spot 1", "Andy's House", "Crib", {"(Double Jump or Ledge Grab) and Push and Pole Climb and Rope Sliding and Visor", "Double Jump or (Ledge Grab and Pole Climb and Push)", "", ""}, {{"Soul of Rex", "npc_souls"}}},
    {"Andy's House - Talk to Rex - Hiding Spot 2", "Talk to Rex - Andy's House - Hiding Spot 2", "Andy's House", "Attic", {"Pole Climb and (Double Jump or (Push and Ledge Grab))", "", "", ""}, {{"Soul of Rex", "npc_souls"}}},
    {"Al's Penthouse - Talk to Rex - Hiding Spot 2", "Talk to Rex - Al's Penthouse - Hiding Spot 2", "Al's Penthouse", "Bathroom", {"Laser and Stomp and Double Jump and Ledge Grab", "Double Jump and Ledge Grab and Stomp", "", ""}, {{"Soul of Rex", "npc_souls"}, {"Soul of Lock", "lock_souls"}}},
    {"Al's Penthouse - Race Token - hamm", "Race Token - Al's Penthouse - Hamm's Spot", "Al's Penthouse", "Hamm's Spot", {"Laser and Stomp and Double Jump and Ledge Grab", "Double Jump and Ledge Grab and Stomp", "", ""}, {{"Soul of Bullseye", "npc_souls"}}},
};
constexpr const char* video_sheet_urls[] = {
    "https://fixture.invalid/?gid=1800687108", "https://fixture.invalid/?gid=1394765863",
    "https://fixture.invalid/?gid=71677363", "https://fixture.invalid/?gid=694451198",
};
