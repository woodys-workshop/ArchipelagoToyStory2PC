// Win32 room worker test: link with every src object except network.obj.
#include "../src/api.hpp"
#include "../src/moves.hpp"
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
#define skip_videos offline_videos
#define WebSocket RecordingSocket
#include "../src/network.cpp"
#undef WebSocket
#undef skip_videos

namespace {
using namespace ap;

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
}
}

int main() {
    using namespace ap;
    gap();
    const auto fixture = std::filesystem::path(__FILE__).parent_path() / "fixtures" / "slot-data.json";
    const auto options = Json::parse(std::ifstream(fixture)).at("solo");
    Config config;
    config.player = "BuzzPC";
    config.directory = std::filesystem::temp_directory_path() / ("ts2-handshake-" + random_id());
    assert(std::filesystem::create_directory(config.directory));
    std::thread([&] { handshake(config, options); }).join(); // Release the profile's writer lock.
    std::filesystem::remove_all(config.directory);
}
