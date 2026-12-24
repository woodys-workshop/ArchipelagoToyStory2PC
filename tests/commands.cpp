#include "../src/commands.hpp"
#include "../src/moves.hpp"
#include "../src/progress.hpp"
#include "../src/skip_videos.hpp"
#include "../src/souls.hpp"

#include <array>
#include <cassert>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
std::mutex fixture_mutex;
std::condition_variable changed;
std::string logs;
int requests = 0, completed = 0;
bool hold = true, offline = false;
const std::thread::id caller = std::this_thread::get_id();
const std::string header = "\xef\xbb\xbf Video A ,NAME,Video/Picture Logic B,Ignored,Video C\r\n";
std::array<std::string, 4> csv = {
    header + "https://media.example/race,Race Token (Andy's House),https://media.example/race2,x,\"Use \"\"Jump\"\",\n then Spin\"\r\n"
             "https://media.example/hamm,Hamm's 50 Coins Token (Andy's House),#private\n"
             "file:///bad,Missing Toys Token (Andy's House),javascript:bad,x,http://insecure.invalid/\n"
             "https://media.example/toy,Worker Tike (Bulldozer) - Construction Yard\n"
             "https://media.example/boss,Defeat Bomb's Away! - Reward 1\n"
             "https://media.example/rex1,Talk to Rex - Andy's House - Hiding Spot 1\n"
             "https://media.example/rex2,Talk to Rex - Andy's House - Hiding Spot 2\n"
             "https://media.example/penthouse-rex,Talk to Rex - Al's Penthouse - Hiding Spot 2\n"
             "https://media.example/penthouse-race,Race Token - Al's Penthouse - Hamm's Spot\n",
    header + "https://media.example/chick,Chick (Shipping Boxes) - Al's Toy Barn,Hover boots only\n"
             "https://media.example/zip1,Alleys and Gullies - Floor 3 Windowsills - 2nd Zipline #1 - Coin\n"
             "https://media.example/zip3,Alleys and Gullies - Floor 3 Windowsills - 2nd Zipline #3 - Coin\n",
    header + "https://media.example/hard,Race Token (Andy's House)\n",
    header,
};

bool has(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }
bool once(std::string_view text, std::string_view part) { return has(text, part) && text.find(part) == text.rfind(part); }

std::string wait_for_download(int expected) {
    std::unique_lock lock(fixture_mutex);
    assert(changed.wait_for(lock, 60s, [&] { return completed == expected; }));
    return logs.substr(logs.rfind("Skip videos: "));
}
}

namespace ap {
void moves_committed(const World&) { std::abort(); }
int Game::file() const { std::abort(); }
std::uintptr_t Game::address(std::string_view) const { std::abort(); }
int missing_final_souls(const World&) { return 2; }
bool boss_souls_ready(const World&, int) { return false; }
bool level_accessible(const World&, int file) { return file != 7 && file != 15; }

void log(std::string_view message, std::string_view) {
    std::lock_guard lock(fixture_mutex);
    logs += message;
    logs += '\n';
    if (message.substr(0, 13) == "Skip videos: ") ++completed;
    changed.notify_all();
}

std::string skip_videos::download_sheet(const char* url) {
    assert(std::this_thread::get_id() != caller);
    std::unique_lock lock(fixture_mutex);
    ++requests;
    changed.notify_all();
    assert(changed.wait_for(lock, 60s, [] { return !hold; }));
    if (offline) throw std::runtime_error("fixture offline");
    const char* gids[] = {"gid=1800687108", "gid=1394765863", "gid=71677363", "gid=694451198"};
    for (size_t i = 0; i < csv.size(); ++i) if (has(url, gids[i])) return csv[i];
    std::abort(); // Only the four configured tabs may be fetched, never URLs in a cell.
}
}

void test_missions() {
    using namespace ap;
    World state;
    state.ready = true;
    const char* shop = "Andy's House - Hamm's Shop - Slot 3";
    state.options["missions"] = {
        {"race", "Andy's House", "Andy's House - Race Token", "Andy's House - Star Command Mission - Race Token", 0, 10},
        {"hamm", "Andy's House", shop, shop, 1, 20},
    };
    state.options["mission_required"] = {{"race", 1}, {"hamm", 1}};
    state.checked_ids = {10};
    state.pending_ids = {20};
    state.inventory["Mission Star"] = 2;
    std::vector<std::string> links;
    auto run = [&](std::string_view command) { return client_command(state, command, links); };
    const auto missions = run("/missions");
    assert(has(missions, "1/2 complete.") && has(missions, "[x] Race Token") && has(missions, "[ ] Hamm's Shop - Slot 3"));
    assert(has(missions, "Goal (race): 1/1 stars from missions.") && has(missions, "Goal (hamm): 0/1 stars from missions."));
    assert(has(missions, "Extra Mission Stars received: 1") && has(missions, "Mission Stars still needed: 0."));
    assert(has(run("/explain goal"), "Mission Stars still needed: 0"));
    state.options["mission_required"] = {{"combined", 2}};
    assert(has(run("/missions"), "Goal (all categories): 2/2 stars."));
    assert(state.outgoing.empty());
}

void test_first_video_download(const ap::Config& config) {
    // Each game process gets one automatic download. Keep the cached-start test independent.
    const auto child = fork();
    assert(child >= 0);
    if (child) {
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        return;
    }
    ap::configure_commands(config);
    ap::World state;
    state.ready = true;
    state.options = {{"npc_souls", 1}, {"starting_levels", {"Andy's House"}}, {"missions", ap::Json::array()}};
    state.locations = {{"Andy's House - Race Token", 1}};
    state.active_ids = {1};
    std::vector<std::string> links;
    auto run = [&](std::string_view text) { return ap::client_command(state, text, links); };
    auto race = run("/explain AH Race Token");
    assert(has(race, "Soul of RC Car: missing.") && has(race, "Base route: no moves or gadgets required"));

    offline = true;
    auto pending = run("/skipvideos");
    assert(has(pending, "Downloading") && !has(pending, "none yet"));
    assert(run("/skipvideos AH") == pending);
    {
        std::lock_guard lock(fixture_mutex);
        hold = false;
        changed.notify_all();
    }
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    std::string failed;
    do {
        std::this_thread::yield();
        failed = run("/skipvideos AH");
    } while (failed == pending && std::chrono::steady_clock::now() < deadline);
    assert(has(failed, "Download failed: fixture offline") && has(failed, "/skipvideos refresh"));
    assert(run("/skipvideos") == failed && requests == 1);
    offline = false;
    assert(has(run("/skipvideos refresh"), "Downloading"));
    assert(has(wait_for_download(1), "routes with videos") && has(run("/skipvideos AH"), "/race2"));
    std::_Exit(0);
}

void test_coin_commands() {
    using namespace ap;
    World state;
    state.ready = true;
    const std::string level = "Alleys and Gullies";
    const std::string zipline = "Coin - Floor 3 Windowsills - 2nd Zipline #";
    state.options = {{"game_mode", 1}, {"missions", Json::array()}, {"skips", 3}, {"coinsanity", 1}, {"hamm_shop_prices", {{level, {99}}}},
                     {"coinsanity_checks_bundle_size", 1}, {"coinsanity_received_bundle_size", 50}};
    std::vector<std::string> links;
    auto explain = [&](const std::string& what) { return client_command(state, "/explain AG " + what, links); };
    for (int n = 1; n <= 3; ++n) {
        state.locations[level + " - " + zipline + std::to_string(n)] = n;
        state.active_ids.insert(n);
    }
    const auto listing = client_command(state, "/skipvideos AG", links);
    assert(has(listing, "2nd Zipline #1 -- Easy (not in logic)") && has(listing, "2nd Zipline #3 -- Easy:"));
    for (int skips = 0; skips <= 3; ++skips) {
        state.options["skips"] = skips;
        for (int n = 1; n <= 3; ++n) {
            const auto text = explain(zipline + std::to_string(n));
            assert(has(text, "Base route: Visor and Pole Climb and Rope Sliding and Grappling Hook and (Ledge Grab or Double Jump)"));
            if (n == 1 || skips == 0) assert(!has(text, " skip:"));
            else {
                assert(has(text, "Easy skip: Double Jump and Ledge Grab and Pole Climb and Visor and Grappling Hook"));
                if (skips >= 2) assert(has(text, "Hard skip: Double Jump and Pole Climb and Visor and Grappling Hook"));
                else assert(!has(text, "Hard skip:"));
            }
            assert(!has(text, "Insane skip:") && !has(text, "/zip1"));
            assert(has(text, "/zip3") == (n == 3 && skips >= 1));
        }
    }

    state.locations[level + " - Coin Bundle 1"] = 4;
    state.locations[level + " - Hamm's Shop - Slot 1"] = 5;
    state.active_ids = {4, 5};
    state.options["coinsanity_checks_bundle_size"] = 0;
    state.inventory["Coin Bundle - " + level] = 3;
    for (int i = 1; i <= 100; ++i) state.local["coins"]["3:" + std::to_string(i)] = 1;
    state.local["coins"]["0:1"] = 1;
    assert(has(explain("Coin Bundle 1"), "100/103 needed."));
    assert(has(explain("Hamm's Shop - Slot 1"), "99 coins in this level. Coin Bundle items received for this level: 3/2 needed."));
    state.locations[level + " - Hamm's 50 Coins Token"] = 6;
    state.active_ids = {4, 6};
    assert(has(explain("Hamm's 50 Coins Token"), "50 coins in this level. Coin Bundle items received for this level: 3/1 needed."));
    state.options["coinsanity"] = 0;
    assert(has(explain("Hamm's 50 Coins Token"), "Physical sources collected: 100."));
}

void test_videos() {
    using namespace ap;
    auto dir = (std::filesystem::temp_directory_path() / "ts2-videos-XXXXXX").string();
    assert(mkdtemp(dir.data()));
    Config config;
    config.directory = dir;
    const auto runtime = config.directory / "ToyStory2AP";
    assert(std::filesystem::create_directory(runtime));
    auto path = runtime / "skip_videos.json";
    test_first_video_download(config);
    Json saved = {{"fetched_at", 1}, {"videos", Json::object()}};
    for (auto tier : {"Base", "Easy", "Hard", "Insane"}) saved["videos"][tier] = Json::object();
    saved["videos"]["Insane"]["Race Token (Andy's House)"] = {"https://media.example/saved", "file:///bad"};
    std::ofstream(path) << saved;
    configure_commands(config);
    World state;
    std::vector<std::string> links;
    auto run = [&](std::string_view text) { return client_command(state, text, links); };
    const auto help = run("/help");
    for (auto cmd : {"/explain", "/skipvideos", "/missions", "/hint_npcs", "/coinlog", "/speedup", "/shortcuts", "/jumpscare"})
        assert(has(help, cmd) && has(logs, cmd));

    {
        std::lock_guard world_lock(world_mutex);
        assert(has(run("/skipvideos refresh"), "Downloading"));
        std::unique_lock lock(fixture_mutex);
        assert(changed.wait_for(lock, 60s, [] { return requests == 1; }));
        assert(has(run("/skipvideos refresh"), "Already downloading"));
        assert(has(run("/skipvideos"), "Andy's House (1)"));
        auto cached = run("/skipvideos ah");
        assert(has(cached, "Insane (not in logic)") && has(cached, "/saved") && !has(cached, "file:"));
        assert(has(run("/skipvideos Andy"), "Which level?") && has(run("/explain AH Race Token"), "needs a connected"));
        hold = false;
        changed.notify_all();
    }
    assert(!has(wait_for_download(1), "failed") && requests == 4);
    assert(skip_videos::refresh().empty() && requests == 4); // Reconnect uses the same download.
    test_coin_commands();
    assert(has(run("/skipvideos Andy's H"), "Hard (not in logic)") && !has(run("/skipvideos ah"), "/saved"));
    state.ready = state.online = true;
    state.current_file = 6;
    state.options = {{"skips", 1}, {"npc_shuffle", 2},
                     {"npc_spots", {{"Andy's House", {{"hamm", "hamm"}, {"mt", "mt"}, {"potato", "potato"}, {"rex", "rex2"}}},
                                    {"Al's Penthouse", {{"hamm", "race"}, {"mt", "mt"}, {"rex", "rex2"}, {"race", "hamm"}}}}},
                     {"npc_souls", 1}, {"missing_toy_souls", 0}, {"lock_souls", 1},
                     {"starting_levels", {"Andy's House"}}, {"final_showdown_token_gate", 20},
                     {"hamm_shop_prices", {{"Andy's House", {17}}}},
                     {"missions", {{"race", "Andy's House", "Andy's House - Race Token", "Andy's House - Star Command Mission - Race Token", 0, 10}}}};
    state.locations = {{"Andy's House - Race Token", 1}, {"Andy's House - Missing Toys Token", 2}, {"Andy's House - Talk to Rex", 3},
                       {"Andy's House - Hamm's Shop - Slot 1", 4}, {"Construction Yard - Worker Tike - Bulldozer", 5},
                       {"Al's Toy Barn - Chick - Shipping Boxes", 6}, {"Al's Toy Barn - Coin - Shipping - Tall Stack near Battery", 7},
                       {"Al's Toy Barn - Coin - Shipping - Tallest Stack near Chick", 8}, {"Al's Penthouse - Talk to Rex", 9},
                       {"Andy's House - Star Command Mission - Race Token", 10}, {"Andy's House - Give Potato Head His Ear", 11},
                       {"Construction Yard - Coin - SW Area - Above Cinderblock", 12}, {"Al's Penthouse - Race Token", 13}};
    state.active_ids = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}; // The mission's underlying race check is inactive.
    assert(has(run("/skipvideos"), "Bombs Away! - Defeat Reward 1 -- Base") && has(run("/skipvideos Ba"), "/boss"));
    auto house = run("/skipvideos AH");
    assert(has(house, "[video A] https://media.example/race") && has(house, "[video B] https://media.example/race2"));
    assert(has(house, "Use \"Jump\", then Spin") && !has(house, "Hard") && !has(house, "#private"));
    assert(!has(house, "javascript:") && !has(house, "file:") && !has(house, "insecure"));
    assert(has(house, "\nAndy's House - Hiding Spot 1 (Crib) -- Base:") && has(house, "\nAndy's House - Hiding Spot 2 (Attic) -- Base:"));
    auto unhinted = run("/explain AH Talk to Rex");
    assert(has(unhinted, "Speak to Rex.\nRex has moved. To reveal where this level's NPCs are, use /hint_npcs Andy's House."));
    assert(!has(unhinted, "/rex2") && !has(unhinted, "Attic") && !has(unhinted, "Spot 2") && links.empty());
    assert(once(unhinted, "Soul of Rex: missing."));
    state.inventory["Soul of Rex"] = 1;
    auto penthouse = run("/explain AP Talk to Rex");
    assert(once(penthouse, "Soul of Rex: received.") && has(penthouse, "Soul of Lock: missing."));
    assert(!has(penthouse, "Bathroom") && !has(penthouse, "Spot 2") && !has(penthouse, "/penthouse-rex") && links.empty());
    // A moved race giver needs his own soul, the lock on the way to Hamm's spot and the route of his race from there.
    auto race = run("/explain AP Race Token");
    assert(has(race, "Bullseye has moved.") && once(race, "Soul of Bullseye: missing.") && has(race, "Soul of Lock: missing."));
    assert(has(race, "Base route: Laser and Stomp and Double Jump and Ledge Grab\nEasy skip: Double Jump and Ledge Grab and Stomp\n"));
    assert(!has(race, "Soul of Hamm") && !has(race, "Hamm's Spot") && !has(race, "/penthouse-race") && !has(race, "Horseshoe"));
    state.options["racing_parts_sanity"] = 1;
    state.inventory["Horseshoe"] = 3;
    assert(has(run("/explain AP Race Token"), "Horseshoe: 3/5 received."));
    state.options["racing_parts_bundle_size"] = 5;
    assert(has(run("/explain AP Race Token"), "5 Horseshoes: 0/1 received.") && !has(run("/explain AP Race Token"), "Wrench") && !has(run("/explain AP Talk to Rex"), "Horseshoe"));
    state.options["lock_souls"] = 0;
    assert(!has(run("/explain AP Talk to Rex"), "Soul of Lock") && !has(run("/explain AP Race Token"), "Soul of Lock"));
    assert(has(run("/explain AH Race Token"), "No active"));
    auto mission = run("/explain AH Star Command Mission - Race Token");
    assert(has(mission, "Star Command Mission: Race Token.") && has(mission, "/race2") && !has(mission, "Easy skip"));
    assert(has(mission, "Soul of RC Car: missing."));
    assert((links == std::vector<std::string>{"https://media.example/race", "https://media.example/race2"}));
    state.options["skips"] = 3;
    assert(has(run("/skipvideos AH"), "Hard (not in logic)"));
    assert(!has(run("/explain AH Star Command Mission - Race Token"), "/hard"));
    state.options["skips"] = 1;
    assert(has(run("/explain AH Hamm's Shop - Slot 1"), "17 coins") && has(run("/explain AH Hamm's Shop - Slot 1"), "/hamm"));
    state.options["missions"].push_back({"hamm", "Andy's House", "Andy's House - Hamm's Shop - Slot 1", "Andy's House - Hamm's Shop - Slot 1", 1, 4});
    auto shop_star = run("/explain AH Hamm's Shop - Slot 1");
    assert(has(shop_star, "Star Command Mission:") && has(shop_star, "17 coins") && has(shop_star, "/hamm") && once(shop_star, "Soul of Hamm: missing."));
    auto potato = run("/explain AH Give Potato Head His Ear");
    assert(has(potato, "Return the Missing Ear") && once(potato, "Soul of Mr. Potato Head: missing."));
    assert(has(run("/explain CY Worker Tike - Bulldozer"), "/toy"));
    assert(has(run("/explain CY Coin - SW Area - Above Cinderblock"), "Base route: Double Jump or Ledge Grab\n"));
    assert(!has(run("/explain ATB Chick - Shipping Boxes"), "Soul of Chick"));
    state.options["missing_toy_souls"] = 1;
    auto chick = run("/explain ATB Chick - Shipping Boxes");
    assert(has(chick, "Base route: Double Jump and Hover Boots\nEasy skip: Hover Boots and Ledge Grab\n") && has(chick, "Soul of Chick: missing."));
    state.inventory["Soul of Chick"] = 1;
    assert(has(run("/explain ATB Chick - Shipping Boxes"), "Soul of Chick: received."));
    auto battery_stack = run("/explain ATB Coin - Shipping - Tall Stack near Battery");
    auto chick_stack = run("/explain ATB Coin - Shipping - Tallest Stack near Chick");
    assert(has(battery_stack, "Base route: Double Jump and Hover Boots\nEasy skip: Hover Boots\n") && !has(battery_stack, "Soul of Chick"));
    assert(has(chick_stack, "Base route: Double Jump and Hover Boots\nEasy skip: Hover Boots and Ledge Grab\n") && !has(chick_stack, "Soul of Chick"));
    assert(has(run("/explain ATB Chick - Shipping Boxes"), "Level: locked.") && state.outgoing.empty());
    assert(has(run("/explain goal"), "0/20") && !has(run("/explain goal"), "[video"));
    assert(has(run("/hint_npcs"), "Usage") && has(run("/hint_npcs Bombs Away!"), "Usage") && !state.local.contains("rex_hints"));
    assert(run("/hint_npcs AH") == "Andy's House:\nHamm: Hamm's Spot\nBo Peep: Bo Peep's Spot\n"
                                   "Mr. Potato Head: Mr. Potato Head's Spot\nRex: Hiding Spot 2 (Attic)");
    auto hinted = run("/explain AH Talk to Rex");
    assert(has(hinted, "Rex is at Hiding Spot 2 (Attic).") && has(hinted, "/rex2") && !has(hinted, "/rex1"));
    assert(!has(run("/explain AP Talk to Rex"), "Bathroom")); // Each level has its own hint.
    assert(run("/hint_rex ap") == "Al's Penthouse:\nHamm: Bullseye's Spot\nJessie: Jessie's Spot\n"
                                  "Rex: Hiding Spot 2 (Bathroom)\nBullseye: Hamm's Spot");
    assert(has(run("/explain AP Race Token"), "Bullseye is at Hamm's Spot.") && has(run("/explain AP Race Token"), "/penthouse-race"));
    assert(has(run("/explain AP Talk to Rex"), "/penthouse-rex") && has(run("/skipvideos AP"), "Al's Penthouse - Race Token - hamm (Hamm's Spot) -- Base:"));
    // Hamm and Bo Peep on each other's spots: each needs the route to that spot and only his or her own soul.
    state.options["npc_spots"]["Andy's House"] = {{"hamm", "mt"}, {"mt", "hamm"}, {"potato", "potato"}, {"rex", "rex"}};
    auto moved_shop = run("/explain AH Hamm's Shop - Slot 1");
    assert(has(moved_shop, "17 coins") && has(moved_shop, "Hamm is at Bo Peep's Spot.") && once(moved_shop, "Soul of Hamm: missing."));
    assert(has(moved_shop, "Base route: Pole Climb or (Double Jump and Ledge Grab)") && !has(moved_shop, "Soul of Bo Peep") && !has(moved_shop, "/hamm"));
    auto moved_toys = run("/explain AH Missing Toys Token");
    assert(has(moved_toys, "Bo Peep is at Hamm's Spot.") && has(moved_toys, "/hamm") && !has(moved_toys, "Soul of Hamm"));
    assert(once(moved_toys, "Soul of Bo Peep: missing.") && !has(run("/explain AH Talk to Rex"), "Rex is at"));
    assert(has(run("/hint_npcs ah"), "Hamm: Bo Peep's Spot\nBo Peep: Hamm's Spot") && has(run("/hint_npcs ah"), "Rex: Rex's Spot"));
    assert((state.local.at("rex_hints") == Json{{"Andy's House", 0}, {"Al's Penthouse", 2}}) && state.outgoing.empty());
    // Simple shuffle keeps nothing secret.
    state.local.erase("rex_hints");
    state.options["npc_shuffle"] = 1;
    assert(has(run("/explain AH Missing Toys Token"), "Bo Peep is at Hamm's Spot.") && has(run("/explain AH Missing Toys Token"), "/hamm"));
    state.options["skips"] = 0;
    assert(!has(run("/explain ATB Chick - Shipping Boxes"), "Easy skip"));
    state.online = false;
    assert(has(run("/hint_npcs AH"), "offline") && !state.local.contains("rex_hints") && has(run("/skipvideos"), "/boss"));
    state.options["npc_shuffle"] = 0;
    assert(has(run("/hint_npcs AH"), "NPC Shuffle is off") && !has(run("/explain AH Missing Toys Token"), "Bo Peep is at"));

    auto good = Json::parse(std::ifstream(path));
    csv[0] = header; // A later invalid tab cannot replace even the first tab of the good copy.
    int expected = 1;
    for (std::string bad : {"", "<html/>", "Name,Video\n\"unfinished", "offline"}) {
        csv[1] = bad;
        offline = bad == "offline";
        assert(has(run("/skipvideos refresh"), "Downloading"));
        assert(has(wait_for_download(++expected), "Download failed"));
        assert(has(run("/skipvideos AH"), "/race2") && Json::parse(std::ifstream(path)) == good);
    }
    offline = false;
    csv.fill(header);
    assert(has(run("/skipvideos refresh"), "Downloading"));
    assert(has(wait_for_download(++expected), "0 routes with videos"));
    assert(has(run("/skipvideos"), "No skip videos for Bombs Away! yet (Base)"));
    assert(has(run("/explain AH Star Command Mission - Race Token"), "Star Command Mission: Race Token.") && state.outgoing.empty());
    assert(std::filesystem::remove(path) && std::filesystem::remove(runtime) && std::filesystem::remove(dir));

    for (auto url : {"http://host/video", "file:///C:/program.exe", "C:\\program.exe", "cmd /c start https://host/", "javascript:bad",
                     "https:///path", "https://host\\x", "https://user@host", "https://host/a\"b", "https://host:99999", "https://host/a\tb"})
        assert(!skip_videos::valid_url(url));
    assert(skip_videos::valid_url("https://media.example:8443/v?id=a&start=4#clip"));
    assert(skip_videos::npc("Slime Time - Talk to Rex").empty() && skip_videos::npc("Andy's House - Talk to Rex") == "Rex");
}

int main() {
    using namespace ap;
    World state;
    std::vector<std::string> links;
    auto run = [&](std::string_view text) { return client_command(state, text, links); };
    const auto licenses = run("/license");
    for (auto notice : {"ToyStory2AP (MIT): TOYSTORY2AP_LICENSE", "libcurl: CURL_LICENSE", "nlohmann/json: NLOHMANN_JSON_LICENSE", "zlib: ZLIB_LICENSE"})
        assert(has(licenses, notice));
    assert(has(run("/received"), "needs a connected"));
    assert(has(run("/skipvideos"), "Check ToyStory2AP.ini"));
    assert(has(run("/skipvideos refresh"), "Check ToyStory2AP.ini"));
    assert(has(run("!players"), "not sent"));
    assert(has(run("/unsupported"), "Unknown"));
    assert(state.outgoing.empty());

    state.ready = state.online = true;
    state.locations = {{"House - Race", 1}, {"House - Sheep", 2}, {"House - Hidden", 3}, {"House - Disabled", 4}};
    state.active_ids = {1, 2, 3};
    state.pending_ids = {1};
    state.checked_ids = {2};
    auto& room = *(state.command_room = std::make_shared<CommandRoom>());
    room.aliases = {{1, "Buzz"}, {2, "Bo (Finder)"}};
    room.games = {{1, "Toy Story 2"}, {2, "ChecksFinder"}};
    room.item_names = {{42, "Token"}};
    room.location_names = {{1, "House - Race"}};
    room.foreign_locations["ChecksFinder"] = {{1, "Tile 1"}};
    room.item_groups = {{"Some Items", {"Token"}}};
    state.receipts = {{42, -2, 0, 0}, {42, 1, 2, 0}, {42, 1, 1, 0}, {42, -1, 0, 0}, {42, 4500000001, 2, 0}};
    auto received = run("/received");
    assert(has(received, "1. Token from Server by Archipelago\n2. Token from Tile 1 by Bo (Finder)\n3. Token from House - Race by Buzz"));
    assert(has(received, "4. Token from Cheat Console by Archipelago\n5. Token from ChecksFinder #4500000001 by Bo (Finder)"));
    auto checks = run("/MiSsInG \"HOUSE -\"");
    assert(has(checks, "1 missing, 1 checked, 1 pending.") && !has(checks, "Disabled"));
    assert(has(checks, "Missing: House - Hidden") && has(checks, "Checked: House - Sheep") && has(checks, "Pending: House - Race"));
    assert(has(run("/locations disabled"), "House - Disabled"));
    assert(has(run("/item_groups some items"), "\nToken") && has(run("/item_groups typo"), "Unknown"));
    state.receipts.resize(51, state.receipts.front());
    assert(has(run("/received"), "Next: /received --page 2"));
    assert(has(run("/received --page 2"), "51. Token") && !has(run("/received --page 2"), "50. Token"));
    assert(has(run("/received --page 3"), "out of range"));
    assert(has(run("/received --page 99999999999999999999999999999"), "positive"));
    assert(has(run("/received --page 0"), "positive") && has(run("/received --page"), "positive"));
    assert(quick_loads_enabled(state) && has(run("/speedup"), "Quick Loads off") && !quick_loads_enabled(state));
    assert(has(run("/speedup on"), "Quick Loads on") && quick_loads_enabled(state)); // On unless /speedup turned it off.
    assert(has(run("/shortcuts"), "Remembered Shortcuts off") && state.local.at("shortcuts_off") == true);
    assert(has(run("/shortcuts ON"), "Remembered Shortcuts on") && !state.local.contains("shortcuts_off") && has(run("/shortcuts 2"), "Usage"));
    assert(state.outgoing.empty());

    assert(has(run("/ready"), "Readied") && has(run("/ready"), "Unreadied"));
    assert(state.outgoing == (std::vector<Json>{{{"cmd", "StatusUpdate"}, {"status", 10}}, {{"cmd", "StatusUpdate"}, {"status", 5}}}));
    state.outgoing.clear();
    state.online = false;
    assert(has(run("/ready"), "offline") && !room.lobby_ready);
    assert(has(run("/received"), "Tile 1"));
    state.online = true;
    state.finished = true;
    assert(has(run("/ready"), "Goal complete") && state.finished && state.outgoing.empty());
    state.finished = false;
    state.outgoing.resize(128);
    assert(has(run("/ready"), "queue is full") && !room.lobby_ready && state.outgoing.size() == 128);
    state.outgoing.clear();
    assert(run("hello").empty() && run("!remaining").empty());
    assert(state.outgoing == (std::vector<Json>{{{"cmd", "Say"}, {"text", "hello"}}, {{"cmd", "Say"}, {"text", "!remaining"}}}));
    test_missions();
    test_videos();
}
