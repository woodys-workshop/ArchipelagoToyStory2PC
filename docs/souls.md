# Souls and Rex on PC

## Actor identity

The [PC soul table](../src/souls.cpp) maps 58 items: 21 NPC souls, 10 missing toy souls, 12 enemy souls, one lock soul, 10 miniboss souls and four boss souls. Most actors are identified by creature ID. Four NPCs share an ID with a collectible of the same species. Their level file and actor slot distinguish Sarge (`2:6`) from the soldiers, Mother Duck (`5:19`) from the ducklings, and Mama Mouse (`10:0`) and Papa Mouse (`10:22`) from the missing mice. Planes and their boxes share one soul.

APWorld 4.0.1 grants souls listed in `omit_souls` as starting items if the seed would otherwise shuffle them. If the Final Showdown requires Woody, for example, `omit_souls: [Woody]` satisfies that requirement when the PC client receives the starting Soul of Woody.

Each frame, the client flags actors missing a required soul so the game omits them from the active list before AI, damage, collision and rendering. Their identity and health stay intact. A hidden lock still holds its door closed, and a hidden toy grants no pickup. Receiving a soul can restore its actor during the same visit without sending a location check. In regular levels only the miniboss arena waits for its miniboss soul.

## Boss stages

- **Toy Barn Encounter:** With Boss Souls on, the mothership waits for the Soul of Toy Barn Encounter. With Enemy Souls on, each wave waits for the souls of its reinforcements and for Buzz to defeat them. The fight can start before all five reinforcement souls have arrived. Both boss rewards require a genuine clear.
- **Prospector Showdown:** Souls gate the fight separately from level entry. With `require_final_showdown_souls` enabled, Miniboss Souls requires Stinky Pete, Gunslinger and Blacksmith; Boss Souls alone requires only Stinky Pete. Independently, `require_woody_jessie_souls` can require Woody, Jessie or both, even when all soul groups are off.

## Rex Hide 'n Seek

With `rexsanity` enabled, the client checks one location per regular level when the native dialogue starts with Rex's actor slot and dialogue record. NPC Souls gates Rex in both modes. Normal mode uses his original placement; Hide 'n Seek relocates him and suppresses his idle call.

`/explain` uses the selected spot's route requirements but withholds its area name and videos until the level's `rex_hints` entry matches that spot.

The build reads the 50 placement records from the matching APWorld with [tools/convert-rex.py](../tools/convert-rex.py) and their area names with [tools/convert-routes.py](../tools/convert-routes.py), and embeds them in the ASI. In Hide 'n Seek, `rex_spots` maps each of the ten regular level names to a spot number from 1 to 5; otherwise it is empty. The PC game supplies Rex and the level's dialogue camera path. The client moves a copy of that path for his conversation. On the Elevator Hop lift and Tarmac Trouble plane, both Rex and the camera follow the moving platform; the plane can also turn.

## Checking actors and placements

From the repository root, `python3 tests/run.py --apworld /path/to/toystory2.apworld` generates the placement table and runs the [Souls and Rex tests](../tests/souls.cpp) against isolated game state. For the native hook sites, [tests/soul_regions.py](../tests/soul_regions.py) checks the call instructions, actor handling, arena state and Rex dialogue arguments in all supported original executables. See [Regenerate regional addresses](symbols.md#regenerate-regional-addresses) for the command and inputs.
