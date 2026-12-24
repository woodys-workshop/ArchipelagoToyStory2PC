# APWorld rules and shared progress

The PC and PS1 clients use the same `Toy Story 2` game name, item IDs and location IDs. The room does not report which APWorld version generated the seed. The PC client validates the room's `DataPackage` against its expected item and location catalog and reads resolved options from `Connected.slot_data`. Only IDs in `missing_locations` or `checked_locations` are active for the slot.

## Level access and victory

- **Open:** Nonfinal cards require a level unlock unless listed in `starting_levels`. For Prospector Showdown, `goal_conditions` selects which token, ticket and unlock requirements apply.
- **Linear:** Tickets open successive areas; boss cards also use the resolved token gates in `slot_data`. Only the first defeat check waives Bombs Away's token gate. Prospector Showdown requires four tickets and the Linear final token gate. Gate counts come from received items; native save bits only record which rewards the map shows as collected.
- **Missions:** Only a checked Star location marks a mission complete. The client checks a paired Star when it sees the underlying check, including one reported by another client. For separate category goals the APWorld counts reachable objectives in each category. On PC, Star receipts beyond the number of completed missions can cover the remaining deficit in any category or count toward a combined goal. This avoids counting a mission and its own Star receipt twice.
- **Victory:** Required fight souls gate combat separately from level entry. The first clear of each nonfinal boss checks both defeat rewards. The final defeat reports `StatusUpdate` with status `30`; it has no network location ID.

## Native check triggers

Regular token locations trigger on token pickup. Finishing a race, defeating a miniboss or revealing a reward does not send the check. Missing toy spawns each have a check, but the owner's reward requires five **received** toys from that level or its five-toy bundle. A Potato Head part pickup and the return of the received part are separate checks. With Racing Parts Sanity, the race givers of Construction Yard, Alleys and Gullies, Al's Penthouse and Airport Infiltration start their race only after the level's five **received** parts or its five-part bundle.

With Coinsanity off, generation requires 50 reachable coin sources in the level for vanilla Hamm. At runtime, distinct collected sources fund the wallet. With Coinsanity on, only received `Coin Bundle - <level>` items fund it, at `coinsanity_received_bundle_size` per item. Both balances are capped at the level's `coin_totals`. In either mode, talking to vanilla Hamm with a balance of at least 50 reveals his token; collecting it sends the check.

Coinsanity checks count distinct physical sources across visits. `coinsanity_checks_bundle_size` selects individual source IDs (`1`), milestones including a final partial bundle (`2-25`), or one all-coins check per level (`0`). In Shopsanity, speaking to Hamm checks every affordable slot without spending coins. A Hamm shop mission uses the most expensive slot itself as the Star location; the later slot wins a price tie.

## Shared progress

The PC client binds native saves to the authenticated profile and journals earned checks until the room acknowledges them. On reconnect, the room marker, seed, team, slot, settings and active locations must still match. The room must retain all acknowledged checks and the same item receipt history up to the last recorded receipt.

Each profile records spent one-shots before applying their effects. A crash between that write and playback can lose the effect. A fresh profile treats earlier one-shots as spent if the slot already has checked locations. For an existing profile, items received while the game was closed follow the same rules as arrivals on Level Select. A received DeathLink waits for controllable gameplay and is never echoed.

| Archipelago DataStorage key | Value and update rule |
| --- | --- |
| `ts2_pc_room_<team>_<slot>_<seed>` | PC room identity marker. Set atomically with `default` so concurrent clients adopt the same value. |
| `ts2_coins_<team>_<slot>_<seed>` | Merge `<level>:<source>` keys with value `1` using `update`. Regular levels are zero-based, sources one-based. Individual Coinsanity checks use location IDs instead. |
| `ts2_shortcuts_<team>_<slot>_<seed>` | Merge bits with `or`: bit 0 is the Neighborhood rope, 1-3 the Construction Yard lift switches, 4-6 Elevator Hop's fans and power, 7 the Space Land arcade cup and 8-13 the six Penthouse cannons. |
| `ts2_boxes_<team>_<slot>_<seed>` | Merge entries using `update`. `b0` to `b17` are the remembered boxes in the order of `BOXES` in the APWorld's `docs/ts2.lua`, each `[node, progress, x, y, z]` from the game's box table. `s0` to `s4` with value `1` are Andy's Room drawer, the two Neighborhood boards, the Neighborhood car's buttons and the Alleys and Gullies fan button. Entries are never removed. The profile does not journal them: a change made while the room is away is sent only if the room returns during that visit. |
| `ts2_rex_hints_<team>_<slot>` | With NPC Shuffle, merge level names using `update`. A level that is a key has the places of its NPCs revealed; its value is Rex's hiding spot number in that level, or 0. Revealing a level checks no location. |
| `ts2_item_feed_<team>_<slot>_<seed>` | A menu choice replaces the stored mode: 0 Off, 1 Sent, 2 Received, 3 Both. With no saved choice, the mode is Both. |
| `ts2_current_level_<slot>` | Publish the canonical English level name, `Bosses` for boss stages, or `Level Select` in the menus. |
| `ts2_standalone` | Read at login, never written. The Standalone Randomizer's server stores `1`; other rooms have no such key. With `1`, the title menu says **Start Rando** and **Resume Rando** instead of **Start AP** and **Resume AP**, and no player is named in a received line of the item feed, in Hamm's Shop or in an NPC's reward text. |

`/shortcuts off` in the command window stops this profile from restoring and recording the contents of `ts2_shortcuts` and `ts2_boxes`; the room keeps them. A box that the client put back can be pushed back as far as the original game allows.

## Checking the APWorld contract

The [contract checker](../tests/contract.py) reads the local APWorld without executing its code. It checks item and location IDs, the slot data keys and option ranges that the client reads, the list of remembered boxes and the [room fixtures](../tests/fixtures/slot-data.json). With `--packets packets.json`, a captured `Connected` packet tests the active locations for its `slot_data`; a `DataPackage` reply tests the catalog mappings. See [Checking APWorld changes](../README.md#checking-apworld-changes) for the commands.
