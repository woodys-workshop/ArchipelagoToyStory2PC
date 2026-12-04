// Win32 room worker test: link with every src object except network.obj.
#include "../src/api.hpp"
#include "../src/moves.hpp"
#include "../src/overlay.hpp"
#include "../src/skip_videos.hpp"
#include "../src/websocket.hpp"
#include <cassert>
#include <fstream>

namespace ap::net {
struct RecordingSocket {
    explicit RecordingSocket(const Endpoint&) {}
    Json sent = Json::array();
    void send(std::string text) { sent.push_back(Json::parse(text)); }
    std::optional<std::string> receive(std::chrono::milliseconds) { std::abort(); }
};
}

namespace ap::offline_videos { void refresh() {} }
namespace ap::recording {
struct Notice { OverlayCategory category; HudLine spans; };
std::vector<Notice> notices;
size_t refused = 0;
std::string last_log;
void log(std::string_view line) { last_log = line; }
bool overlay(const World&, OverlayCategory category, const HudLine& spans) {
    if (notices.size() == 20) {
        ++refused;
        return false;
    }
    notices.push_back({category, spans});
    return true;
}
}
#define log recording::log
#define queue_overlay recording::overlay
#define skip_videos offline_videos
#define WebSocket RecordingSocket
#include "../src/network.cpp"
#undef WebSocket
#undef skip_videos
#undef queue_overlay
#undef log

namespace {
using namespace ap;

void expect_notice(OverlayCategory category, const HudLine& spans) {
    assert(recording::notices.size() == 1);
    const auto& notice = recording::notices.front();
    assert(notice.category == category && notice.spans.size() == spans.size());
    for (size_t i = 0; i < spans.size(); ++i) {
        assert(notice.spans[i].text == spans[i].text && notice.spans[i].color == spans[i].color);
    }
    recording::notices.clear();
}

void sent_text() {
    Config config;
    config.player = "Buzz";
    const std::string client_id = "test";
    net::RecordingSocket socket({});
    Room room{config, socket, client_id};
    room.live = true;
    room.staged.slot = 1;
    room.games = {{1, game}, {2, "Other Game"}};
    room.players = {{1, "Buzz"}, {2, "[red]Buzz"}};
    room.command_room->local_recipients = {1};
    room.command_room->location_names[9] = "Buzz";
    Json send{{"cmd", "PrintJSON"}, {"type", "ItemSend"}, {"receiving", 2}, {"item", {{"item", 7}, {"player", 1}, {"flags", 5}}},
              {"data", {{{"type", "player_id"}, {"text", "1"}}, {{"type", "color"}, {"color", "red"}, {"text", " sent "}},
                        {{"type", "item_id"}, {"player", 2}, {"text", "7"}}, {{"text", " to "}}, {{"type", "player_id"}, {"text", "2"}},
                        {{"text", " ("}}, {{"type", "location_id"}, {"player", 1}, {"text", "9"}}, {{"text", ")"}}}}};
    Json plain = send;
    plain["data"] = {{{"text", "Custom server message"}}};
    world.options["on_screen_item_feed"] = 3;
    for (int mode : {0, 2}) {
        world.local["feed_mode"] = mode;
        recording::last_log.clear();
        room.packet(plain);
        assert(recording::last_log == "Custom server message" && socket.sent.empty() && recording::notices.empty());
    }
    for (const char* field : {"item", "flags"}) {
        Json invalid = plain;
        invalid["item"][field] = "invalid";
        try { room.packet(invalid); std::abort(); }
        catch (const std::runtime_error&) {}
    }
    const Json request{{"cmd", "GetDataPackage"}, {"games", {"Other Game"}}};
    const Json package{{"item_name_to_id", {{"Buzz", 7}}}, {"location_name_to_id", Json::object()}};
    room.packet(send); // The server's log still needs its foreign item ID resolved.
    assert(socket.sent == Json::array({Json::array({request})}));
    room.foreign_package("Other Game", package);
    assert(recording::last_log == "Buzz sent Buzz to [red]Buzz (Buzz)" && recording::notices.empty());

    world.local = Json::object();
    room.games[3] = "Third Game";
    room.games[4] = "Fourth Game";
    for (int recipient : {3, 4}) {
        plain["receiving"] = recipient;
        room.packet(plain);
    }
    const Json third{{"cmd", "GetDataPackage"}, {"games", {"Third Game"}}};
    assert(socket.sent.size() == 2 && socket.sent.back() == Json::array({third}));
    {
        std::lock_guard lock(world_mutex);
        cycle_item_feed(world);
    }
    plain["receiving"] = 2;
    plain["data"][0]["text"] = "Next server message";
    room.packet(plain);
    assert(recording::last_log == "Next server message" && recording::notices.empty());
    room.foreign_package("Third Game", package);
    assert(socket.sent.size() == 2 && recording::notices.empty()); // No fourth catalog for the discarded HUD.

    world.local = Json::object(); // Use the slot's Both setting.
    room.packet(send);
    assert(recording::last_log == "Buzz sent Buzz to [red]Buzz (Buzz)");
    expect_notice(OverlayCategory::sent, {{"Sent "}, {"Buzz", HudColor::red}, {" to "}, {"[red]Buzz", HudColor::cyan}});
    send["data"] = {{{"text", "Custom server message"}}};
    send["item"]["flags"] = 0;
    room.packet(send);
    assert(recording::last_log == "Custom server message");
    expect_notice(OverlayCategory::sent, {{"Sent "}, {"Buzz", HudColor::cyan}, {" to "}, {"[red]Buzz", HudColor::cyan}});
    send["receiving"] = 1;
    room.packet(send);
    assert(recording::notices.empty());

    room.command_room->location_names[9] = "Andy's House - Hamm's Shop - Slot 1";
    room.staged.team = 0;
    room.staged.options["hamm_shop_prices"] = {{"Andy's House", {10}}};
    room.staged.active_ids.insert(9);
    auto scout = [&](int slot, Id location, int flags) {
        const Json item{{"item", 7}, {"location", location}, {"player", slot}, {"flags", flags}};
        room.packet({{"cmd", "LocationInfo"}, {"locations", {item}}});
    };
    room.players[5] = "Unregistered";
    for (auto [slot, location] : {std::pair{0, 9}, {5, 9}, {4, 10}}) {
        try { scout(slot, location, 1); std::abort(); }
        catch (const std::runtime_error&) {}
    }
    auto offer = [&](int flags, const std::string& recipient) {
        room.outbound({{"cmd", "LocationScouts"}, {"locations", {9}}, {"create_as_hint", 0}});
        scout(4, 9, flags);
        const auto& reward = world.npc_rewards.at(9);
        assert(reward.player == 4 && reward.progressive && reward.label == "progressive item");
        assert(recording::last_log == "Hamm slot 1 (10 coins): progressive item for " + recipient);
    };
    offer(1, "Player 4");
    const Json local{{"team", 0}, {"slot", 1}, {"name", config.player}, {"alias", config.player}};
    const Json peer{{"team", 0}, {"slot", 4}, {"name", "Woody"}, {"alias", "Sheriff (Woody)"}};
    room.packet({{"cmd", "RoomUpdate"}, {"players", {local, peer}}});
    offer(4, "Sheriff (Woody)");
    assert(room.requested_games.empty()); // A hidden reward needs no foreign catalog.
    world = {};
}

void gap() {
    Config config;
    const std::string client_id = "test";
    net::RecordingSocket socket({});
    Room room{config, socket, client_id};
    room.staged.slot = 1;
    room.staged.items = {{"1 Life", 1966211133}};
    const Json life{{"item", 1966211133}, {"location", -2}, {"player", 0}, {"flags", 0}};
    auto receive = [&](int index, int count) {
        room.packet({{"cmd", "ReceivedItems"}, {"index", index}, {"items", Json::array_t(count, life)}});
    };
    // A gap in the item history asks for the full history once and grants nothing until it arrives.
    receive(2, 1);
    receive(2, 1);
    assert(socket.sent == Json::array({Json::array({{{"cmd", "Sync"}}})}));
    assert(room.staged.receipts.empty());
    receive(0, 3);
    receive(0, 3);
    assert(room.staged.count("1 Life") == 3 && socket.sent.size() == 1);
}

void handshake(const Config& config, const Json& options) {
    const std::string client_id = "test", marker(32, '1');
    constexpr Id race = 1966212167, life = 1966211133;
    const Json reward{{"item", life}, {"location", race}, {"player", 1}, {"flags", 0}};
    const Json gift{{"item", life}, {"location", -1}, {"player", 0}, {"flags", 0}};
    net::RecordingSocket socket({});
    auto connect = [&](Room& room, bool checked) {
        room.packet({{"cmd", "RoomInfo"}, {"games", {game}}, {"datapackage_checksums", {{game, checksum}}},
                     {"seed_name", options.at("seed_name")}, {"password", false}});
        room.catalog = true;
        room.staged.items = {{"1 Life", life}};
        room.staged.locations = {{"Andy's House - Race Token", race}};
        const Json player{{"team", 0}, {"slot", 1}, {"name", config.player}, {"alias", config.player}};
        const Json slot{{"game", game}, {"name", config.player}, {"type", 1}};
        room.packet({{"cmd", "Connected"}, {"team", 0}, {"slot", 1}, {"players", {player}}, {"slot_info", {{"1", slot}}},
                     {"slot_data", options}, {"checked_locations", checked ? Json::array({race}) : Json::array()},
                     {"missing_locations", checked ? Json::array() : Json::array({race})}});
    };
    auto activate = [&](Room& room) {
        Json keys = Json::object();
        for (const auto& key : socket.sent.back().at(1).at("keys")) keys[key.get<std::string>()] = nullptr;
        keys.at(room.marker_key) = marker;
        room.packet({{"cmd", "Retrieved"}, {"keys", keys}});
        room.activate();
        assert(world.online && world.ready && world.checked_ids == std::set<Id>{race});
    };
    auto claims = [] { return committed_progress().local.at(move_effects::journal).at("1 Life").get<int>(); };

    Room first{config, socket, client_id};
    connect(first, false); // Stock omits ReceivedItems for an empty starting inventory.
    first.packet({{"cmd", "RoomUpdate"}, {"checked_locations", {race}}});
    first.packet({{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {reward}}});
    activate(first);
    assert(world.count("1 Life") == 1 && claims() == 0);

    disconnected("Test disconnect", false);
    world.local.at(move_effects::journal).at("1 Life") = 1;
    checkpoint(config);
    assert(world.ready && !world.online && claims() == 1);

    Room reconnect{config, socket, client_id};
    connect(reconnect, true);
    const Json full{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {reward, gift}}};
    reconnect.packet(full);
    activate(reconnect);
    reconnect.packet(full);
    assert(world.count("1 Life") == 2 && claims() == 1); // The gift arrived offline. Only its effect is pending.

    world = {};
    Config peer = config;
    peer.directory /= "second-install";
    std::filesystem::create_directory(peer.directory);
    Room late_join{peer, socket, client_id};
    connect(late_join, true);
    late_join.packet(full);
    activate(late_join);
    assert(world.count("1 Life") == 2 && claims() == 2); // No journal here: adopt the played slot's history.

    late_join.command_room->item_names[life] = "1 Life";
    const Json delivery{{"cmd", "ReceivedItems"}, {"index", 2}, {"items", {{{"item", life}, {"location", -1}, {"player", 1}, {"flags", 2}}}}};
    late_join.packet(delivery);
    late_join.packet(delivery);
    expect_notice(OverlayCategory::received, {{"Got "}, {"1 Life", HudColor::magenta}, {" from "}, {config.player, HudColor::cyan}});

    late_join.games[2] = game; // A slot in slot_info can have no alias in players.
    Json::array_t batch(30, gift);
    batch.front()["player"] = 2;
    late_join.packet({{"cmd", "ReceivedItems"}, {"index", 3}, {"items", batch}});
    assert(recording::notices.size() == 20 && recording::refused == 1);
    assert(recording::notices[0].spans.back().text == "Player 2" && recording::notices[1].spans.back().text == "Server");
    assert(world.count("1 Life") == 33 && world.receipts.size() == 33 && committed_progress().items == world.receipts);
}
}

int main() {
    using namespace ap;
    gap();
    sent_text();
    const auto fixture = std::filesystem::path(__FILE__).parent_path() / "fixtures" / "slot-data.json";
    const auto options = Json::parse(std::ifstream(fixture)).at("solo");
    Config config;
    config.player = "BuzzPC";
    config.directory = std::filesystem::temp_directory_path() / ("ts2-handshake-" + random_id());
    assert(std::filesystem::create_directory(config.directory));
    std::thread([&] { handshake(config, options); }).join(); // Release the profile's writer lock.
    std::filesystem::remove_all(config.directory);
}
