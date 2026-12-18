# Souls and NPC Shuffle on PC

## Actor identity

The [PC soul tables](../src/souls.cpp) map 70 items: 21 NPC souls, 10 missing toy souls, 12 enemy souls, 12 hazard souls, one lock soul, 10 miniboss souls and four boss souls. Most actors are identified by creature ID. Four NPCs share an ID with a collectible of the same species. Their level file and actor slot distinguish Sarge (`2:6`) from the soldiers, Mother Duck (`5:19`) from the ducklings, and Mama Mouse (`10:0`) and Papa Mouse (`10:22`) from the missing mice. Planes and their boxes share one soul.

The APWorld grants souls listed in `omit_souls` as starting items if the seed would otherwise shuffle them. If the Final Showdown requires Woody, for example, `omit_souls: [Woody]` satisfies that requirement when the PC client receives the starting Soul of Woody.

Each frame, the client flags actors missing a required soul so the game omits them from the active list before AI, damage, collision and rendering. Their identity and health stay intact. A hidden lock still holds its door closed, and a hidden toy grants no pickup. Receiving a soul can restore its actor during the same visit without sending a location check. In regular levels only the miniboss arena waits for its miniboss soul.

## Hazards

The twelve hazard souls belong to Enemy Souls. While a hazard's soul is missing, the client ends its particles in the frame that creates them, gives the level script empty point records for the fans and flame vents, keeps the fan blades still, silences the hazard's spawn sound and skips the two laser calls in Al's Space Land. A soul covers only its own levels, and receiving it brings the hazard back at its next spawn.

## Boss stages

- **Toy Barn Encounter:** With Boss Souls on, the mothership waits for the Soul of Toy Barn Encounter. With Enemy Souls on, each wave waits for the souls of its reinforcements and for Buzz to defeat them. The fight can start before all five reinforcement souls have arrived. Both boss rewards require a genuine clear.
- **Prospector Showdown:** Souls gate the fight separately from level entry. With `require_final_showdown_souls` enabled, Miniboss Souls requires Stinky Pete, Gunslinger and Blacksmith; Boss Souls alone requires only Stinky Pete. Independently, `require_woody_jessie_souls` can require Woody, Jessie or both, even when all soul groups are off.

## NPC Shuffle and Rexsanity

With NPC Shuffle, `npc_spots` maps each regular level name to the spots of its shuffled NPCs: Hamm, the Missing Toys giver, Rex, Mr. Potato Head where the level has him, and the race giver of Construction Yard, Alleys and Gullies, Al's Penthouse and Airport Infiltration. A spot is the usual place of one of them (`hamm`, `mt`, `potato`, `rex`, `race`) or, in Hide N Seek, one of Rex's five hiding spots of the level (`rex1` to `rex5`). On level entry the client moves each NPC whose spot is not his own place to that spot, facing the point where Buzz stands to talk. He keeps his conversation, check and token, and Buzz's touch does not push him off the spot. The token appears at the spot's token point from the APWorld. Without one, a token on another NPC's usual place appears where that NPC's token does, and any other token appears 400 units toward Buzz's talk point and 750 above the spot. An NPC on a hiding spot does not call out. Souls hide and show an NPC on any spot. With `rexsanity` enabled, the client checks one location per regular level when the native dialogue starts with Rex's actor slot and dialogue record, wherever he stands.

A moved race giver's five items stand on the APWorld's course for his spot. His race lasts as long as the APWorld's rule gives it: 5% more than its time for that spot or, for a spot without a time, than the game's race in that level, rounded up to whole seconds and at most 99. With Bullseye moved, leaving the rooms around his home does not end his race.

`/explain` uses the route requirements of the spot where a moved NPC stands. For a moved race giver, the rules and videos are those of the APWorld's race from that spot. In Hide N Seek it withholds the spot's name and videos until the level is a key of `rex_hints`.

The build reads the hiding spots, the shifts and turns of single NPCs on a spot, the token points and the race courses from the matching APWorld with [tools/convert-npcs.py](../tools/convert-npcs.py) and the hiding spots' area names and the rules of the moved races with [tools/convert-routes.py](../tools/convert-routes.py), and embeds them in the ASI. The PC game supplies the usual places, Buzz's talk points there and each NPC's dialogue camera path. The client moves a copy of that path for his conversation. On the Elevator Hop lift and the Tarmac Trouble plane, the NPC, his token and the camera of his conversation follow the moving platform; the plane can also turn. Buzz keeps his talk point there through the NPC's conversation and the camera cut that shows his token; the game alone lets a standing Buzz drift on both.
