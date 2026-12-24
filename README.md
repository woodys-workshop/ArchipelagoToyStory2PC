# Archipelago for Toy Story 2 PC

`ToyStory2AP.asi` is a native 32-bit [Archipelago](https://archipelago.gg/) client for the original Windows edition of *Toy Story 2: Buzz Lightyear to the Rescue!* It uses the same `Toy Story 2` game name, item IDs and location IDs as the PS1 client.

## Installation

For guided setup, open the [Toy Story 2 Client](https://github.com/woodys-workshop/Archipelago-Toy-Story-2) in the Archipelago Launcher and choose **PC**. To install manually:

1. Make sure [ToyStory2Fix](https://github.com/cheeseandcereal/ToyStory2Fix/releases) is installed.
2. Download `ToyStory2AP.zip` from the [PC client release](https://github.com/woodys-workshop/ArchipelagoToyStory2PC/releases) matching the APWorld that generated your room (`v4.0.1` for APWorld 4.0.1). Extract its `scripts/` folder into the game folder.
3. Edit `scripts/ToyStory2AP.ini`. Under `[Archipelago]`, set `Enabled=true`, `Server` to your room address including its port, and `Slot` to your case-sensitive slot name. Set `Password` if the room requires one. Save the file and launch the game.

The client tries to connect at startup. To play Archipelago, wait for **Start AP** on the main menu (**Start Rando** in a room of the Standalone Randomizer) and select it. The client retries if the connection drops. Choosing **Start Game** while it is shown pauses connection attempts and lets you play normally with the game's usual save slots. To switch to Archipelago later, return to the title screen or main menu and select **Start AP** when it appears. If **Start AP** does not appear, press F8: the command window shows the reason, such as a room from another APWorld version. If F8 opens no window, the client did not start: check `Enabled=true` and read `scripts/ToyStory2AP/ToyStory2AP.log`.

## Compatibility

The ASI targets Windows 8 or newer and is tested with the `dsound.dll` loader distributed with [ToyStory2Fix](https://github.com/cheeseandcereal/ToyStory2Fix). It recognizes the original Czech, Danish, Dutch, Finnish, French, German, Italian, Norwegian, Polish, Russian, Spanish, Swedish, UK and US executables. See [PC game symbols](docs/symbols.md) for how to verify and update regional addresses.

The [INI parser](src/config.cpp) accepts `Enabled`, `Server`, `Slot` and `Password` under `[Archipelago]`; the seed and gameplay options come from the room. See the [shipped INI](scripts/ToyStory2AP.ini) for the supported `[Client]` settings.

See [APWorld rules and shared progress](docs/parity.md) for native check triggers, save journals and server storage keys, and [Souls and NPC Shuffle](docs/souls.md) for actor identification and placement.

## Build

Use Python 3.10+, CMake 3.18+ and Ninja. Build with the `toystory2.apworld` that generated your room. For public versions, download the archive from the matching [APWorld release](https://github.com/woodys-workshop/Archipelago-Toy-Story-2/releases). Place it in the repository root or pass `--apworld PATH` to the build. From the repository root:

- **Windows:** In an x86 Native Tools Command Prompt for Visual Studio, run `python build.py`.
- **Cross-compiling with LLVM:** Prepare the x86 MSVC and Windows SDK with [xwin](https://github.com/Jake-Shadle/xwin): `xwin --arch x86 splat --output /path/to/sdk`. Run `python3 build.py /path/to/sdk`. The SDK directory must contain `crt/` and `sdk/`. Use `clang-cl` compatible with the selected MSVC STL headers, plus `lld-link`, `llvm-lib`, `llvm-rc` and `llvm-mt`.

The build compiles the APWorld's NPC placements and route rules into the ASI. It also verifies and statically links [curl and zlib](tools/build_curl.py). For offline builds, cache their source ZIPs in `build/curl/` and `build/zlib/` or pass `--curl-archive PATH --zlib-archive PATH`.

Outputs are `build/scripts/ToyStory2AP.asi` and `build/ToyStory2AP.zip`.

## Tests

On a POSIX host with Python 3.10+, a C++17 compiler, `ar` and zlib development headers and library, run `python3 tests/run.py`. The offline suite uses bundled fixtures and needs no game, room or Windows SDK. Run `python3 tests/run.py --apworld toystory2.apworld` to also check the APWorld contract, compile the route table generated from that archive and test Souls with its NPC placements.

Add `--win32-tests` to the build command to run the Win32 tests: [INI parsing](tests/config.cpp), the [room worker](tests/network.cpp), [hook installation](tests/startup.cpp), the [command window](tests/video_panel.cpp), the [HUD font mask](tests/overlay_font.cpp) and [profile persistence](tests/state.cpp).

## Checking APWorld changes

To update the client to a new APWorld, keep the previous release's archive as `toystory2.apworld` in the repository root, save the new archive elsewhere and run the update script on it. The script compares the two and stops if they have the same content. It has the requirements of the tests and of a build with `--win32-tests`, which needs Wine and a display on Linux:

```sh
new=/absolute/path/to/new/toystory2.apworld
python3 tools/update_apworld.py "$new" /path/to/sdk
```

The script runs the [contract checker](tests/contract.py), compares the two archives and prints the changed options, a note when the route table changed, and the changed lines of the PS1 connector and the launcher. Read those lines for behavior that the PC client mirrors and for what the launcher downloads and installs. Then the script sets `TS2AP_VERSION`, runs the host suite, builds with the Win32 tests, lets the APWorld's launcher install the ZIP, puts the new archive in the repository root and prints the commit and release commands. It commits and publishes nothing. Before you run those commands, connect the new build to a room generated with the new archive: the checker can miss a changed member of an item group, and the client refuses every room of such an archive.

The script stops before it changes a file when the client has to follow a change. Resolve the stop and run it again:

- **Contract:** the checker names the part that changed. Follow the steps below. Slot data that the client reads and a changed list of remembered boxes need client code first.
- **NPC placements:** the build takes them from the archive. Build with `--apworld "$new"`, test NPC Shuffle in the game and add `--npcs-tested`. If the host suite then fails in [tests/souls.cpp](tests/souls.cpp), update the placements that it asserts.
- **Coin rows:** add `--game-data /path/to/game/data` to check [src/coin_map.hpp](src/coin_map.hpp) against the game's levels.

1. Run `python3 tests/contract.py "$new"`. If the catalog changed, review the changes and update `checksum` and `catalog_hash` in [src/network.cpp](src/network.cpp) using the values computed by the checker. If the checker stops at one of its expected counts or at `item offsets`, update that value in `tests/contract.py`. If it stops at the item groups or the location groups, make it hash the world's groups. Build with `--apworld "$new"` and install the same archive in Archipelago (`custom_worlds/` in a writable installation).
2. From the repository root, generate the [solo](tests/fixtures/solo/players.yaml) and [mixed](tests/fixtures/mixed/players.yaml) rooms with the seeds recorded in the [slot data fixtures](tests/fixtures/slot-data.json):

   ```sh
   ap=/absolute/path/to/Archipelago
   rooms=$(mktemp -d)
   export PYTHONHASHSEED=0
   "$ap/ArchipelagoGenerate" --seed 20261128 --player_files_path "$PWD/tests/fixtures/solo" --outputpath "$rooms/solo"
   "$ap/ArchipelagoGenerate" --seed 20261129 --player_files_path "$PWD/tests/fixtures/mixed" --outputpath "$rooms/mixed"
   ```

3. Host each ZIP with network logging, for example `"$ap/ArchipelagoServer" "$rooms/solo"/AP_*.zip --host 127.0.0.1 --log_network`. Connect to the solo room as `SoloBuzz` and to the mixed room as `Buzz`. The native client requests both slot data and the Toy Story 2 `DataPackage`; the server logs its replies as JSON arrays after `Outgoing message:`.
4. In the fixture, set `solo` to `SoloBuzz`'s `Connected.slot_data`. For `mixed_changes`, keep only the top-level fields in `Buzz`'s `Connected.slot_data` that differ from `solo`, including their complete values. Record the archive's version and SHA-256 and the Archipelago version in `generator`: that block names the archive that generated the fixture, so it changes only when the fixture is generated again. Save a Toy Story 2 `DataPackage` reply as `packets.json`: it contains the IDs the room actually registered. Run the suite, compare the checker's reconstructed catalog with that packet, and check the coin placements against the game's `data` directory:

   ```sh
   python3 tests/run.py --apworld "$new"
   python3 tests/contract.py "$new" --packets packets.json
   python3 tools/generate_coin_map.py "$new" /path/to/game/data --check
   ```

   Omit `--check` to regenerate [src/coin_map.hpp](src/coin_map.hpp).

## License

The native client's original code and documentation are licensed under the [MIT License](LICENSE). APWorld-derived material and third-party components retain their own terms.
