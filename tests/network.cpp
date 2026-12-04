// Win32 room worker test: link with every src object except network.obj.
#include "../src/api.hpp"
#include "../src/hints.hpp"
#include "../src/moves.hpp"
#include "../src/overlay.hpp"
#include "../src/skip_videos.hpp"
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
    explicit RecordingSocket(const Endpoint&) {}
    RecordingSocket(const Endpoint&, const std::shared_ptr<ConnectionPermission>&) { open(*this); }
    Json sent = Json::array();
    void send(std::string text) {
        if (write) write();
        sent.push_back(Json::parse(text));
    }
    std::optional<std::string> receive(std::chrono::milliseconds) { return read(); }
};
}

namespace ap::offline_videos { void refresh() {} }
namespace ap::recording {
struct Notice { OverlayCategory category; HudLine spans; };
std::vector<Notice> notices;
size_t refused = 0;
std::string last_log;
std::function<void(std::string_view)> on_log;
std::function<void(const World&)> journal_written;
bool persist_profile(const Config& config, const World& state, std::string& reason) {
    if (!ap::persist_profile(config, state, reason)) return false;
    if (journal_written) journal_written(state);
    return true;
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
#define skip_videos offline_videos
#define WebSocket RecordingSocket
#include "../src/network.cpp"
#undef WebSocket
#undef skip_videos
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
    set_connection_allowed(true);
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
        assert(recv(peer, bytes, sizeof(bytes), MSG_PEEK) > 0); // The server leaves the frame unread.
        const auto deadline = Clock::now() + 3s;
        unsigned previous;
        do {
            previous = sent;
            assert(Clock::now() < deadline && client.wait_for(150ms) == std::future_status::timeout);
        } while (sent != previous);
    }
    const auto deadline = Clock::now() + 1s;
    set_connection_allowed(false);
    set_connection_allowed(true);
    assert(Clock::now() < deadline && client.wait_until(deadline) == std::future_status::ready);
    client.get();
    closesocket(peer);

    // Drive the old visit's socket-open callback without a progress callback between DNS and connect.
    assert(curl_easy_setopt(curl.get(), CURLOPT_URL, endpoint.url.c_str()) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_CONNECT_ONLY, 1L) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_OPENSOCKETDATA, visit.get()) == CURLE_OK);
    assert(curl_easy_setopt(curl.get(), CURLOPT_OPENSOCKETFUNCTION, net::ConnectionPermission::open_socket) == CURLE_OK);
    assert(curl_easy_perform(curl.get()) == CURLE_COULDNT_CONNECT && WSAPoll(&ready, 1, 0) == 0);
    set_connection_allowed(false);
    closesocket(listener);
}

constexpr char refusal[] = R"([{"cmd":"ConnectionRefused","errors":["current visit"]}])";

void canceled_handshakes(const Config& config) {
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
    set_connection_allowed(true);
    assert(first_open.wait_for(2s) == std::future_status::ready);
    set_connection_allowed(false);
    set_connection_allowed(true);
    assert(sending.get_future().wait_for(2s) == std::future_status::ready); // First upgrade is still blocked.
    finish_open.set_value();
    open_done.get_future().get();
    set_connection_allowed(false);
    set_connection_allowed(true);
    finish_send.set_value(); // An error already in flight belongs to the canceled visit.
    assert(reading.get_future().wait_for(2s) == std::future_status::ready);
    set_connection_allowed(false);
    set_connection_allowed(true);
    finish_read.set_value();
    assert(worker.wait_for(2s) == std::future_status::ready);
    worker.get();
    assert(attempts == 4 && recording::last_log == "Archipelago stopped: AP connection refused: current visit");
    set_connection_allowed(false);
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
    set_connection_allowed(true);
    auto worker = std::async(std::launch::async, [&] { run_network(config); });
    assert(first_retry.get_future().wait_for(2s) == std::future_status::ready);
    set_connection_allowed(false);
    finish_log.set_value();
    assert(worker.wait_for(1200ms) == std::future_status::timeout && attempts == 1);
    set_connection_allowed(true);
    assert(long_retry.get_future().wait_for(3s) == std::future_status::ready);
    const auto deadline = Clock::now() + 1s;
    set_connection_allowed(false);
    set_connection_allowed(true);
    assert(worker.wait_until(deadline) == std::future_status::ready);
    worker.get();
    assert(attempts == 4 && recording::last_log == "Archipelago stopped: AP connection refused: current visit");
    set_connection_allowed(false);
    recording::on_log = {};
    net::RecordingSocket::open = {};
}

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
    login.staged.checked_ids.insert(1);
    login.received_items({{"index", 0}, {"items", {{{"item", 3}, {"location", -1}, {"player", 0}, {"flags", 0}}}}});

    set_connection_allowed(true);
    const auto visit = connection_permission;
    std::promise<void> written, resume;
    std::thread worker([&] {
        if (reconnect) {
            first.activate(*visit);
            {
                std::lock_guard lock(world_mutex);
                world.check(1);
                disconnected();
            }
            checkpoint(config);
        }
        std::filesystem::path directory;
        recording::journal_written = [&](const World& state) {
            directory = profile_directory(config, state);
            const auto journal = Json::parse(std::ifstream(directory / "journal.json"));
            assert(journal.at("room").at("room_id") == login.marker && journal.at("checked") == Json::array({1}));
            written.set_value();
            assert(resume.get_future().wait_for(5s) == std::future_status::ready);
        };
        recording::last_log.clear();
        try { login.activate(*visit); std::abort(); }
        catch (const net::TransportError&) {}
        recording::journal_written = {};
        assert(!login.live && !world.online && world.ready == reconnect && recording::last_log.empty() && socket.sent.empty());
        checkpoint(config);
        if (reconnect) {
            const auto& saved = committed_progress();
            assert(world.command_room == first.command_room && world.pending_ids == std::set<Id>{2});
            assert(saved.checked == std::set<Id>{1} && saved.pending == std::set<Id>{2} && saved.items == login.staged.receipts);
        } else {
            assert(world.slot < 0 && world.local.empty() && !world.command_room);
            assert(std::ifstream(directory / "writer.lock").get() == '1');
        }
        Room retry{config, socket, client_id};
        retry.staged = login.staged;
        retry.marker = login.marker;
        retry.activate(*connection_permission);
        assert(retry.live && world.online && world.command_room == retry.command_room && world.receipts == login.staged.receipts);
    });
    assert(written.get_future().wait_for(5s) == std::future_status::ready);
    set_connection_allowed(false);
    set_connection_allowed(true); // A new title visit before the old worker returns from the write.
    {
        std::lock_guard lock(world_mutex);
        assert(!world.online && world.ready == reconnect && !visit->allowed);
        if (reconnect) world.check(2);
    }
    resume.set_value();
    worker.join();
    set_connection_allowed(false);
    world = {};
}

void room_preferences(Room& room, bool feed_subscribed) {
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
        if (feed_subscribed || (ours && packet.at("want_reply") == true)) room.packet(packet);
    };

    sent.clear();
    assert(feed_mode(world) == stored);

    tick();
    assert(feed_mode(world) == 0 && committed_progress().local.at("feed_mode") == 0 && sent.empty());
    set_item_feed(world, 0);
    tick();
    assert(sent.empty() && !world.local.contains("pending_feed_mode")); // The room already stores Off.
    set_item_feed(world, 1);
    set_item_feed(world, 0);
    tick();
    assert(sent.empty() && !world.local.contains("pending_feed_mode"));

    set_item_feed(world, 1);
    room.tick();
    assert(sent.empty()); // Write the choice to the journal before sending it.
    tick();
    const auto first = take_set();
    set_item_feed(world, 2);
    tick();
    assert(sent.empty());
    // The server processes the peer's Sent and Received writes before our in-flight Sent.
    for (int mode : {1, 2}) apply_set(set_value(room.feed_key, 3, "replace", mode, true), false);
    apply_set(first, true);
    assert(stored == 1 && feed_mode(world) == 2);
    tick();
    apply_set(take_set(), true);
    tick();
    assert(stored == 2 && committed_progress().local.at("feed_mode") == 2);
    assert(!committed_progress().local.contains("pending_feed_mode") && sent.empty() && !feed_subscribed);
}

void handshake(const Config& config, Json options) {
    set_connection_allowed(true);
    const std::string client_id = "test", marker(32, '1');
    constexpr Id race = 1966212167, hidden = 1966212168, star = 1966220072, life = 1966211133;
    const std::string star_name = "Andy's House - Star Command Mission - Race Token";
    options["race_missions"] = options["race_mission_pool"] = options["race_missions_required"] = 1;
    options["missions"] = {{"race", "Andy's House", "Andy's House - Race Token", star_name, 0, star}};
    options["mission_required"] = {{"race", 1}};
    const Json reward{{"item", life}, {"location", race}, {"player", 1}, {"flags", 0}};
    const Json gift{{"item", life}, {"location", -1}, {"player", 0}, {"flags", 0}};
    net::RecordingSocket socket({});
    auto connect = [&](Room& room, bool checked) {
        room.packet({{"cmd", "RoomInfo"}, {"games", {game}}, {"datapackage_checksums", {{game, checksum}}},
                     {"seed_name", options.at("seed_name")}, {"password", false}});
        room.catalog = true;
        room.staged.items = {{"1 Life", life}};
        room.staged.locations = {{"Andy's House - Race Token", race}, {"Andy's House - Hidden Token", hidden}, {star_name, star}};
        const Json player{{"team", 0}, {"slot", 1}, {"name", config.player}, {"alias", config.player}};
        const Json slot{{"game", game}, {"name", config.player}, {"type", 1}};
        room.packet({{"cmd", "Connected"}, {"team", 0}, {"slot", 1}, {"players", {player}}, {"slot_info", {{"1", slot}}},
                     {"slot_data", options}, {"checked_locations", checked ? Json::array({race}) : Json::array()},
                     {"missing_locations", checked ? Json::array({hidden, star}) : Json::array({race, hidden, star})}});
    };
    const auto suffix = "0_1_" + options.at("seed_name").get<std::string>();
    const auto peer_key = "ts2_mission_ool_" + suffix;
    auto activate = [&](Room& room, Json feed) {
        Json keys = Json::object();
        const auto& requests = socket.sent.back();
        assert(requests[0].at("cmd") == "SetNotify" && requests[1].at("cmd") == "Get");
        const auto& notified = requests[0].at("keys");
        const bool feed_subscribed = std::count(notified.begin(), notified.end(), "ts2_item_feed_" + suffix) != 0;
        assert(std::count(notified.begin(), notified.end(), peer_key) == 0);
        for (const auto& key : requests[1].at("keys")) keys[key.get<std::string>()] = nullptr;
        assert(!keys.contains(peer_key));
        keys.at("ts2_item_feed_" + suffix) = std::move(feed);
        keys.at(room.marker_key) = marker;
        room.packet({{"cmd", "Retrieved"}, {"keys", keys}});
        room.activate(*connection_permission);
        assert(world.online && world.ready && world.checked_ids == std::set<Id>{race});
        return feed_subscribed;
    };
    auto claims = [] { return committed_progress().local.at(move_effects::journal).at("1 Life").get<int>(); };

    Json stored_feed = nullptr;
    auto visit_feed_profile = [&](const char* installation, auto visit) {
        Config profile = config;
        profile.directory /= installation;
        std::filesystem::create_directory(profile.directory);
        world = {};
        Room room{profile, socket, client_id};
        connect(room, true);
        const auto requests = socket.sent.size();
        activate(room, stored_feed);
        assert(socket.sent.size() == requests);
        socket.sent.clear();
        visit(room);
    };
    visit_feed_profile("legacy-feed", [&](Room& room) {
        room.tick();
        assert(socket.sent.empty() && feed_mode(world) == 3 && !world.local.contains("feed_mode"));
        world.local["feed_mode"] = 0; // A legacy journal records Off only on this installation.
        checkpoint(room.config);
    });
    visit_feed_profile("legacy-feed", [&](Room& room) {
        room.tick();
        assert(socket.sent.empty() && feed_mode(world) == 0);
        set_item_feed(world, 0);
        checkpoint(room.config);
        room.tick();
        assert(socket.sent == Json::array({Json::array({set_value(room.feed_key, 3, "replace", 0, true)})}));
        stored_feed = socket.sent[0][0].at("operations")[0].at("value");
        room.packet({{"cmd", "SetReply"}, {"key", room.feed_key}, {"value", stored_feed}});
    });
    visit_feed_profile("fresh-feed", [&](Room& room) {
        room.tick();
        assert(socket.sent.empty() && feed_mode(world) == 0 && committed_progress().local.at("feed_mode") == 0);
    });

    world = {};
    options.erase("omit_souls"); // A 4.0.0 slot keeps its generated feed mode and journal identity.
    options["on_screen_item_feed"] = 2;
    Room first{config, socket, client_id};
    connect(first, false); // Stock omits ReceivedItems for an empty starting inventory.
    first.packet({{"cmd", "RoomUpdate"}, {"checked_locations", {race}}});
    first.packet({{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {reward}}});
    const bool feed_subscribed = activate(first, 0);
    const Json retrieved{{"cmd", "Retrieved"}, {"keys", {{peer_key, {star}}}}};
    const Json set_reply{{"cmd", "SetReply"}, {"key", peer_key}, {"value", {star}}};
    for (const auto& packet : {retrieved, set_reply}) {
        first.packet(packet);
        const auto house_race = mission_table(world).at(1).at(1);
        assert(house_race.text == "open   " && house_race.color == HudColor::green);
    }
    assert(world.count("1 Life") == 1 && claims() == 0);
    room_preferences(first, feed_subscribed);

    {
        std::lock_guard lock(world_mutex);
        disconnected(); // A started AP game can earn more checks during a transport outage.
        world.check(hidden);
        world.local.at(move_effects::journal).at("1 Life") = 1;
        set_item_feed(world, 0);
    }
    checkpoint(config);
    assert(world.ready && !world.online && claims() == 1 && committed_progress().pending.count(hidden));

    Room reconnect{config, socket, client_id};
    connect(reconnect, true);
    const Json full{{"cmd", "ReceivedItems"}, {"index", 0}, {"items", {reward, gift}}};
    reconnect.packet(full);
    activate(reconnect, 1);
    assert(world.pending_ids.count(hidden) && committed_progress().pending.count(hidden));
    assert(feed_mode(world) == 0 && committed_progress().local.at("pending_feed_mode") == 0);
    reconnect.tick();
    assert(socket.sent.back()[0] == set_value(reconnect.feed_key, 3, "replace", 0, true));
    reconnect.packet({{"cmd", "SetReply"}, {"key", reconnect.feed_key}, {"value", 0}});
    checkpoint(config);
    reconnect.packet(full);
    assert(world.count("1 Life") == 2 && claims() == 1); // The gift arrived offline. Only its effect is pending.

    const auto first_visit = connection_permission;
    set_connection_allowed(false); // Login completed before the title showed Start AP.
    assert(!world.online && world.ready && world.slot == 1);
    set_connection_allowed(true);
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

    auto check_restore = [&](Json stored, int expected) {
        world = {};
        Room reopen{config, socket, client_id};
        connect(reopen, true);
        reopen.packet(full);
        activate(reopen, std::move(stored));
        assert(feed_mode(world) == expected && committed_progress().local.at("feed_mode") == expected && world.options == options);
    };
    for (const Json& value : {Json(nullptr), Json(true), Json("3"), Json(3.0), Json(4), Json(-1)}) check_restore(value, 0);
    check_restore(3, 3);

    world = {};
    Config peer = config;
    peer.directory /= "second-install";
    std::filesystem::create_directory(peer.directory);
    Room late_join{peer, socket, client_id};
    connect(late_join, true);
    late_join.packet(full);
    activate(late_join, nullptr);
    assert(world.count("1 Life") == 2 && claims() == 2); // No journal here: adopt the played slot's history.
    assert(feed_mode(world) == 2);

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

int main() {
    using namespace ap;
    gap();
    sent_text();
    const auto fixture = std::filesystem::path(__FILE__).parent_path() / "fixtures" / "slot-data.json";
    const auto options = Json::parse(std::ifstream(fixture)).at("solo");
    Config config;
    config.player = "BuzzPC";
    config.server = "localhost";
    blocked_room_socket(false);
    blocked_room_socket(true);
    canceled_handshakes(config);
    canceled_backoff(config);
    config.directory = std::filesystem::temp_directory_path() / ("ts2-handshake-" + random_id());
    assert(std::filesystem::create_directory(config.directory));
    canceled_activation(config, false);
    canceled_activation(config, true);
    std::thread([&] { handshake(config, options); }).join(); // Release the profile's writer lock.
    std::filesystem::remove_all(config.directory);
}
