#include "../src/overlay.cpp"

#include <cassert>
#include <iostream>
#include <limits>

namespace ap {
World world;
std::mutex world_mutex;
static bool bound = true;
bool save_binding_ready() { return bound; }
int World::option(std::string_view key) const { return options.value(std::string(key), 0); }
static int file = 1, texture = 75, flushes = 0;
static int software = 0;
static hud_font::BitmapNode atlas{};
static hud_font::TextureSlot slot{{}, 75, &atlas};
static int subtitle = 0;
static std::int16_t paused = 0;
static bool gameplay = true;
bool in_gameplay_frame() { return gameplay; }
std::vector<std::string> hints_menu_frame(const Game&, World&) { return {}; }
static std::string painted;
static std::vector<std::pair<int, int>> positions;
static std::vector<std::uint32_t> markers;
static int marker_row = -1, band = 0;
static void (*hook)();
static void flush() { ++flushes; }
static int texture_id(int wanted) {
    assert(wanted == 31);
    return texture;
}
static hud_font::TextureSlot* texture_slot(unsigned id) {
    assert(id == 75);
    return &slot;
}
static void sprite(float x, float y, float width, float height, const UV* first, const UV* last, int id,
                   std::uint32_t color, int flags) {
    const bool offer = subtitle && gameplay && world.npc_dialogue.shop && world.npc_dialogue.file == file;
    const int top = offer ? 30 : paused ? 170 : (subtitle && gameplay ? 72 : 52);
    const int row = static_cast<int>(y * 256);
    if (!id && x == 0) {
        assert(y == 0 && width == 1 && color == 0xff000000 && flags == 0xc40);
        band = static_cast<int>(height * 256);
        return;
    }
    assert(!band); // The band is queued after the page, so the game draws it first.
    if (!id) {
        assert(x == 8.0f / 512 && width == 5.0f / 512 && height == 5.0f / 256 && flags == 0xc40);
        marker_row = row - 2;
        markers.push_back(color);
        return;
    }
    assert(width == 8.0f / 512 && height == 8.0f / 256 && x >= 16.0f / 512 && x + width <= 496.0f / 512);
    assert(row >= top && (row - top) % 10 == 0 && row + 10 <= 200); // Rows of 10 units that end above the lower HUD.
    assert(last->u - first->u == 8.0f / 256 && last->v - first->v == 8.0f / 256);
    assert(id == texture && color == 0xffffffff && flags == 0xc40);
    int tile = (static_cast<int>(first->u * 256) - 128) / 8 + (static_cast<int>(first->v * 256) - 64);
    assert(tile >= 0 && tile < static_cast<int>(glyphs.size()));
    painted += glyphs[tile];
    positions.emplace_back(static_cast<int>(x * 512), row);
    assert(marker_row < 0 || positions.back() == std::make_pair(16, marker_row)); // A marker starts its entry's first row.
    marker_row = -1;
}
std::uintptr_t Game::address(std::string_view key) const {
    if (key == "Toy2::RenderGame") return 0x10000;
    if (key == "Renderer::Sprite::DrawQueuedSprite") return reinterpret_cast<std::uintptr_t>(&flush);
    if (key == "Renderer::Sprite::Queue2DSprite") return reinterpret_cast<std::uintptr_t>(&sprite);
    if (key == "NGNLoader::GetTextureDataIndex") return reinterpret_cast<std::uintptr_t>(&texture_id);
    if (key == "NGNLoader::GetTextureDataByIndex") return reinterpret_cast<std::uintptr_t>(&texture_slot);
    if (key == "Renderer::g_isSoftwareRendering") return reinterpret_cast<std::uintptr_t>(&software);
    if (key == "Toy2::Dialogue::g_unk50A518") return reinterpret_cast<std::uintptr_t>(&subtitle);
    if (key == "Toy2::g_isPaused") return reinterpret_cast<std::uintptr_t>(&paused);
    return 0;
}
int Game::file() const { return ap::file; }
bool register_game_call(std::uintptr_t site, std::uintptr_t original, std::uintptr_t replacement, std::string&) {
    assert(site == 0x10985 && original == reinterpret_cast<std::uintptr_t>(&flush));
    hook = reinterpret_cast<void(*)()>(replacement);
    return true;
}
static void step(std::string_view expected, const std::vector<std::uint32_t>& colors = {}, int black = 0) {
    int before = flushes;
    painted.clear();
    positions.clear();
    markers.clear();
    band = 0;
    hook();
    // An offer page first draws the native sprites, then its lines on a black band from the top edge.
    assert(flushes == before + (black ? 2 : 1) && painted == expected && markers == colors && band == black);
}
static void post(OverlayCategory c, std::string_view msg) {
    std::lock_guard lock(world_mutex);
    queue_overlay(world, c, msg);
}

static void subtitle_layout() {
    items = notices = {};
    std::string left(47, 'x'), right(58, 'y');
    queue_overlay(world, OverlayCategory::received, left + " " + right, 3);
    auto receipt = [&](int top) {
        step("progression:" + left + right, {0xff00ff00});
        assert(positions.front() == std::make_pair(16, top));
        assert(positions[positions.size() - 59] == std::make_pair(488, top));
        assert(positions[positions.size() - 58] == std::make_pair(32, top + 10)); // A second row is indented.
        assert(positions.back() == std::make_pair(488, top + 10));
    };
    receipt(52);
    const auto until = items.front().until;
    paused = 1; // Entering Pause without a subtitle already draws the menu.
    receipt(170);
    gameplay = false;
    receipt(170);
    gameplay = true;
    paused = 0;
    subtitle = 1;
    receipt(72);
    paused = 1;
    step(""); // The final MainLoop frame draws both the subtitle and the pause menu.
    assert(items.size() == 1 && items.front().until == until);
    for (auto [open, main_loop] : {std::pair{1, false}, {1, true}, {0, true}}) {
        subtitle = open;
        gameplay = main_loop;
        paused = !main_loop;
        receipt(paused ? 170 : (open ? 72 : 52));
        assert(items.size() == 1 && items.front().until == until);
    }
    subtitle = 1;
    const std::string notice(60, 'n');
    post(OverlayCategory::system, notice + " " + right);
    step(notice + right + "progression:" + left + right, {0xff00ff00}); // A notice is drawn above the items.
    assert(positions.front() == std::make_pair(16, 72) && positions.back() == std::make_pair(488, 102));
    const auto notice_until = notices.front().until;
    paused = 1;
    step("");
    gameplay = false;
    post(OverlayCategory::received, "late");
    step(notice + right); // The pause band has three rows. The two-line item and the one behind it wait.
    assert(positions.front() == std::make_pair(16, 170) && positions.back() == std::make_pair(488, 180));
    assert(notices.front().until == notice_until && items.back().until == Clock::time_point::max());
    notices = {};
    step("progression:" + left + right + "late", {0xff00ff00}); // Without the notice both items fit.
    assert(positions.back().second == 190);
    paused = 0;
    gameplay = true;
}

static void dialogue() {
    notices = items = {};
    subtitle = 1;
    world.npc_dialogue.file = 1;
    world.npc_dialogue.coins = 7;
    world.command_room = std::make_shared<CommandRoom>();
    world.command_room->aliases[8] = "Ren\xc3\xa9^%s";
    for (Id id = 1; id <= 6; ++id) {
        world.npc_dialogue.rows.emplace_back(id, "12 coins: ");
        world.npc_dialogue.scouts.push_back(id);
        world.npc_rewards[id] = {"progressive item", 8, id == 6};
    }
    step(""); // Non-shop NPCs use their native dialogue, even with a reward row.
    world.npc_dialogue.shop = true;
    atlas.texture = nullptr;
    step(""); // Leave the native subtitle uncovered when the stock HUD font is missing.
    atlas.texture = &atlas;
    for (int i = 0; i < 2; ++i) {
        Page page;
        assert(visible_message(page) && page.shop && page.entries.size() == 8);
        for (size_t n = 1; n < 7; ++n) {
            assert(page.entries[n].lines[0] == "12 coins: ren? s's progressive item");
            assert(page.entries[n].color == (n == 6 ? 0xff00ff00 : 0)); // The item list's square for progression.
        }
    }
    std::string rows;
    for (int i = 0; i < 6; ++i) rows += "12coins:ren?s'sprogressiveitem";
    for (int pausing : {0, 1}) {
        paused = pausing; // The frame that enters pause still has the native box under the page.
        step("hamm'sshop.youkeepyour7coins.0of6claimed." + rows + "pressjumptocontinue.", {0xff00ff00}, 112);
        assert(positions.front() == std::make_pair(16, 30) && positions.back().second == 100);
    }
    paused = 0;
    post(OverlayCategory::received, "Waiting");
    world.command_room->aliases[8] = std::string(256, 'x');
    world.npc_rewards[1].label.assign(512, 'Y');
    Page long_entry;
    assert(visible_message(long_entry));
    assert(long_entry.entries[1].lines[0].find("...'s") != std::string::npos);
    assert(long_entry.entries[1].lines[1].substr(57) == "...");
    assert(items.size() == 1 && items.front().until == Clock::time_point::max()); // The item waits behind the offer.
    paused = 1;
    gameplay = false;
    step("waiting"); // A paused frame of the talk draws the list, like any paused frame.
    paused = 0;
    gameplay = true;
    world.npc_dialogue.rows.clear();
    step("myshopisempty!youkeepyour7coins.6of6claimed.pressjumptocontinue.", {}, 70);
    world.npc_dialogue.shop = false;
    step("waiting");
    assert(positions.front().second == 72);
    subtitle = 0;
    step("waiting");
    world.npc_dialogue = {};
}

static void feed_cycle() {
    items = {};
    notices = {};
    world.ready = true;
    world.local = Json::object();
    world.options["on_screen_item_feed"] = 0;
    post(OverlayCategory::sent, "before");
    post(OverlayCategory::received, "before");
    step("");

    const auto original_revision = item_feed_revision();
    const char* status[] = {"itemfeed:off", "itemfeed:sent", "itemfeed:received", "itemfeed:both"};
    const char* feed[] = {"", "sent", "got", "sentgot"};
    const std::size_t count[] = {0, 1, 1, 2};
    std::string old;
    for (int mode : {1, 2, 3, 0}) {
        post(OverlayCategory::system, "Shop");
        step("shop" + old); // A notice is drawn above the items.
        {
            std::lock_guard lock(world_mutex);
            cycle_item_feed(world);
            assert(world.local.at("feed_mode") == mode);
            assert(items.empty()); // No item of the previous mode survives Select.
        }
        step(status[mode]); // The newest notice replaces the one on screen.
        notices.front().until = Clock::now() - 1s;
        step("");

        post(OverlayCategory::sent, "Sent");
        post(OverlayCategory::received, "Got");
        assert(items.size() == count[mode]);
        step(feed[mode]);
        old = feed[mode];
    }
    assert(item_feed_revision() == original_revision + 4); // An item delayed through a full cycle is stale.

    world.options["on_screen_item_feed"] = 2;
    for (const Json& invalid : {Json(-1), Json(4), Json(1.5), Json(true), Json("2"), Json(nullptr),
                                Json(std::numeric_limits<std::uint64_t>::max())}) {
        world.local["feed_mode"] = invalid;
        post(OverlayCategory::sent, "ignored");
        post(OverlayCategory::received, "slot default");
        step("slotdefault");
        items = {};
    }
    {
        std::lock_guard lock(world_mutex);
        cycle_item_feed(world);
        assert(world.local.at("feed_mode") == 3);
    }
}

int check() {
    Game game;
    std::string why;
    assert(install_overlay(game, why));
    atlas.texture = &atlas;
    const char* feed[] = {"", "sent", "got!", "sentgot!"};
    const std::size_t count[] = {0, 1, 1, 2};
    for (int mode = 0; mode <= 3; ++mode) {
        items = {};
        notices = {};
        world.ready = true;
        world.options["on_screen_item_feed"] = mode;
        post(OverlayCategory::sent, "SENT");
        post(OverlayCategory::received, "Got!");
        step(feed[mode]);
        assert(items.size() == count[mode]);
        post(OverlayCategory::system, "Hamm (15 coins): A\nFish\tfrom Zo\xc3\xab%s ~");
        step(std::string("hamm(15coins):afishfromzo?s") + feed[mode]);
        for (int i = 0; i < 30; ++i) post(OverlayCategory::sent, "other");
        assert(items.size() == (mode & 1 ? 20 : count[mode])); // Five drawn and 15 waiting.
    }
    file = 16;
    step("");
    file = -1; // A demo or attract mode.
    step("");
    file = 1;
    bound = false;
    step("");
    post(OverlayCategory::system, "forbidden");
    assert(notices.size() == 1);
    bound = true;
    world.ready = false;
    step("");
    post(OverlayCategory::system, "forbidden");
    assert(notices.size() == 1);
    world.ready = true;
    texture = 0;
    step("");
    texture = 75;
    auto split = wrap(std::string(55, 'X') + " 123456");
    assert(split[0] == std::string(55, 'x') && split[1] == "  123456");
    auto longword = wrap(std::string(1000, 'A'));
    assert(longword[0] == std::string(60, 'a'));
    assert(longword[1] == "  " + std::string(55, 'a') + "...");
    assert(wrap(" \t\n ")[0].empty());

    items = {};
    notices = {};
    std::string full_line(60, 'x');
    post(OverlayCategory::sent, full_line);
    step(full_line);
    assert(positions.front().first == 16 && positions.back().first == 488);
    assert(items.front().until > Clock::now() + 4s && items.front().until <= Clock::now() + 5s); // Five seconds from its first frame.
    post(OverlayCategory::system, "one");
    post(OverlayCategory::system, "two");
    post(OverlayCategory::sent, "late");
    step("two" + full_line + "late"); // The newest notice replaces the older one and is drawn above the items.
    assert(positions.back().second == 72 && items[0].until < items[1].until); // An entry's time starts with its first frame.
    notices.front().until = Clock::now() - 1s;
    step(full_line + "late");
    items.front().until = Clock::now() - 1s;
    step("late");
    assert(positions.back().second == 52);
    items.front().until = Clock::now() - 1s;
    step("");
    feed_cycle();
    world.options["on_screen_item_feed"] = 3;
    const char* labels[] = {"filler:", "progression:", "useful:", "progression:", "trap:", "trap:", "trap:", "trap:"};
    const std::uint32_t colors[] = {0xff00ffff, 0xff00ff00, 0xffff00ff, 0xff00ff00, 0xffff0000, 0xffff0000, 0xffff0000, 0xffff0000};
    for (auto direction : {OverlayCategory::sent, OverlayCategory::received}) {
        items = notices = {};
        for (int flags = 0; flags <= 7; ++flags) queue_overlay(world, direction, "Some item", flags);
        queue_overlay(world, OverlayCategory::system, "Now Playing", 4);
        // Five items at once below the notice, each with its own color. The others wait and move up.
        for (int first = 0; first <= 7; ++first) {
            std::string text = "nowplaying";
            std::vector<std::uint32_t> squares;
            for (int flags = first; flags <= 7 && flags < first + 5; ++flags) {
                text += std::string(labels[flags]) + "someitem";
                squares.push_back(colors[flags]);
            }
            step(text, squares);
            assert(positions.back().second == 52 + 10 * static_cast<int>(squares.size()));
            assert(items.size() <= shown || items[shown].until == Clock::time_point::max());
            items.front().until = Clock::now() - 1s;
        }
        step("nowplaying");
    }
    subtitle_layout();
    dialogue();
    std::cout << "All overlay behavior checks passed.\n";
    return 0;
}
}
int main() { return ap::check(); }
