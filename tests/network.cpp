// Win32 room worker test: link with every src object except network.obj.
#include "../src/api.hpp"
#include "../src/moves.hpp"
#include "../src/overlay.hpp"
#include "../src/state.hpp"
#include "../src/websocket.hpp"
#include <cassert>
#include <fstream>
#include <functional>
#include <future>

namespace ap::net {
struct RecordingSocket {
    static inline std::function<void(RecordingSocket&)> open;
    std::function<std::string()> read;
    std::function<void()> write;
    explicit RecordingSocket(const std::string&) {}
    RecordingSocket(const std::string&, const std::shared_ptr<ConnectionPermission>&) { open(*this); }
    Json sent = Json::array();
    void send(std::string text) {
        if (write) write();
        sent.push_back(Json::parse(text));
    }
    std::optional<std::string> receive(std::chrono::milliseconds) { return read(); }
};
}

namespace ap { static bool operator==(const HudSpan& a, const HudSpan& b) { return a.text == b.text && a.color == b.color; } }
namespace ap::recording {
struct Notice { OverlayCategory category; HudLine spans; };
std::vector<Notice> notices;
size_t refused = 0;
std::string last_log;
std::function<void(std::string_view)> on_log;
std::function<void(const World&)> journal_written;
void persist_profile(const Config& config, const World& state) {
    ap::persist_profile(config, state);
    if (journal_written) journal_written(state);
}
void log(std::string_view line) {
    last_log = line;
    if (on_log) on_log(line);
}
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
#define persist_profile recording::persist_profile
#define queue_overlay recording::overlay
#define WebSocket RecordingSocket
#include "../src/network.cpp"
#undef WebSocket
#undef queue_overlay
#undef log
#undef persist_profile

namespace {
using namespace ap;
using namespace std::chrono_literals;

void accept_upgrade(SOCKET peer, const std::string& request) {
    constexpr std::string_view header = "Sec-WebSocket-Key: ";
    const auto pos = request.find(header);
    assert(pos != request.npos);
    const auto begin = pos + header.size();
    const auto key = request.substr(begin, request.find("\r\n", begin) - begin) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    BYTE hash[20];
    DWORD size = sizeof(hash);
    assert(CryptHashCertificate2(BCRYPT_SHA1_ALGORITHM, 0, nullptr, reinterpret_cast<const BYTE*>(key.data()),
                                static_cast<DWORD>(key.size()), hash, &size));
    char accept[29];
    DWORD length = sizeof(accept);
    assert(CryptBinaryToStringA(hash, size, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, accept, &length));
    const std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                                 "Connection: Upgrade\r\nSec-WebSocket-Accept: " + std::string(accept) + "\r\n\r\n";
    assert(send(peer, response.data(), static_cast<int>(response.size()), 0) == static_cast<int>(response.size()));
}

void blocked_room_socket(bool upgrade) {
    auto curl = net::open_curl(false); // Initialize Winsock.
    auto listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const int window = 4096;
    assert(setsockopt(listener, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&window), sizeof(window)) == 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(address);
    assert(bind(listener, reinterpret_cast<sockaddr*>(&address), size) == 0 && listen(listener, 1) == 0);
    assert(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0);
    const auto endpoint = net::endpoint("127.0.0.1:" + std::to_string(ntohs(address.sin_port)));
    set_connection_mode(ConnectionMode::retry);
    const auto visit = connection_permission;
    std::atomic_uint sent = 0;
    auto client = std::async(std::launch::async, [&] {
        try {
            net::WebSocket connection(endpoint, visit);
            for (;;) {
                connection.send(std::string(8192, 'x'));
                ++sent;
            }
        } catch (const net::TransportError&) { return; }
    });
    WSAPOLLFD ready{listener, POLLRDNORM, 0};
    assert(WSAPoll(&ready, 1, 3000) == 1);
    auto peer = accept(listener, nullptr, nullptr);
    const DWORD timeout = 3000;
    assert(setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == 0);
    char bytes[512];
    std::string request;
    while (request.find("\r\n\r\n") == request.npos) {
        const int read = recv(peer, bytes, sizeof(bytes), 0);
        assert(read > 0);
        request.append(bytes, read);
    }
    assert(request.find("GET / HTTP/1.1") == 0);
    if (upgrade) {
        accept_upgrade(peer, request);
        assert(recv(peer, bytes, 4, MSG_WAITALL) == 4 && !std::memcmp(bytes, "\x81\xfe\x20\x00", 4)); // A masked 8192-byte text frame, left unread.
        const auto deadline = Clock::now() + 3s;
        unsigned previous;
        do {
            previous = sent;
            assert(Clock::now() < deadline && client.wait_for(150ms) == std::future_status::timeout);
        } while (sent != previous);
    }
    const auto deadline = Clock::now() + 2s; // During the upgrade, libcurl can take its whole 1 s poll to notice the revoked visit.
    set_connection_mode(ConnectionMode::off);
    set_connection_mode(ConnectionMode::retry);
    assert(Clock::now() < deadline && client.wait_until(deadline) == std::future_status::ready);
    client.get();
    assert(visit->sockets.fd_count == 0);
    closesocket(peer);

    // A late DNS result for the revoked visit must not reach the listener, even without a progress callback.
    assert(curl_easy_setopt(curl.get(), CURLOPT_URL, endpoint.c_str()) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_CONNECT_ONLY, 1L) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_SOCKOPTDATA, visit.get()) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_SOCKOPTFUNCTION, net::ConnectionPermission::prepare_socket) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_CLOSESOCKETDATA, visit.get()) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_CLOSESOCKETFUNCTION, net::ConnectionPermission::close_socket) == CURLE_OK);
    assert(curl_easy_perform(curl.get()) == CURLE_ABORTED_BY_CALLBACK);
    assert(WSAPoll(&ready, 1, 100) == 0 && visit->sockets.fd_count == 0);
    set_connection_mode(ConnectionMode::off);
    closesocket(listener);
}

constexpr char refusal[] = R"([{"cmd":"ConnectionRefused","errors":["current visit"]}])";

void canceled_handshakes(const Config& config, ConnectionMode pause) {
    const auto room_info = Json::array({{{"cmd", "RoomInfo"}, {"games", {game}}, {"datapackage_checksums", {{game, checksum}}},
                                        {"seed_name", "test"}, {"password", false}}}).dump();
    std::promise<void> opening, finish_open, open_done, sending, finish_send, reading, finish_read;
    auto first_open = opening.get_future();
    std::atomic_int attempts = 0;
    net::RecordingSocket::open = [&](net::RecordingSocket& socket) {
        switch (++attempts) {
        case 1:
            opening.set_value();
            finish_open.get_future().wait();
            open_done.set_value_at_thread_exit();
            socket.read = []() -> std::string { std::abort(); };
            break;
        case 2:
            socket.read = [&] { return room_info; };
            socket.write = [&] {
                sending.set_value();
                assert(finish_send.get_future().wait_for(3s) == std::future_status::ready);
                throw std::runtime_error("stale handshake error");
            };
            break;
        case 3:
            socket.read = [&] {
                reading.set_value();
                finish_read.get_future().wait();
                return room_info;
            };
            socket.write = [] { std::abort(); }; // No GetDataPackage from a stale RoomInfo.
            break;
        case 4: socket.read = [] { return refusal; }; break;
        default: std::abort();
        }
    };
    auto worker = std::async(std::launch::async, [&] { run_network(config); });
    assert(first_open.wait_for(150ms) == std::future_status::timeout);
    set_connection_mode(ConnectionMode::retry);
    assert(first_open.wait_for(2s) == std::future_status::ready);
    set_connection_mode(pause); // A pending upgrade has no authenticated room to keep.
    set_connection_mode(ConnectionMode::retry);
    assert(sending.get_future().wait_for(2s) == std::future_status::ready); // First upgrade is still blocked.
    finish_open.set_value();
    open_done.get_future().get();
    set_connection_mode(ConnectionMode::off);
    set_connection_mode(ConnectionMode::retry);
    finish_send.set_value(); // An error already in flight belongs to the canceled visit.
    assert(reading.get_future().wait_for(2s) == std::future_status::ready);
    set_connection_mode(ConnectionMode::off);
    set_connection_mode(ConnectionMode::retry);
    finish_read.set_value();
    assert(worker.wait_for(2s) == std::future_status::ready);
    worker.get();
    assert(attempts == 4 && recording::last_log == "Archipelago stopped: AP connection refused: current visit");
    net::RecordingSocket::open = {};
}

void passive_menu_outage(const Config& config) {
    std::promise<void> reading, drop;
    std::atomic_int attempts = 0;
    net::RecordingSocket::open = [&](net::RecordingSocket& socket) {
        if (++attempts == 1) {
            socket.read = [&]() -> std::string {
                reading.set_value();
                drop.get_future().wait();
                throw net::TransportError("Lost room in submenu");
            };
        } else socket.read = [] { return refusal; };
    };
    set_connection_mode(ConnectionMode::retry);
    auto worker = std::async(std::launch::async, [&] { run_network(config); });
    assert(reading.get_future().wait_for(2s) == std::future_status::ready);
    {
        std::lock_guard lock(world_mutex);
        world.ready = world.online = true; // The title has offered Start AP.
    }
    set_connection_mode(ConnectionMode::keep_online);
    drop.set_value();
    assert(worker.wait_for(1200ms) == std::future_status::timeout);
    {
        std::lock_guard lock(world_mutex);
        assert(world.ready && !world.online && attempts == 1);
    }
    set_connection_mode(ConnectionMode::retry);
    assert(worker.wait_for(2s) == std::future_status::ready);
    worker.get();
    assert(attempts == 2 && recording::last_log == "Archipelago stopped: AP connection refused: current visit");
    net::RecordingSocket::open = {};
}

void canceled_backoff(const Config& config) {
    std::promise<void> first_retry, finish_log, long_retry;
    std::atomic_int attempts = 0;
    net::RecordingSocket::open = [&](net::RecordingSocket& socket) {
        if (++attempts < 4) throw net::TransportError("Test retry");
        socket.read = [] { return refusal; };
    };
    recording::on_log = [&](std::string_view line) {
        if (attempts == 1 && line == "Test retry. Reconnecting in 1s.") {
            first_retry.set_value();
            assert(finish_log.get_future().wait_for(5s) == std::future_status::ready);
        }
        if (line == "Test retry. Reconnecting in 2s.") long_retry.set_value();
    };
    set_connection_mode(ConnectionMode::retry);
    auto worker = std::async(std::launch::async, [&] { run_network(config); });
    assert(first_retry.get_future().wait_for(2s) == std::future_status::ready);
    set_connection_mode(ConnectionMode::off);
    finish_log.set_value();
    assert(worker.wait_for(1200ms) == std::future_status::timeout && attempts == 1);
    set_connection_mode(ConnectionMode::retry);
    assert(long_retry.get_future().wait_for(3s) == std::future_status::ready);
    const auto deadline = Clock::now() + 1s;
    set_connection_mode(ConnectionMode::off);
    set_connection_mode(ConnectionMode::retry);
    assert(worker.wait_until(deadline) == std::future_status::ready);
    worker.get();
    assert(attempts == 4 && recording::last_log == "Archipelago stopped: AP connection refused: current visit");
    recording::on_log = {};
    net::RecordingSocket::open = {};
}

void expect_notice(OverlayCategory category, const HudLine& spans) {
    assert(recording::notices.size() == 1);
    const auto& notice = recording::notices.front();
    assert(notice.category == category && notice.spans == spans);
    recording::notices.clear();
}

void sent_text() {
    Config config;
    config.player = "Buzz";
    const std::string client_id = "test";
    net::RecordingSocket socket({});
    Room room{config, socket, client_id};
    room.live = true;
    world.online = true;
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
        set_item_feed(world, 0);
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

// A separate game folder keeps its own journals.
Config installation(Config config, const char* folder) {
    config.directory /= folder;
    std::filesystem::create_directory(config.directory);
    return config;
}

void receive_messages(Room& room, std::initializer_list<Json> messages) {
    struct End {};
    auto next = messages.begin();
    room.socket.read = [&] {
        if (next == messages.end()) throw End{};
        return (next++)->dump();
    };
    try { room.run(*connection_permission); std::abort(); }
    catch (const End&) {}
    room.socket.read = {};
}

Json sync_reply(const Room& room, size_t write) {
    const auto& batch = room.socket.sent.at(write);
    assert(batch.size() == 2 && batch[0] == Json({{"cmd", "Sync"}}));
    auto get = batch.at(1);
    assert(get.at("cmd") == "Get" && get.at("keys") == Json::array({room.marker_key}));
    get["cmd"] = "Retrieved";
    get["keys"] = {{room.marker_key, room.marker.empty() ? Json(nullptr) : Json(room.marker)}};
    return get;
}

Json login_storage(const Room& room, Json marker, Json feed = nullptr) {
    const auto& get = room.socket.sent.back().at(1);
    assert(get.at("cmd") == "Get");
    Json keys = Json::object();
    for (const auto& key : get.at("keys")) keys[key.get<std::string>()] = nullptr;
    keys.at(room.marker_key) = std::move(marker);
    keys.at(room.feed_key) = std::move(feed);
    return {{"cmd", "Retrieved"}, {"keys", std::move(keys)}};
}

// One worker tick sends the queued feed Get. Returns the room's reply to it.
Json feed_read_reply(Room& room, Json stored) {
    checkpoint(room.config);
    room.tick();
    auto& sent = room.socket.sent;
    assert(!sent.empty() && sent.back().size() == 1);
    auto get = sent.back().at(0);
    sent.erase(sent.size() - 1);
    assert(get.at("cmd") == "Get" && get.at("keys") == Json::array({room.feed_key}) && get.contains("pc_feed"));
    get["cmd"] = "Retrieved";
    get["keys"] = {{room.feed_key, std::move(stored)}};
    return get;
}

void room_preferences(Room& room) {
    auto reply = [&](const std::string& key, Json value) {
        room.packet({{"cmd", "SetReply"}, {"key", key}, {"value", std::move(value)}});
    };
    auto tick = [&] { checkpoint(room.config); room.tick(); };
    auto& sent = room.socket.sent;
    auto take_set = [&] {
        assert(sent.size() == 1 && sent.front().size() == 1);
        auto packet = sent.front().front();
        sent.clear();
        return packet;
    };
    int stored = 0;
    auto apply_set = [&](Json packet, bool ours) {
        assert(packet.at("cmd") == "Set" && packet.at("key") == room.feed_key && packet.at("default") == 3);
        const auto& ops = packet.at("operations");
        assert(ops.size() == 1 && ops[0].at("operation") == "replace");
        packet["cmd"] = "SetReply";
        packet["slot"] = room.staged.slot; // Both connections are playing the same slot.
        packet["original_value"] = stored;
        stored = ops[0].at("value").get<int>();
        packet["value"] = stored;
        if (ours && packet.at("want_reply") == true) room.packet(packet); // The client does not subscribe to the feed key.
        return packet;
    };

    sent.clear();
    assert(feed_mode(world) == stored);

    world.tracker_tab = "Bosses"; // The game thread recorded a scene. Each connection publishes it once.
    tick();
    assert(take_set() == set_value("ts2_current_level_1", "", "replace", "Bosses"));
    tick();
    assert(feed_mode(world) == 0 && committed_progress().local.at("feed_mode") == 0 && sent.empty());
    set_item_feed(world, 0);
    room.packet(feed_read_reply(room, stored));
    assert(sent.empty() && !world.local.contains("pending_feed_mode")); // The room already stores Off.

    set_item_feed(world, 1);
    set_item_feed(world, 0);
    auto stale = feed_read_reply(room, stored);
    apply_set(set_value(room.feed_key, 3, "replace", 2, true), false);
    set_item_feed(world, 0);
    reply(room.marker_key, room.marker); // Unrelated storage cannot acknowledge the cached Off.
    room.packet(stale);
    assert(sent.empty() && world.local.at("pending_feed_mode") == 0);
    room.packet(feed_read_reply(room, stored));
    assert(committed_progress().local.at("pending_feed_base") == 2);
    auto delayed = apply_set(take_set(), false); // Hold our SetReply while the peer and local player make newer choices.
    assert(stored == 0);
    apply_set(set_value(room.feed_key, 3, "replace", 3, true), false);
    set_item_feed(world, 0);
    room.packet(delayed);
    assert(world.local.at("pending_feed_mode") == 0 && world.local.at("pending_feed_base").is_null());
    room.packet(feed_read_reply(room, stored));
    apply_set(take_set(), true);
    assert(stored == 0 && !committed_progress().local.contains("pending_feed_mode"));

    set_item_feed(world, 1);
    room.tick();
    assert(sent.empty()); // Write the choice to the journal before sending it.
    room.packet(feed_read_reply(room, stored));
    const auto first = take_set();
    set_item_feed(world, 2);
    room.packet({{"cmd", "Retrieved"}, {"keys", {{room.feed_key, 1}}}});
    reply(room.feed_key, 2); // Neither an unrelated read nor a mismatched reply acknowledges our Sent write.
    tick();
    assert(sent.empty());
    // The server processes the peer's Sent and Received writes before our in-flight Sent.
    for (int mode : {1, 2}) apply_set(set_value(room.feed_key, 3, "replace", mode, true), false);
    apply_set(first, true);
    assert(stored == 1 && feed_mode(world) == 2);
    room.packet(feed_read_reply(room, stored));
    apply_set(take_set(), true);
    tick();
    assert(stored == 2 && committed_progress().local.at("feed_mode") == 2);
    assert(!committed_progress().local.contains("pending_feed_mode") && sent.empty());
}

template<class ColdLogin>
void preference_recovery(const Config& config, Json& sent, ColdLogin cold) {
    auto settled = [&](Room& room, int expected) {
        room.tick();
        assert(sent.empty() && feed_mode(world) == expected && !committed_progress().local.contains("pending_feed_mode"));
    };
    auto expect_write = [&](Room& room, Json stored, int mode) {
        const int base = in_range(stored, 0, 3) ? stored.get<int>() : -1;
        room.packet(feed_read_reply(room, std::move(stored)));
        assert(sent == Json::array({Json::array({set_value(room.feed_key, 3, "replace", mode, true)})}));
        assert(committed_progress().local.at("pending_feed_base") == base);
        sent.clear();
    };
    auto choose = [&](int mode) { set_item_feed(world, mode); checkpoint(config); };
    auto ack = [](Room& room, int mode) { room.packet({{"cmd", "SetReply"}, {"key", room.feed_key}, {"value", mode}}); };

    cold(2, [&](Room& room) {
        settled(room, 2); // Fresh profile, existing room preference.
        choose(1);
        expect_write(room, 2, 1);
        ack(room, 1);
        assert(!committed_progress().local.contains("pending_feed_mode"));
    });
    cold(0, [&](Room& room) {
        settled(room, 0); // A peer chose Off after our acknowledged Sent, before the next tick.
        choose(1);
        expect_write(room, 2, 1); // A peer changed to Received since login.
        disconnected();
        ack(room, 1);
        assert(world.local.at("pending_feed_mode") == 1 && world.local.at("pending_feed_base") == 2);
    });
    cold(0, [&](Room& room) {
        settled(room, 0); // Lost reply, but Off differs from both the attempted Sent and its observed Received baseline.
        choose(3);
        expect_write(room, 0, 3);
    });
    cold(0, [&](Room& room) { expect_write(room, 0, 3); }); // The attempted write never arrived.
    cold(3, [&](Room& room) { settled(room, 3); }); // The retried write arrived but its reply did not.
    cold(2, [&](Room& room) {
        settled(room, 2);
        disconnected();
        choose(0);
    });
    cold(1, [&](Room& room) {
        assert(feed_mode(world) == 0 && world.local.at("pending_feed_base").is_null());
        expect_write(room, 1, 0); // The offline selection was never sent and still applies.
        ack(room, 0);
        settled(room, 0);
        disconnected();
        choose(2); // Chosen while the room is unreachable.
    });
    cold(nullptr, [&](Room& room) {
        expect_write(room, nullptr, 2);
        ack(room, 2);
        settled(room, 2);
    });
}

void canceled_activation(const Config& config, bool reconnect) {
    const std::string client_id = "test";
    net::RecordingSocket socket({});
    Room first{config, socket, client_id}, login{config, socket, client_id};
    first.staged.seed = reconnect ? "reconnect" : "first login";
    first.staged.team = 0;
    first.staged.slot = 1;
    first.staged.active_ids = {1, 2};
    first.staged.items = {{"1 Life", 3}};
    login.staged = first.staged;
    login.marker = first.marker = std::string(32, 'a');
    login.games[1] = game;
    login.marker_key = "marker";
    login.status_key = "status";
    login.staged.checked_ids = login.checked_on_connect = {1};
    const Json storage{{"cmd", "Retrieved"}, {"keys", {{"marker", login.marker}, {"status", 5}}}};
    const Json paid{{"item", 3}, {"location", 1}, {"player", 1}, {"flags", 0}};
    const Json gift{{"item", 3}, {"location", -1}, {"player", 0}, {"flags", 0}};
    const Json history{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", reconnect ? Json::array({gift, paid}) : Json::array({paid})}};

    set_connection_mode(ConnectionMode::retry);
    const auto visit = connection_permission;
    std::promise<void> written, resume;
    std::thread worker([&] {
        if (reconnect) {
            first.received_items({{"index", 0}, {"items", {gift}}});
            first.activate(*visit);
            {
                std::lock_guard lock(world_mutex);
                world.check(1);
                disconnected();
            }
            checkpoint(config);
        }
        receive_messages(login, {{storage}});
        const auto confirmed = sync_reply(login, 0);
        receive_messages(login, {{history}});
        assert(!login.live && !world.online && world.ready == reconnect);
        std::filesystem::path directory;
        recording::journal_written = [&](const World& state) {
            directory = profile_directory(config, state);
            const auto journal = Json::parse(std::ifstream(directory / "journal.json"));
            assert(journal.at("room").at("room_id") == login.marker && journal.at("checked") == Json::array({1}));
            assert(journal.at("items").size() == history.at("items").size());
            assert(journal.at("local").at(move_effects::journal).at("1 Life") == (reconnect ? 0 : 1));
            written.set_value();
            assert(resume.get_future().wait_for(5s) == std::future_status::ready);
        };
        recording::last_log.clear();
        try { receive_messages(login, {{confirmed}}); std::abort(); }
        catch (const net::TransportError&) {}
        recording::journal_written = {};
        assert(!login.live && !world.online && world.ready == reconnect && recording::last_log.empty() && socket.sent.size() == 1);
        checkpoint(config);
        if (reconnect) {
            const auto& saved = committed_progress();
            assert(world.command_room == first.command_room && world.pending_ids == std::set<Id>{2});
            assert(saved.checked == std::set<Id>{1} && saved.pending == std::set<Id>{2} && saved.items == login.staged.receipts);
            assert(saved.local.at(move_effects::saved_lives) == 6 && saved.local.at(move_effects::saved_health) == 9);
            assert(saved.local.at("pending_feed_mode") == 1 && saved.local.at("pending_feed_base").is_null());
        } else {
            assert(world.slot < 0 && world.local.empty() && !world.command_room);
            assert(std::ifstream(directory / "writer.lock").get() == '1');
        }
        Room retry{config, socket, client_id};
        retry.staged = login.staged;
        retry.marker = login.marker;
        retry.activate(*connection_permission);
        assert(retry.live && world.online && world.command_room == retry.command_room && world.receipts == login.staged.receipts);
        assert(world.count("1 Life") == (reconnect ? 2 : 1) && committed_progress().local.at(move_effects::journal).at("1 Life") == 1);
    });
    assert(written.get_future().wait_for(5s) == std::future_status::ready);
    set_connection_mode(ConnectionMode::off);
    set_connection_mode(ConnectionMode::retry); // A new title visit before the old worker returns from the write.
    {
        std::lock_guard lock(world_mutex);
        assert(!world.online && world.ready == reconnect && !visit->allowed);
        if (reconnect) {
            world.check(2);
            world.local.at(move_effects::journal).at("1 Life") = 1;
            world.local[move_effects::saved_lives] = 6;
            world.local[move_effects::saved_health] = 9;
            set_item_feed(world, 1);
        }
    }
    resume.set_value();
    worker.join();
    set_connection_mode(ConnectionMode::off);
    world = {};
}

void handshake(const Config& config, Json options) {
    set_connection_mode(ConnectionMode::retry);
    const std::string client_id = "test", marker(32, '1');
    constexpr Id race = 1966212167, hidden = 1966212168, star = 1966220072, life = 1966211133;
    const std::string star_name = "Andy's House - Star Command Mission - Race Token";
    options["race_missions"] = options["race_mission_pool"] = options["race_missions_required"] = 1;
    options["missions"] = {{"race", "Andy's House", "Andy's House - Race Token", star_name, 0, star}};
    options["mission_required"] = {{"race", 1}};
    options["npc_shuffle"] = 2;
    const std::string hints_key = "ts2_rex_hints_0_1";
    const Json reward{{"item", life}, {"location", race}, {"player", 1}, {"flags", 0}};
    const Json gift{{"item", life}, {"location", -1}, {"player", 0}, {"flags", 0}};
    const Json one{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {reward}}};
    auto gifts = [&](int index, int count) {
        return Json{{"cmd", "ReceivedItems"}, {"index", index}, {"items", Json::array_t(count, gift)}};
    };
    net::RecordingSocket socket({});
    auto connect = [&](Room& room, bool checked, std::initializer_list<Json> following = {}) {
        room.packet({{"cmd", "RoomInfo"}, {"games", {game}}, {"datapackage_checksums", {{game, checksum}}},
                     {"seed_name", options.at("seed_name")}, {"password", false}});
        room.catalog = true;
        room.staged.items = {{"1 Life", life}};
        room.staged.locations = {{"Andy's House - Race Token", race}, {"Andy's House - Hidden Token", hidden}, {star_name, star}};
        const Json player{{"team", 0}, {"slot", 1}, {"name", config.player}, {"alias", config.player}};
        const Json peer{{"team", 0}, {"slot", 2}, {"name", "Peer"}, {"alias", "Peer"}};
        const Json slot{{"game", game}, {"name", config.player}, {"type", 1}};
        const Json slots{{"1", slot}, {"2", {{"game", "Other Game"}, {"name", "Peer"}, {"type", 1}}}};
        Json reply = Json::array({{{"cmd", "Connected"}, {"team", 0}, {"slot", 1}, {"players", {player, peer}}, {"slot_info", slots},
                                   {"slot_data", options}, {"checked_locations", checked ? Json::array({race}) : Json::array()},
                                   {"missing_locations", checked ? Json::array({hidden, star}) : Json::array({race, hidden, star})}}});
        for (const auto& packet : following) reply.push_back(packet);
        receive_messages(room, {reply});
    };
    const auto peer_key = "ts2_mission_ool_0_1_" + options.at("seed_name").get<std::string>();
    auto activate = [&](Room& room, Json feed, std::set<Id> checked = {race}, Json history = nullptr, Json standalone = nullptr) {
        const auto& requests = socket.sent.back();
        assert(requests[0].at("cmd") == "SetNotify" && requests[1].at("cmd") == "Get");
        const auto& notified = requests[0].at("keys");
        assert(std::count(notified.begin(), notified.end(), room.feed_key) == 0);
        assert(std::count(notified.begin(), notified.end(), peer_key) == 0);
        assert(std::count(notified.begin(), notified.end(), hints_key) == 1);
        assert(std::count(notified.begin(), notified.end(), room.shortcuts_key) == 1);
        assert(std::count(notified.begin(), notified.end(), room.boxes_key) == 1);
        auto storage = login_storage(room, marker, std::move(feed));
        assert(storage.at("keys").contains("ts2_standalone") && !storage.at("keys").contains(peer_key));
        storage.at("keys").at("ts2_standalone") = standalone; // The Standalone Randomizer's server stores 1. A stock room has no such key.
        const auto writes = socket.sent.size();
        room.packet(storage);
        if (socket.sent.size() > writes) {
            if (!history.is_null()) room.packet(history);
            room.packet(sync_reply(room, writes));
        }
        room.activate(*connection_permission);
        assert(world.online && world.ready && world.checked_ids == checked && world.standalone == (standalone == 1));
    };
    auto claims = [] { return committed_progress().local.at(move_effects::journal).at("1 Life").get<int>(); };

    auto cold_login = [&](const Config& install, const Json& history, Json feed, auto visit) {
        world = {}; // Discard RAM and open the last actual Win32 journal without a shutdown checkpoint.
        Room room{install, socket, client_id};
        connect(room, true, {history});
        const auto requests = socket.sent.size();
        activate(room, std::move(feed));
        assert(socket.sent.size() == requests);
        socket.sent.clear();
        visit(room);
    };
    const Config legacy = installation(config, "legacy-feed");
    cold_login(legacy, gifts(0, 1), nullptr, [&](Room& room) {
        room.tick();
        assert(socket.sent.empty() && feed_mode(world) == 3 && !world.local.contains("feed_mode")); // Leave an untouched, unset room key absent.
        world.local["feed_mode"] = 0; // A legacy journal records Off only on this installation.
        checkpoint(room.config);
    });
    cold_login(legacy, gifts(0, 1), nullptr, [&](Room& room) {
        room.tick();
        assert(socket.sent.empty() && feed_mode(world) == 0);
        set_item_feed(world, 0);
        room.packet(feed_read_reply(room, nullptr));
        assert(socket.sent == Json::array({Json::array({set_value(room.feed_key, 3, "replace", 0, true)})}));
    });
    cold_login(installation(config, "npc-hints"), gifts(0, 1), nullptr, [&](Room& room) {
        // A level that another client hinted is revealed here, whatever number that client stored. A hint given here is sent once.
        room.packet({{"cmd", "SetReply"}, {"key", hints_key}, {"value", {{"Andy's House", 0}, {"Elsewhere", 1}}}});
        assert((world.local.at("rex_hints") == Json{{"Andy's House", 3}}));
        world.local["rex_hints"]["Al's Penthouse"] = 0;
        for (const Json& sent : {Json::array({Json::array({set_value(hints_key, Json::object(), "update", {{"Al's Penthouse", 0}})})}), Json::array()}) {
            socket.sent.clear();
            checkpoint(room.config);
            room.tick();
            assert(socket.sent == sent);
            room.packet({{"cmd", "SetReply"}, {"key", hints_key}, {"value", {{"Andy's House", 0}, {"Al's Penthouse", 0}}}});
        }
    });

    world = {};
    Room first{config, socket, client_id};
    connect(first, false); // Stock omits ReceivedItems for an empty starting inventory.
    first.packet({{"cmd", "RoomUpdate"}, {"checked_locations", {race}}});
    first.packet(one);
    activate(first, 0, {race}, one);
    const Json retrieved{{"cmd", "Retrieved"}, {"keys", {{peer_key, {star}}}}};
    const Json set_reply{{"cmd", "SetReply"}, {"key", peer_key}, {"value", {star}}};
    for (const auto& packet : {retrieved, set_reply}) {
        first.packet(packet);
        assert(!world.checked_ids.count(star) && !world.pending_ids.count(star));
    }
    assert(world.count("1 Life") == 1 && claims() == 0);
    room_preferences(first);
    // Remembered boxes and level shortcuts: the room's entries merge into the world, a change goes out as one update.
    first.packet({{"cmd", "SetReply"}, {"key", first.boxes_key}, {"value", {{"s0", 1}, {"b3", {1, 5, 6, 7, 8}}}}});
    first.packet({{"cmd", "SetReply"}, {"key", first.boxes_key}, {"value", "not an object"}});
    assert(world.boxes == Json({{"s0", 1}, {"b3", {1, 5, 6, 7, 8}}}));
    world.outgoing.push_back({{"cmd", "Remember"}, {"value", {{"b0", {2, 0, 1, 2, 3}}}}});
    first.tick();
    const Json remembered = Json::array({set_value(first.boxes_key, Json::object(), "update", {{"b0", {2, 0, 1, 2, 3}}})});
    assert(std::count(socket.sent.begin(), socket.sent.end(), remembered) == 1);

    {
        std::lock_guard lock(world_mutex);
        disconnected(); // A started AP game can earn more checks during a transport outage.
        world.check(hidden);
        world.local.at(move_effects::journal).at("1 Life") = 1;
        set_item_feed(world, 0);
    }
    checkpoint(config);
    assert(world.ready && !world.online && claims() == 1 && committed_progress().pending.count(hidden));

    const auto journal = profile_directory(config, world) / "journal.json";
    const auto saved = Json::parse(std::ifstream(journal));
    for (bool cold : {false, true}) {
        if (cold) { close_profile(); world = {}; }
        for (const auto& replay : {Json(nullptr), gifts(0, 1), one}) {
            Room login{config, socket, client_id};
            connect(login, true);
            const auto storage = login_storage(login, marker, 2);
            const auto writes = socket.sent.size();
            receive_messages(login, {{storage}, {storage}});
            if (!replay.is_null()) receive_messages(login, {{replay}, {replay}});
            assert(!world.online && world.ready != cold && socket.sent.size() == writes + 1);
            try {
                receive_messages(login, {{sync_reply(login, writes)}});
                assert(replay == one && world.online && world.count("1 Life") == 1 && claims() == 1);
                assert(committed_progress().pending.count(hidden) && world.local.at("pending_feed_mode") == 0);
                assert(socket.sent[writes + 2][0].at("cmd") == (cold ? "Get" : "Set")); // A new connection publishes the recorded tracker tab again.
            } catch (const std::runtime_error& e) {
                const std::string_view reason = e.what();
                assert(replay != one && !world.online && reason.find(cold ? "differs from the journal" : "lost acknowledged checks or item history") != reason.npos);
            }
            assert(Json::parse(std::ifstream(journal)) == saved);
        }
        disconnected();
    }

    Room reconnect{config, socket, client_id};
    const Json full{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {reward, gift}}};
    connect(reconnect, true, {full});
    activate(reconnect, 1);
    assert(world.pending_ids.count(hidden) && committed_progress().pending.count(hidden));
    assert(feed_mode(world) == 0 && committed_progress().local.at("pending_feed_mode") == 0);
    reconnect.packet(feed_read_reply(reconnect, 1));
    assert(socket.sent.back()[0] == set_value(reconnect.feed_key, 3, "replace", 0, true));
    reconnect.packet({{"cmd", "SetReply"}, {"key", reconnect.feed_key}, {"value", 0}});
    reconnect.packet(full);
    assert(world.count("1 Life") == 2 && claims() == 1); // The gift arrived offline. Only its effect is pending.

    const auto first_visit = connection_permission;
    set_connection_mode(ConnectionMode::keep_online);
    assert(world.online && connection_permission == first_visit && first_visit->allowed);
    set_connection_mode(ConnectionMode::retry);
    assert(world.online && connection_permission == first_visit && first_visit->allowed);
    set_connection_mode(ConnectionMode::off); // Login completed before the title showed Start AP.
    assert(!world.online && world.ready && world.slot == 1);
    set_connection_mode(ConnectionMode::retry);
    assert(!world.online);
    try { first.activate(*first_visit); std::abort(); }
    catch (const net::TransportError&) {}
    assert(!world.online);
    Room changed{config, socket, client_id};
    connect(changed, true);
    changed.marker = std::string(32, '2');
    try { changed.activate(*connection_permission); std::abort(); }
    catch (const std::runtime_error& e) { assert(std::string_view(e.what()).find("Room identity marker changed") == 0); }
    assert(!world.online);
    Room shorter{config, socket, client_id};
    connect(shorter, true, {one});
    try { activate(shorter, 0); std::abort(); }
    catch (const std::runtime_error& e) { assert(std::string_view(e.what()).find("Server lost acknowledged checks or item history") == 0); }
    assert(world.count("1 Life") == 2 && !world.online);

    auto check_restore = [&](Json stored, int expected) {
        cold_login(config, full, std::move(stored), [&](Room&) {
            assert(world.count("1 Life") == 2 && claims() == 1);
            assert(feed_mode(world) == expected && committed_progress().local.at("feed_mode") == expected && world.options == options);
        });
    };
    for (const Json& value : {Json(nullptr), Json(true), Json("3"), Json(3.0), Json(4), Json(-1)}) check_restore(value, 0);
    check_restore(3, 3);
    const Config recovery = installation(config, "feed-recovery");
    preference_recovery(recovery, socket.sent, [&](Json stored, auto visit) { cold_login(recovery, full, std::move(stored), visit); });

    auto check_login = [&](const char* directory, bool played, std::initializer_list<Json> following, bool gap, int spent) {
        world = {};
        const Config fresh = installation(config, directory);
        Room room{fresh, socket, client_id};
        connect(room, played, following);
        const auto storage = login_storage(room, gap ? Json(marker) : Json(nullptr));
        const auto writes = socket.sent.size();
        if (gap) {
            receive_messages(room, {{gifts(2, 1), gifts(2, 1)}, {storage}});
            assert(socket.sent.size() == writes + 1 && !world.ready && room.staged.count("1 Life") == spent);
            receive_messages(room, {{gifts(0, 3), gifts(0, 3)}, {sync_reply(room, writes)}});
        } else {
            receive_messages(room, {{storage}, {gifts(0, 3)}});
            if (following.size() == 0) receive_messages(room, {{sync_reply(room, writes)}});
            const auto& create = socket.sent.back().at(0);
            assert(!world.ready && create.at("cmd") == "Set" && create.at("key") == room.marker_key);
            const Json reply{{"cmd", "SetReply"}, {"key", room.marker_key}, {"value", create.at("default")}};
            receive_messages(room, {{reply}});
        }
        assert(world.online && world.count("1 Life") == 3 && claims() == spent);
    };
    check_login("unplayed-history", false, {gifts(0, 3)}, false, 0);
    check_login("omitted-history", true, {}, false, 0);
    check_login("bundled-append", true, {gifts(0, 1), gifts(1, 2)}, false, 1);
    check_login("omitted-sync", true, {}, true, 0);
    check_login("empty-sync", true, {gifts(0, 0)}, true, 0);
    check_login("played-sync", true, {gifts(0, 1)}, true, 1);

    world = {};
    Room gap{config, socket, client_id};
    connect(gap, true, {gifts(0, 1)});
    const auto storage = login_storage(gap, marker);
    const auto writes = socket.sent.size();
    receive_messages(gap, {{gifts(max_history - 1, 1)}, {storage}, {gifts(0, 1)}});
    try { receive_messages(gap, {{sync_reply(gap, writes)}}); std::abort(); }
    catch (const std::runtime_error& e) { assert(std::string_view(e.what()) == "Room lost indexed item history during Sync"); }
    assert(!world.ready && socket.sent.size() == writes + 1);

    Room conflict{config, socket, client_id};
    connect(conflict, true, {gifts(0, 2)});
    receive_messages(conflict, {{gifts(4, 1)}});
    try { conflict.packet({{"cmd", "ReceivedItems"}, {"index", 1}, {"items", {reward}}}); std::abort(); }
    catch (const std::runtime_error& e) { assert(std::string_view(e.what()).find("Conflicting receipts") != std::string_view::npos); }

    auto peer_gift = reward, new_check = reward;
    peer_gift["player"] = 2; // Same location ID in another world.
    new_check["location"] = hidden;
    const Json split{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {gift, reward, peer_gift, new_check}}};
    const Json update{{"cmd", "RoomUpdate"}, {"checked_locations", {hidden}}};
    auto check_split = [&](const char* directory, bool storage_first, bool reopen) {
        world = {};
        const Config fresh = installation(config, directory);
        if (reopen) {
            Room empty{fresh, socket, client_id};
            connect(empty, false);
            activate(empty, nullptr, {}, nullptr, 0); // Only the value 1 marks a Standalone Randomizer room.
            world = {}; // This profile predates the race check and all four items.
        }
        Room room{fresh, socket, client_id};
        connect(room, true);
        const auto storage = login_storage(room, marker);
        if (!storage_first) receive_messages(room, {{gifts(0, 1)}});
        const auto writes = socket.sent.size();
        receive_messages(room, {{storage}, {update}, {split}, {split}});
        assert(socket.sent.size() == writes + 1 && !world.ready);
        receive_messages(room, {{sync_reply(room, writes)}});
        const int spent = reopen ? 0 : 2;
        assert(world.count("1 Life") == 4 && claims() == spent && world.local.at(move_effects::journal).at("1 Life") == spent);
        assert((world.checked_ids == std::set<Id>{race, hidden}) && recording::notices.empty());
    };
    check_split("split-history", false, false);
    check_split("storage-first-history", true, false);
    check_split("restored-history", true, true);

    world = {};
    const Config alone = installation(config, "standalone");
    Room only{alone, socket, client_id};
    connect(only, true, {gifts(0, 1)});
    activate(only, nullptr, {race}, nullptr, 1);
    only.command_room->item_names[life] = "1 Life";
    only.packet(gifts(1, 1));
    expect_notice(OverlayCategory::received, {{"Got "}, {"1 Life", HudColor::cyan}});
    // The shortcut mask: the room's bits merge into the journal, and a bit that the room lacks goes out with "or".
    world.local["shortcuts"] = 2;
    only.packet({{"cmd", "SetReply"}, {"key", only.shortcuts_key}, {"value", 5}});
    assert(world.local.at("shortcuts") == 7);
    checkpoint(alone);
    only.tick();
    assert(std::count(socket.sent.begin(), socket.sent.end(), Json::array({set_value(only.shortcuts_key, 0, "or", 7)})) == 1);

    world = {};
    const Config peer = installation(config, "second-install");
    Room late_join{peer, socket, client_id};
    connect(late_join, true, {gifts(0, 1)});
    receive_messages(late_join, {{gifts(1, 1), gifts(1, 1)}});
    activate(late_join, nullptr);
    assert(world.count("1 Life") == 2 && claims() == 1); // Only index zero came with Connected.

    late_join.command_room->item_names[life] = "1 Life";
    const Json delivery{{"cmd", "ReceivedItems"}, {"index", 2}, {"items", {{{"item", life}, {"location", -1}, {"player", 1}, {"flags", 2}}}}};
    late_join.packet(delivery);
    late_join.packet(delivery);
    expect_notice(OverlayCategory::received, {{"Got "}, {"1 Life", HudColor::magenta}, {" from "}, {config.player, HudColor::cyan}});

    recording::journal_written = [&](const World& state) {
        assert(state.receipts.size() == 4);
        std::async(std::launch::async, [&] {
            std::unique_lock frame(world_mutex, std::try_to_lock);
            assert(frame.owns_lock() && world.receipts.size() == 3);
            world.check(star);
            world.local.at(move_effects::journal).at("1 Life") = 2;
            world.local[move_effects::saved_lives] = 7;
            set_item_feed(world, 2);
        }).get();
    };
    late_join.packet(gifts(3, 1));
    recording::journal_written = {};
    late_join.packet(gifts(3, 1));
    checkpoint(peer);
    assert(committed_progress().pending.count(star) && committed_progress().local.at(move_effects::saved_lives) == 7 && claims() == 2);
    assert(committed_progress().local.at("pending_feed_mode") == 2 && recording::notices.empty());

    late_join.games[3] = game; // A slot in slot_info can have no alias in players.
    Json::array_t batch(30, gift);
    batch.front()["player"] = 3;
    const auto sync = socket.sent.size();
    late_join.packet(gifts(33, 1));
    late_join.packet({{"cmd", "ReceivedItems"}, {"index", 4}, {"items", {batch.front()}}});
    assert(world.receipts.size() == 4 && recording::notices.empty() && socket.sent.size() == sync + 1);
    batch.insert(batch.begin(), {gift, gift, delivery.at("items")[0], gift});
    const Json replay{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", batch}};
    late_join.packet(replay);
    late_join.packet(sync_reply(late_join, sync));
    late_join.packet(replay);
    assert(recording::notices.size() == 20 && recording::refused == 1);
    assert(recording::notices[0].spans.back().text == "Player 3" && recording::notices[1].spans.back().text == "Server");
    assert(world.count("1 Life") == 34 && world.receipts.size() == 34 && committed_progress().items == world.receipts);

    // An offline checkpoint fails while the detached connector is still opening the socket.
    const auto visit = connection_permission;
    std::promise<void> stopped, closed;
    net::RecordingSocket::open = [&](net::RecordingSocket&) {
        {
            std::lock_guard lock(world_mutex);
            disconnected();
            world.check(hidden);
        }
        assert(stopped.get_future().wait_for(5s) == std::future_status::ready);
        assert(!visit->allowed);
        closed.set_value_at_thread_exit();
    };
    assert(std::filesystem::create_directory(profile_directory(peer, world) / "journal.tmp"));
    run_network(peer);
    assert(!connection_permission && !world.ready && !world.online && world.pending_ids.count(hidden));
    stopped.set_value();
    closed.get_future().get();
    net::RecordingSocket::open = {};
}
}

int main(int argc, char** argv) {
    using namespace ap;
    sent_text();
    const auto fixture = argc > 1 ? argv[1] : std::filesystem::path(__FILE__).parent_path() / "fixtures" / "slot-data.json";
    const auto slots = Json::parse(std::ifstream(fixture));
    auto options = slots.at("solo");
    options["npc_spots"] = slots.at("mixed_changes").at("npc_spots"); // Rex of Andy's House is on rex3.
    Config config;
    config.player = "BuzzPC";
    config.server = net::endpoint("wss://localhost/" + std::string(2032, 'x')); // Only the canonical URL exceeds 2048 bytes.
    blocked_room_socket(false);
    blocked_room_socket(true);
    canceled_handshakes(config, ConnectionMode::off);
    canceled_handshakes(config, ConnectionMode::keep_online);
    canceled_backoff(config);
    passive_menu_outage(config);
    config.directory = std::filesystem::temp_directory_path() / ("ts2-handshake-" + random_id());
    assert(std::filesystem::create_directory(config.directory));
    canceled_activation(config, false);
    canceled_activation(config, true);
    std::thread([&] { handshake(config, options); }).join(); // Release the profile's writer lock.
    std::filesystem::remove_all(config.directory);
}
