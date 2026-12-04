#include "../src/state.hpp"
#include "../src/missions.hpp"
#include "../src/moves.hpp"

#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace ap;

// A receipt's location can belong to a different game's slot.
constexpr Id race = 1966212167, hidden = 1966212168, crib_life = 1966212177;
constexpr Id laser = 0x75320000, token = laser + 45, life = laser + 61;
constexpr const char* race_name = "Andy's House - Race Token";
constexpr const char* hidden_name = "Andy's House - Hidden Token";
constexpr const char* inactive = "Andy's House - Life - Crib";
const Receipt starting{laser, -2, 0, 0}, gift{life, 81000, 2, 0};

Json committed_local;
std::size_t commits = 0;
std::string last_mission;

void expect(bool result, const std::string& message) {
    if (!result) throw std::runtime_error(message);
}

World authenticated() {
    World w;
    w.slot = 1;
    w.team = 0;
    w.seed = "94346551831541302589";
    w.options = {{"seed_name", w.seed}, {"coinsanity", 0}};
    w.local = {{"room_id", "0123456789abcdef0123456789abcdef"}};
    w.items = {{"Progressive Laser", laser}, {"Pizza Planet Token", token}, {"1 Life", life}};
    w.locations = {{race_name, race}, {hidden_name, hidden}, {inactive, crib_life}};
    w.active_ids = {race, hidden};
    w.receipts = {starting, gift};
    return w;
}

std::string contents(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    expect(file.good(), "opening test output");
    return {std::istreambuf_iterator<char>(file), {}};
}

void put(const fs::path& path, std::string_view value) {
    std::ofstream file(path, std::ios::binary);
    file << value;
    file.close();
    expect(file.good(), "writing test input");
}

void open(const Config& config, World& w, std::size_t history_size = 0) {
    std::string reason = "previous error";
    if (!initialize_profile(config, w, history_size, reason)) throw std::runtime_error("open: " + reason);
    expect(reason.empty(), "open left an old error");
}

void save(const Config& config, const World& w) {
    std::string reason;
    if (!persist_profile(config, w, reason)) throw std::runtime_error("save: " + reason);
}

void refused(const Config& config, World w) {
    std::string reason;
    const auto before = commits;
    expect(!initialize_profile(config, w, w.receipts.size(), reason) && !reason.empty() && before == commits, "expected profile refusal");
    expect(!persist_profile(config, w, reason), "failed initialization left a writable profile");
}

void receipts() {
    World w = authenticated();
    w.receipts.clear();
    std::string reason;
    auto packet = [&](std::size_t index, std::vector<Receipt> batch, ReceiptResult expected) {
        expect(receive_items(w, index, batch, reason) == expected, "unexpected receipt result: " + reason);
        expect((expected == ReceiptResult::invalid) != reason.empty(), "missing receipt result detail");
    };
    packet(0, {starting, gift}, ReceiptResult::ok);
    packet(1, {gift, gift}, ReceiptResult::ok);
    packet(0, {starting, gift, gift}, ReceiptResult::ok);
    packet(1, {gift}, ReceiptResult::ok);
    expect(w.count("1 Life") == 2 && w.count("Progressive Laser") == 1, "indexed repeats or retransmissions miscounted");
    packet(0, {starting, gift}, ReceiptResult::invalid);
    packet(4, {gift}, ReceiptResult::gap);
    packet(std::numeric_limits<std::size_t>::max(), {}, ReceiptResult::invalid);
    for (const auto& conflicting : std::vector<Receipt>{{life, 81000, 2, 1}, {token, 81000, 2, 0},
                                                       {life, -1, 2, 0}, {life, 81000, 3, 0}}) {
        packet(1, {conflicting}, ReceiptResult::invalid);
    }
    packet(3, {gift, {1984, 81000, 2, 0}}, ReceiptResult::invalid);
    packet(3, {{life, crib_life, 1, 0}}, ReceiptResult::invalid);
    packet(3, {{life, 81000, -1, 0}}, ReceiptResult::invalid);
    packet(3, {{life, 81000, 0, 8}}, ReceiptResult::invalid);
    expect(w.receipts.size() == 3 && w.count("1 Life") == 2, "invalid batch made partial grants");
    packet(2, {gift, {token, 4500000001, 2, 1}}, ReceiptResult::ok);
    expect(w.count("Pizza Planet Token") == 1, "foreign 64-bit location narrowed");
}

void utilities() {
    World w = authenticated();
    w.options["skips"] = 2;
    expect(w.option("skips") == 2 && w.option("missing") == 0, "option value or default");
    w.check(race_name);
    w.goal();
    expect(w.pending_ids.empty() && !w.finished && last_mission.empty(), "inactive world recorded progress");
    w.ready = true;
    w.check(inactive);
    expect(w.pending_ids.empty() && last_mission == inactive && !w.active(inactive), "inactive check filtering or mission callback");
    w.check(race);
    w.check(crib_life);
    w.check(race_name);
    expect(w.active(race_name) && w.checked(race_name) && w.pending_ids == std::set<Id>{race}, "offline earned checks");
    w.scout({race}, 2);
    w.publish("ts2_current_level_1", "Bosses");
    expect(w.outgoing.empty(), "offline room event queued");
    w.online = true;
    for (unsigned i = 0; i < 1000; ++i) {
        w.publish("ts2_current_level_1", "Bosses");
        w.publish("ts2_current_level_1", "Andy's House");
        w.scout({race, race, crib_life}, 2);
        w.scout({hidden}, 2);
    }
    expect(w.outgoing.size() == 2, "repeat telemetry or scouts grew the queue");
    expect(w.outgoing[0].at("operations")[0].at("value") == "Andy's House", "replace coalescing");
    expect(w.outgoing[1].at("create_as_hint") == 2 && w.outgoing[1].at("locations") == Json::array({race, hidden}), "scout identities");
    for (int i = 0; i < 2000; ++i) w.publish("key_" + std::to_string(i), "test");
    expect(w.outgoing.size() == 128 && !w.publish("another_key", "test") && !w.scout({race}, 1), "full queue handling");
}

void coin_wallet() {
    expect(valid_coin_wallet(Json::object()) && valid_coin_wallet({{"0:1", 1}, {"3:103", 1}, {"9:88", 1}}),
           "valid coin sources rejected");
    for (const char* key : {"0", "00:1", "0:01", "0:0", "0:94", "10:1"}) {
        expect(!valid_coin_wallet({{key, 1}}), std::string("invalid coin source accepted: ") + key);
    }
    for (const Json& value : {Json(true), Json("1"), Json(1.0), Json(0)}) {
        expect(!valid_coin_wallet({{"0:1", value}}), "invalid coin value accepted: " + value.dump());
    }
    expect(!valid_coin_wallet({{"0", Json::array({1, "2"})}}), "per-level coin list accepted");
}

void profile_effects(const Config& config) {
    auto login = authenticated();
    login.local["room_id"] = std::string(32, '1');
    login.checked_ids = {race};
    login.options["npc_souls"] = 1;
    login.options["omit_souls"] = {"Woody"};
    login.items["Soul of Woody"] = 0x75320064;
    login.receipts.insert(login.receipts.begin(), {0x75320064, -2, 0, 0});
    const Receipt trap{laser + 56, -1, 0, 4};
    login.items["Freeze Buzz Trap"] = trap.item;
    login.receipts.push_back(trap);
    const auto history_size = login.receipts.size();
    login.receipts.insert(login.receipts.end(), {gift, trap}); // Arrived between Connected and Retrieved.
    auto title = login;
    open(config, title, history_size);
    const auto journal = profile_directory(config, title) / "journal.json";
    const auto effects = Json::parse(contents(journal)).at("local").at("move_effects");
    expect(effects.size() == 15, "first login omitted effect counters");
    expect(title.count("1 Life") == 2 && effects.at("1 Life") == 1 && title.count("Freeze Buzz Trap") == 2 &&
           effects.at("Freeze Buzz Trap") == 1, "fresh profile spent the wrong login receipts");

    std::string reason;
    expect(receive_items(title, title.receipts.size(), {gift}, reason) == ReceiptResult::ok, reason);
    save(config, title);
    login.receipts.push_back(gift); // Journaled on the title screen, still unspent.
    login.receipts.push_back(trap); // First seen in the room's history after reopening the game.
    open(config, login, login.receipts.size());
    expect(login.count("Soul of Woody") == 1, "omitted soul counted in addition to its starting receipt");
    expect(login.count("1 Life") == 3 && login.count("Freeze Buzz Trap") == 3 && login.local.at("move_effects") == effects &&
           !login.local.contains("move_lives"), "reopening the profile spent the title gift or the trap received while closed");

    auto empty = authenticated();
    empty.local["room_id"] = std::string(32, '4');
    empty.checked_ids = {race};
    empty.receipts.clear();
    open(config, empty);
    expect(receive_items(empty, 0, {gift}, reason) == ReceiptResult::ok, reason);
    save(config, empty);
    expect(empty.count("1 Life") == 1 && committed_local.at("move_effects").at("1 Life") == 0,
           "a first live receipt at index zero was treated as history");
}

void exercise(Config config) {
    profile_effects(config);
    World w = authenticated();
    const auto directory = profile_directory(config, w), journal = directory / "journal.json";
    expect(directory == config.directory / "ToyStory2AP" / "profiles" / "71dec2e8ccb6c78e", "unexpected AP profile path");
    const auto unrelated = config.directory / "profiles" / directory.filename() / "journal.json";
    fs::create_directories(unrelated.parent_path());
    put(unrelated, "belongs to another mod");
    const auto vanilla = config.directory.parent_path() / "Toy202.sav";
    put(vanilla, "ordinary cleared game");
    for (const auto& field : {"seed", "slot", "team", "room"}) {
        World other = w;
        const std::string key(field);
        if (key == "seed") other.seed = "../../escape:CON";
        if (key == "slot") ++other.slot;
        if (key == "team") ++other.team;
        if (key == "room") other.local["room_id"] = std::string(32, 'f');
        auto path = profile_directory(config, other);
        expect(path != directory && path.parent_path() == directory.parent_path() && path.is_absolute(), "unsafe or colliding profile paths");
    }
    w.inventory["Pizza Planet Token"] = 99;
    // Run the initial authentication on a short-lived writer so reopening reads a released, marked lock file.
    std::string initial_error;
    bool created = false;
    std::thread first_writer([&] { created = initialize_profile(config, w, 0, initial_error); });
    first_writer.join();
    expect(created, initial_error);
    expect(w.count("Pizza Planet Token") == 0 && w.count("1 Life") == 1 && w.pending_ids.empty() && !w.finished,
           "fresh profile imported save data or inventory");
    const auto effects = Json::parse(contents(journal)).at("local").at("move_effects");
    expect(effects.size() == 15 && effects == w.local.at("move_effects"), "fresh profile omitted effect counters");
    for (const char* name : move_effects::names) expect(effects.at(name) == 0, "fresh slot spent starting inventory");
    expect(contents(journal).find(config.password) == std::string::npos, "stored room password");
    const auto slot = directory / "saves" / "Toy201.sav";
    fs::create_directory(slot.parent_path());
    put(slot, "native slot 1");
    w = authenticated();
    open(config, w);
    auto last = contents(journal);
    bool blocked = false;
    std::thread other([&] {
        World second = authenticated();
        std::string reason;
        blocked = !persist_profile(config, second, reason) && !initialize_profile(config, second, 0, reason);
    });
    other.join();
    expect(blocked && contents(journal) == last, "overlapping writer accepted");

    w.ready = true;
    w.check(race_name);
    w.check(hidden_name);
    w.goal();
    w.local["coins"] = {{"0:1", 1}, {"3:103", 1}};
    w.local["move_effects"]["1 Life"] = 1;
    w.local["shortcuts"] = 16383;
    w.local["sample_mechanic"] = {{"visited", {1, 3}}, {"consumed", true}};
    save(config, w);
    expect(committed_local == w.local, "missing durable claim notification");
    last = contents(journal);
    for (int invalid = 0; invalid < 8; ++invalid) {
        auto stale = w;
        if (invalid == 0) stale.pending_ids.clear();
        if (invalid == 1) stale.finished = false;
        if (invalid == 2) stale.receipts[1].flags = 4;
        if (invalid == 3) stale.local["move_effects"]["1 Life"] = 0;
        if (invalid == 4) stale.local["coins"].erase("0:1");
        if (invalid == 5) stale.local["coins"]["0:-1"] = 1;
        if (invalid == 6) stale.local["room_id"] = std::string(32, 'f');
        if (invalid == 7) stale.inventory["1 Life"] = 2;
        std::string reason;
        const auto before = commits;
        expect(!persist_profile(config, stale, reason) && !reason.empty() && commits == before && contents(journal) == last,
               "invalid snapshot replaced the journal or confirmed a one-shot");
    }

    // A crash after sending a check but before saving its acknowledgement leaves an earned pending ID on disk.
    const auto stage = directory / "journal.tmp";
    put(stage, "{interrupted");
    World replay = authenticated();
    replay.checked_ids = {race};
    replay.receipts.push_back(gift);
    open(config, replay);
    expect(replay.pending_ids == std::set<Id>{hidden} && replay.checked_ids == std::set<Id>{race} && replay.finished,
           "reopen did not reconcile pending IDs and goal");
    expect(replay.local == w.local && replay.count("1 Life") == 2 && replay.outgoing.empty(), "reopen changed local progress or counts");
    expect(!fs::exists(stage), "interrupted stage was left behind");
    World valid = authenticated();
    valid.checked_ids = replay.checked_ids;
    valid.receipts = replay.receipts;
    last = contents(journal);
    for (int mismatch = 0; mismatch < 6; ++mismatch) {
        auto altered = valid;
        auto changed = config;
        if (mismatch == 0) altered.checked_ids.clear();
        if (mismatch == 1) altered.receipts.pop_back();
        if (mismatch == 2) altered.receipts.front().location = -1;
        if (mismatch == 3) altered.options["coinsanity"] = 1;
        if (mismatch == 4) changed.player = "Someone else";
        if (mismatch == 5) altered.active_ids.erase(hidden);
        refused(changed, altered);
        expect(contents(journal) == last, "mismatched room changed the journal");
    }

    auto doc = Json::parse(last);
    std::vector<std::string> broken = {"", "{\"version\":", std::string(40, '[') + "0" + std::string(40, ']')};
    auto invalid_field = [&](const char* field, Json value) {
        auto damaged = doc;
        damaged[field] = std::move(value);
        broken.push_back(damaged.dump());
    };
    invalid_field("goal", "true");
    invalid_field("local", Json::array());
    invalid_field("pending", {hidden, hidden});
    invalid_field("pending", {crib_life});
    invalid_field("items", {{laser, -2, std::numeric_limits<std::uint64_t>::max(), 0}});
    invalid_field("version", 2);
    auto local = doc.at("local");
    local.erase("move_effects");
    invalid_field("local", local);
    local = doc.at("local");
    auto& counters = local.at("move_effects");
    counters.erase("Extra Battery");
    invalid_field("local", local);
    counters["Unknown effect"] = 0;
    invalid_field("local", local);
    counters = doc.at("local").at("move_effects");
    for (const Json& bad : std::vector<Json>{-1, 1.0, "1", std::numeric_limits<std::uint64_t>::max(), 3}) {
        counters.at("1 Life") = bad;
        invalid_field("local", local);
    }
    local = doc.at("local");
    local["rex_hints"] = 1;
    invalid_field("local", local);
    local = doc.at("local");
    local["pending_feed_mode"] = 1.0;
    invalid_field("local", local);
    local = doc.at("local");
    local["pending_feed_base"] = 0;
    invalid_field("local", local);
    local["pending_feed_mode"] = 1;
    for (const Json& bad : {Json(-2), Json(4), Json(false), Json(0.0)}) {
        local["pending_feed_base"] = bad;
        invalid_field("local", local);
    }
    doc["local"]["coins"]["3:104"] = 1;
    broken.push_back(doc.dump());
    auto latest = valid;
    latest.receipts.push_back(gift); // A third Life in the room cannot justify a third claim in the saved journal.
    for (const auto& damaged : broken) {
        put(journal, damaged);
        refused(config, latest);
        expect(contents(journal) == damaged, "corrupt journal was silently replaced");
    }
    fs::resize_file(journal, 8 * 1024 * 1024 + 1);
    refused(config, valid);
    expect(fs::file_size(journal) == 8 * 1024 * 1024 + 1, "oversized journal was truncated");
    fs::remove(journal);
    refused(config, valid);
    expect(!fs::exists(journal), "missing committed journal was treated as a fresh game");
    auto restarted = valid;
    restarted.local["room_id"] = std::string(32, '2');
    const auto first_directory = profile_directory(config, restarted);
    fs::create_directory(first_directory);
    put(first_directory / "journal.tmp", "torn first write");
    open(config, restarted);
    expect(restarted.pending_ids.empty() && !fs::exists(first_directory / "journal.tmp"), "unfinished first write blocked the profile");
    put(journal, last);
    fs::create_directory(stage);
    refused(config, valid); // The login write runs even when the journal is already current.
    fs::remove(stage);
    auto recovered = valid;
    open(config, recovered);
    put(journal, "manually changed while running");
    std::string reason;
    expect(!persist_profile(config, recovered, reason) && contents(journal) == "manually changed while running", "overwrote external changes");
    put(journal, last);
    Config moved = config;
    moved.endpoint = {"ws://example.test:50000/", false};
    auto same_room = valid;
    open(moved, same_room);
    expect(same_room.pending_ids == std::set<Id>{hidden} && same_room.finished, "a changed room address lost the profile");
    auto independent = authenticated();
    independent.local["room_id"] = std::string(32, '3');
    open(config, independent);
    expect(independent.pending_ids.empty() && !independent.finished && !independent.local.contains("coins"), "mixed independent rooms");
    expect(contents(unrelated) == "belongs to another mod", "touched a journal outside the AP runtime directory");
    expect(contents(slot) == "native slot 1", "changed the profile's native save");
    expect(contents(vanilla) == "ordinary cleared game", "touched a vanilla save");
}
}

namespace ap {
Id mission_star_for_event(const World&, std::string_view) { return 0; }
void mission_event(World&, std::string_view name) { last_mission = name; }
void moves_committed(const World& saved) {
    ++commits;
    committed_local = saved.local;
}
}

int main() {
    try {
        receipts();
        utilities();
        coin_wallet();
        auto root = fs::temp_directory_path() / ("ts2-state-test-" + std::to_string(std::random_device{}()));
        expect(fs::create_directory(root), "failed to create isolated test directory");
        Config config;
        config.directory = root / "scripts";
        fs::create_directory(config.directory);
        config.endpoint = {"wss://example.test:38281/", true};
        config.player = "BuzzPC";
        config.password = "test-only-room-password";
        std::exception_ptr failure;
        std::thread worker([&] { try { exercise(config); } catch (...) { failure = std::current_exception(); } });
        worker.join(); // Release the worker's profile lock before removing the temporary fixture on Windows.
        if (failure) std::rethrow_exception(failure);
        fs::remove_all(root);
        std::cout << "Profile persistence, receipt replay and room queue tests passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
