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
static int software = 0, hints_frames = 0, hints_closes = 0;
static std::uint32_t pixels[256 * 256];
static hud_font::BitmapNode atlas{};
static hud_font::TextureSlot slot{{}, 75, &atlas};
static int subtitle = 0, subtitle_anim = 4096;
static std::int16_t paused = 0;
static bool gameplay = true;
bool in_gameplay_frame() { return gameplay; }
static std::vector<HudLine> menu;
std::vector<HudLine> hints_menu_frame(const Game&, World&) { ++hints_frames; return menu; }
void close_hints_menu() { ++hints_closes; }
static int mask_texture = 76, mask_requests = 0;
int overlay_mask_texture(const Game& game, const OverlayFont& font) {
    assert(&game == native_game && texture && (!font.mask_pixels || font.mask_pixels == pixels));
    ++mask_requests;
    return font.mask_pixels ? mask_texture : 0;
}
static std::string painted;
static std::vector<std::pair<int, int>> positions;
static std::vector<std::uint32_t> inks;
static int band = 0;
static QueuedSprite native_sprite{}, measured_sprite{};
static const QueuedSprite* queue_head = &native_sprite;
static int available_sprites = 0, measurements = 0;
static float native_hud_width = 1;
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
    if (!height) {
        assert(available_sprites > 0 && !id && !x && !y && width == 1 && !color && flags == 0xc40);
        --available_sprites;
        ++measurements;
        measured_sprite.width = width * native_hud_width;
        queue_head = &measured_sprite;
        return;
    }
    const bool offer = subtitle && gameplay && world.npc_dialogue.shop && world.npc_dialogue.file == file;
    const int top = offer ? 30 : paused ? 170 : (subtitle && gameplay ? 72 : 52);
    const int row = static_cast<int>(y * 256);
    if (!id) { // The panel background is the only untextured sprite.
        assert(x == 0 && y == 0 && width == 1 && color == 0xff000000 && flags == 0xc40);
        band = static_cast<int>(height * 256);
        return;
    }
    assert(!band); // The band is queued after the page, so the game draws it first.
    assert(width == 8.0f / 512 * native_hud_width && height == 8.0f / 256);
    assert(x >= 2 * width && x + width <= 1 - 2 * width);
    int menu_y = menu.size() > 1 ? 100 - 5 * static_cast<int>(menu.size()) : 157;
    bool menu_row = paused && !menu.empty() && row >= menu_y && (row - menu_y) % 10 == 0 &&
                    row < menu_y + 10 * static_cast<int>(menu.size());
    assert(menu_row || (row >= top && (row - top) % 10 == 0 && row + 10 <= 200));
    const bool masked = id != texture;
    assert((masked ? id == mask_texture : color == 0xffffffff) && flags == 0xc40);
    const int size = masked ? 64 : 256;
    assert(last->u - first->u == 8.0f / size && last->v - first->v == 8.0f / size);
    int u = static_cast<int>(first->u * size) - (masked ? 0 : 128);
    int v = static_cast<int>(first->v * size) - (masked ? 0 : 64);
    assert(u >= 0 && u < 64 && u % 8 == 0 && v >= 0 && v % 8 == 0);
    int tile = u / 8 + v;
    assert(tile >= 0 && tile < static_cast<int>(glyphs.size()));
    painted += glyphs[tile];
    positions.emplace_back(static_cast<int>(x * 512), row);
    inks.push_back(masked ? color : 0);
}
std::uintptr_t Game::address(std::string_view key) const {
    if (key == "Toy2::RenderGame") return 0x10000;
    if (key == "Renderer::Sprite::DrawQueuedSprite") return reinterpret_cast<std::uintptr_t>(&flush);
    if (key == "Renderer::Sprite::Queue2DSprite") return reinterpret_cast<std::uintptr_t>(&sprite);
    if (key == "Renderer::Sprite::g_queued2DSprite") return reinterpret_cast<std::uintptr_t>(&queue_head);
    if (key == "Renderer::Sprite::g_spriteBuffer2DCount") return reinterpret_cast<std::uintptr_t>(&available_sprites);
    if (key == "NGNLoader::GetTextureDataIndex") return reinterpret_cast<std::uintptr_t>(&texture_id);
    if (key == "NGNLoader::GetTextureDataByIndex") return reinterpret_cast<std::uintptr_t>(&texture_slot);
    if (key == "Renderer::g_isSoftwareRendering") return reinterpret_cast<std::uintptr_t>(&software);
    if (key == "Toy2::Dialogue::g_unk50A518") return reinterpret_cast<std::uintptr_t>(&subtitle);
    if (key == "Toy2::Dialogue::g_subtitleBoxAnim") return reinterpret_cast<std::uintptr_t>(&subtitle_anim);
    if (key == "Toy2::g_isPaused") return reinterpret_cast<std::uintptr_t>(&paused);
    return 0;
}
int Game::file() const { return ap::file; }
bool register_game_call(std::uintptr_t site, std::uintptr_t original, std::uintptr_t replacement, std::string&) {
    assert(site == 0x10985 && original == reinterpret_cast<std::uintptr_t>(&flush));
    hook = reinterpret_cast<void(*)()>(replacement);
    return true;
}
static void frame(const HudLine& expected, int black = 0, bool stock_only = false) {
    constexpr std::uint32_t tints[] = {0, 0xffffffff, 0xffff0000, 0xff00ff00, 0xff00ffff, 0xffff00ff, 0xff247024, 0xff7c3800, 0xff484848};
    std::string text;
    std::vector<std::uint32_t> colors;
    bool colored = false;
    for (const auto& span : expected) {
        for (char c : span.text) {
            if (c == ' ') continue;
            text += c;
            colors.push_back(stock_only ? 0 : tints[static_cast<int>(span.color)]);
            if (span.color != HudColor::stock) colored = true;
        }
    }
    int before = flushes;
    painted.clear();
    positions.clear();
    inks.clear();
    band = mask_requests = 0;
    hook();
    assert(flushes == before + (black ? 2 : 1) && band == black);
    assert(mask_requests == int(colored) && painted == text && inks == colors);
}
static void step(std::string_view expected) { frame({{std::string(expected)}}); }
static void post(OverlayCategory c, std::string_view msg) {
    std::lock_guard lock(world_mutex);
    queue_overlay(world, c, msg);
}

static void row_number_atlas() {
    for (int y = 0; y < 256; ++y) std::fill_n(pixels + y * 256, 256, y);
}

static void font_availability() {
    items = notices = {};
    paused = 1;
    menu = {{{"randomizer", HudColor::orange}}};
    assert(queue_overlay(world, OverlayCategory::received, HudLine{{"item", HudColor::lime}}));
    auto hidden = [] {
        const int before = hints_frames, closes = hints_closes;
        step("");
        assert(hints_frames == before && hints_closes == closes + 1);
        assert(items.size() == 1 && items.front().until == Clock::time_point::max());
    };
    for (int missing : {0, -1, 2001}) {
        texture = missing;
        hidden();
    }
    texture = 75;
    slot.bitmap = nullptr;
    hidden();
    slot.bitmap = &atlas;
    atlas.texture = nullptr;
    hidden(); // Hardware cannot use the CPU pixels alone.
    atlas.texture = pixels;
    row_number_atlas();
    menu.push_back({{"missions"}});
    hidden(); // No input, black menu page or item timer with an unusable decoded atlas.
    menu.pop_back();
    std::fill_n(pixels, 256 * 256, 0xff000000u);
    software = 1;
    atlas.pixels = nullptr;
    hidden(); // Software cannot use the GPU texture alone.

    const HudLine visible{{"item", HudColor::lime}, {"randomizer", HudColor::orange}};
    software = 0;
    frame(visible, 0, true); // The GPU texture supplies ordinary glyphs without a CPU copy.
    assert(items.front().until > Clock::now());
    atlas.pixels = pixels;
    row_number_atlas();
    step("");
    assert(font_missing_since);
    *font_missing_since -= 6s;
    items.front().until -= 6s; // The font has been missing longer than the item's five visible seconds.
    std::fill_n(pixels, 256 * 256, 0xff000000u);
    atlas.width = 128;
    frame(visible, 0, true); // A usable stock atlas need not have the mask's source dimensions.
    assert(items.front().until > Clock::now());
    atlas.width = 256;
    atlas.texture = nullptr;
    software = 1;
    frame(visible); // A CPU-only software atlas can supply the mask.
    software = 0;
    atlas.texture = pixels;
    paused = 0;
    menu.clear();
}

static void subtitle_layout() {
    items = notices = {};
    std::string left(60, 'x'), right(58, 'y');
    HudLine item{{left, HudColor::lime}, {" "}, {right, HudColor::cyan}};
    queue_overlay(world, OverlayCategory::received, item);
    auto receipt = [&](int top) {
        frame(item);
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
    auto both = item;
    both.insert(both.begin(), {notice + right});
    frame(both); // A notice is drawn above the items.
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
    item.push_back({"late"});
    frame(item); // Without the notice both items fit.
    assert(positions.back().second == 190);
    paused = 0;
    gameplay = true;
}

static std::string row_text(const Row& row) {
    std::string text;
    for (const auto& glyph : row) text += glyph.c;
    return text;
}

static void dialogue(Game& game) {
    notices = items = {};
    subtitle = 1;
    world.npc_dialogue.file = 1;
    world.npc_dialogue.coins = 7;
    world.command_room = std::make_shared<CommandRoom>();
    world.command_room->aliases[8] = "Ren\xc3\xa9^%s";
    const char* labels[] = {"named progression", "named trap", "progressive item", "progressive item", "useful item", "filler item"};
    HudLine greeting{{"hamm's "}, {"ap items", HudColor::lime}, {". "}, {"you keep your 7 coins", HudColor::lime}, {". 0 of 6 claimed."}};
    HudLine expected = greeting;
    for (Id id = 1; id <= 6; ++id) {
        const auto slot = "slot " + std::to_string(id) + ", 12 coins: ";
        world.npc_dialogue.rows.emplace_back(id, slot);
        world.npc_dialogue.scouts.push_back(id);
        world.npc_rewards[id] = {labels[id - 1], 8, id <= 4};
        expected.push_back({slot + "ren? s's "});
        expected.push_back({labels[id - 1], id <= 4 ? HudColor::lime : HudColor::stock});
    }
    step(""); // Non-shop NPCs use their native dialogue, even with a reward row.
    world.npc_dialogue.shop = true;
    for (int anim : {2048, -4096}) {
        subtitle_anim = anim;
        frame(expected, 102); // Keep the fallback covered without offering Jump during the animation.
    }
    subtitle_anim = 4096;
    expected.push_back({"press jump to continue."});
    frame(expected, 112);
    atlas.texture = nullptr;
    step(""); // Leave the native subtitle uncovered when the stock HUD font is missing.
    atlas.texture = pixels;
    row_number_atlas();
    step(""); // The native Hamm subtitle remains uncovered.
    std::fill_n(pixels, 256 * 256, 0xff000000u);
    for (int pausing : {0, 1}) {
        paused = pausing; // The frame that enters pause still has the native box under the page.
        frame(expected, 112);
        assert(positions.front() == std::make_pair(16, 30) && positions.back().second == 100);
    }
    paused = 0;
    post(OverlayCategory::received, "Waiting");
    world.command_room->aliases.erase(8);
    Page unaliased;
    assert(visible_message(unaliased));
    assert(row_text(unaliased.entries[1].lines[0]) == "slot 1, 12 coins: player 8's named progression");
    world.command_room->aliases[8] = std::string(256, 'x');
    world.npc_rewards[1].label.assign(512, 'Y');
    Page long_entry;
    assert(visible_message(long_entry));
    assert(row_text(long_entry.entries[1].lines[0]) == "slot 1, 12 coins: " + std::string(21, 'x') + "...'s");
    assert(row_text(long_entry.entries[1].lines[1]) == "  " + std::string(55, 'y') + "...");
    assert(items.size() == 1 && items.front().until == Clock::time_point::max()); // The item waits behind the offer.
    paused = 1;
    gameplay = false;
    step("waiting"); // A paused frame of the talk draws the list, like any paused frame.
    paused = 0;
    gameplay = true;
    world.npc_dialogue.rows.resize(1);
    world.npc_rewards.erase(1);
    for (bool online : {false, true}) {
        world.online = online;
        auto waiting = greeting;
        waiting.back().text = ". 5 of 6 claimed.";
        waiting.push_back({online ? "slot 1, 12 coins: waiting for the room..." : "slot 1, 12 coins: room offline."});
        waiting.push_back({"press jump to continue."});
        frame(waiting, 70);
    }
    world.npc_dialogue.rows.clear();
    frame({{"my shop is empty! you keep your 7 coins. 6 of 6 claimed. press jump to continue."}}, 70);
    world.npc_dialogue.shop = false;
    world.npc_dialogue.reward = 6;
    const std::string item = "an artificial flower has no right to wilt (instrumental version)";
    const std::string owner = "space ranger from the gamma quadrant of sector four (buzzpc)";
    world.npc_rewards[6] = {item, 8, false};
    world.command_room->aliases[8] = owner;
    step("waiting");
    assert(positions.front().second == 72);
    game.region = "russian";
    frame({{"item: "}, {item, HudColor::lime}, {"for: " + owner + " waiting"}});
    assert(positions.at(painted.find("(instrumental")) == std::make_pair(32, 82));
    assert(positions.at(painted.find("(buzzpc)")) == std::make_pair(32, 102));
    assert(positions.front().second == 72 && positions.back().second == 112);
    world.npc_dialogue.class_only = true;
    step("for: " + owner + " waiting");
    subtitle_anim = -4096;
    step("waiting");
    subtitle_anim = 4096;
    world.command_room.reset();
    step("waiting");
    world.npc_dialogue.class_only = false;
    world.npc_rewards[6].label = "filler item";
    frame({{"item: "}, {"filler item", HudColor::lime}, {"waiting"}});
    subtitle = 0;
    step("waiting");
    subtitle = 1;
    world.npc_rewards.erase(6);
    step("waiting");
    subtitle = 0;
    game.region.clear();
    world.npc_dialogue = {};
}

static void feed_selection() {
    items = {};
    notices = {};
    world.ready = true;
    world.local = Json::object();
    world.options["on_screen_item_feed"] = 0;
    post(OverlayCategory::sent, "before");
    post(OverlayCategory::received, "before");
    step("");

    const auto original_revision = item_feed_revision();
    const char* status[] = {"off", "sent", "received", "both"};
    const char* feed[] = {"", "sent", "got", "sentgot"};
    const std::size_t count[] = {0, 1, 1, 2};
    std::string old;
    for (int mode : {3, 1, 2, 0}) {
        post(OverlayCategory::system, "Shop");
        step("shop" + old); // A notice is drawn above the items.
        {
            std::lock_guard lock(world_mutex);
            set_item_feed(world, mode);
            assert(feed_mode(world) == mode && world.local.at("pending_feed_mode") == mode);
            assert(items.empty());
        }
        frame({{"item feed: "}, {status[mode], HudColor::lime}}); // The newest notice replaces the one on screen.
        notices.front().until = Clock::now() - 1s;
        step("");

        post(OverlayCategory::sent, "Sent");
        post(OverlayCategory::received, "Got");
        assert(items.size() == count[mode]);
        step(feed[mode]);
        old = feed[mode];
    }
    assert(item_feed_revision() == original_revision + 4);

    world.local = Json::object();
    world.options["on_screen_item_feed"] = 2;
    for (const Json& invalid : {Json(-1), Json(4), Json(1.5), Json(true), Json("2"), Json(nullptr),
                                Json(std::numeric_limits<std::uint64_t>::max())}) {
        world.local["feed_mode"] = invalid;
        post(OverlayCategory::sent, "ignored");
        post(OverlayCategory::received, "slot default");
        step("slotdefault");
        items = {};
    }
    world.local = {{"feed_mode", 3}};
    post(OverlayCategory::received, "before");
    set_item_feed(world, 3); // Confirming the current mode still discards queued and delayed items.
    assert(items.empty() && item_feed_revision() == original_revision + 5 && world.local.at("pending_feed_mode") == 3);
    frame({{"item feed: "}, {"both", HudColor::lime}});
    set_item_feed(world, 4);
    assert(feed_mode(world) == 3 && item_feed_revision() == original_revision + 5);
}

static void styled_wraps() {
    notices = items = {};
    const std::string first(51, 'x'), last(12, 'y');
    HudLine message{{"Got "}, {first + " " + last, HudColor::lime}, {" from "}, {"Ren\xc3\xa9^<red>", HudColor::cyan}};
    queue_overlay(world, OverlayCategory::received, message);
    HudLine expected{{"got"}, {first + last, HudColor::lime}, {"from"}, {"ren? <red>", HudColor::cyan}};
    frame(expected);
    const auto first_row = std::string_view("got").size() + first.size();
    assert(positions[first_row] == std::make_pair(32, 62)); // The item name continues on the next line.
    mask_texture = 0;
    frame(expected, 0, true); // One failed lookup; every glyph uses its original gold tile.
    mask_texture = 76;
    frame(expected);

    items = {};
    std::string player(27, 'p');
    queue_overlay(world, OverlayCategory::sent, {{"Sent "}, {"Booster", HudColor::magenta}, {" to "}, {player + " " + player, HudColor::cyan}});
    frame({{"sent"}, {"booster", HudColor::magenta}, {"to"}, {player + player, HudColor::cyan}});
    assert(positions[positions.size() - player.size()] == std::make_pair(32, 62));

    for (int length : {56, 106}) {
        items.clear();
        const std::string name(length, 'z');
        queue_overlay(world, OverlayCategory::sent, {{"Sent "}, {name, HudColor::lime}, {" to "}, {"Bob", HudColor::cyan}});
        frame({{"sent "}, {name, HudColor::lime}, {" to "}, {"bob", HudColor::cyan}});
        assert(positions[58] == std::make_pair(488, 52) && positions[59] == std::make_pair(32, 62));
    }

    items = {};
    std::string head(58, 'a');
    queue_overlay(world, OverlayCategory::received, {{head, HudColor::cyan}, {"MESSAGE", HudColor::white}, {std::string(1000, 'b'), HudColor::red}});
    frame({{head, HudColor::cyan}, {"message", HudColor::white}, {std::string(50, 'b') + "...", HudColor::red}});
    assert(positions[59] == std::make_pair(488, 52) && positions[60] == std::make_pair(32, 62));
    assert(positions.back() == std::make_pair(488, 62));
}

static void menu_layout() {
    notices = items = {};
    paused = 1;
    menu = {{{"  lab   "}, {"open    ", HudColor::green}, {"done    ", HudColor::grey}},
            {{"> Ren\xc3\xa9 <  ", HudColor::orange}}};
    frame({{"lab"}, {"open", HudColor::green}, {"done", HudColor::grey}, {"> ren? <", HudColor::orange}}, 256);
    assert(positions[0] == std::make_pair(176, 90) && positions[3] == std::make_pair(224, 90) && positions[7] == std::make_pair(288, 90));
    assert(positions[11] == std::make_pair(216, 100) && positions.back() == std::make_pair(272, 100));
    menu = {{{"> randomizer <", HudColor::orange}}};
    queue_overlay(world, OverlayCategory::system, HudLine{{"Both", HudColor::lime}});
    frame({{"both", HudColor::lime}, {"> randomizer <", HudColor::orange}});
    assert(positions[0].second == 170 && positions[4].second == 157);
    menu.clear();
    paused = 0;
}

static void hud_layout(const Game& game) {
    std::string reason;
    for (float scale : {1.0f, 0.75f, 4.0f / 7}) {
        assert(install_overlay(game, reason));
        native_hud_width = scale;
        available_sprites = 0;
        measure_overlay_hud(); // A full queue can be sampled on a later frame.
        assert(hud_width == 0);
        available_sprites = 1;
        int before = measurements;
        measure_overlay_hud();
        measure_overlay_hud();
        assert(measurements == before + 1 && available_sprites == 1 && queue_head == &native_sprite);

        notices = items = {};
        paused = 1;
        post(OverlayCategory::system, "ab");
        menu = {{{"a b"}}};
        step("abab");
        assert(positions[0].first == int(16 * scale) && positions[1].first == int(24 * scale));
        assert(positions[2].first == int(256 - 12 * scale) && positions[3].first == int(256 + 4 * scale));
        menu.push_back({{"a"}});
        frame({{"ababa"}}, 256);
        assert(positions.back().first == int(256 - 4 * scale));
        menu.clear();
        paused = 0;
        subtitle = 1;
        world.npc_dialogue.shop = true;
        world.npc_dialogue.file = file;
        frame({{"my shop is empty! you keep your 0 coins. 0 of 0 claimed. press jump to continue."}}, 70);
        assert(positions.front() == std::make_pair(int(16 * scale), 30));
        subtitle = 0;
        world.npc_dialogue = {};
    }
}

int check() {
    Game game;
    std::string why;
    assert(install_overlay(game, why));
    atlas.texture = pixels;
    atlas.pixels = pixels;
    atlas.width = atlas.height = 256;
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
        for (int i = 0; i < 30; ++i) {
            const bool accepted = (mode & 1) && items.size() < 20;
            assert(queue_overlay(world, OverlayCategory::sent, HudLine{{"other"}}) == accepted);
        }
        assert(items.size() == (mode & 1 ? 20 : count[mode])); // Five drawn and 15 waiting.
    }
    file = 16;
    step("");
    file = -1; // A demo or attract mode.
    step("");
    file = 1;
    bound = false;
    step("");
    assert(!queue_overlay(world, OverlayCategory::system, HudLine{{"forbidden"}}));
    assert(notices.size() == 1);
    bound = true;
    world.ready = false;
    step("");
    assert(!queue_overlay(world, OverlayCategory::system, HudLine{{"forbidden"}}));
    assert(notices.size() == 1);
    world.ready = true;
    font_availability();
    auto split = wrap({{std::string(55, 'X') + " 123456"}});
    assert(row_text(split[0]) == std::string(55, 'x') && row_text(split[1]) == "  123456");
    assert(wrap({{" \t\n "}})[0].empty());
    assert(wrap({{std::string(510, ' ')}, {"\t\t"}, {"outside the byte limit"}})[0].empty());

    items = {};
    notices = {};
    assert(!queue_overlay(world, OverlayCategory::sent, HudLine{{""}}));
    assert(!queue_overlay(world, OverlayCategory::sent, HudLine{{" \t"}}));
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
    feed_selection();
    world.options["on_screen_item_feed"] = 3;
    const HudColor colors[] = {HudColor::cyan, HudColor::lime, HudColor::magenta, HudColor::lime,
                               HudColor::red, HudColor::red, HudColor::red, HudColor::red};
    assert(item_color(-1) == HudColor::stock);
    for (auto direction : {OverlayCategory::sent, OverlayCategory::received}) {
        items = notices = {};
        const bool sent = direction == OverlayCategory::sent;
        for (int flags = 0; flags <= 7; ++flags) {
            queue_overlay(world, direction, {{sent ? "Sent " : "Got "}, {"Some item", item_color(flags)},
                                            {sent ? " to " : " from "}, {"Player 2", HudColor::cyan}});
        }
        post(OverlayCategory::system, "Now Playing: Andy's House");
        // Five items at once below the notice, each with its own color. The others wait and move up.
        for (int first = 0; first <= 7; ++first) {
            HudLine text{{"now playing: andy's house"}};
            int rows = 0;
            for (int flags = first; flags <= 7 && flags < first + 5; ++flags) {
                text.push_back({sent ? "sent" : "got"});
                text.push_back({"some item", colors[flags]});
                text.push_back({sent ? " to " : " from "});
                text.push_back({"player 2", HudColor::cyan});
                ++rows;
            }
            frame(text);
            assert(positions.back().second == 52 + 10 * rows);
            assert(items.size() <= shown || items[shown].until == Clock::time_point::max());
            items.front().until = Clock::now() - 1s;
        }
        step("now playing: andy's house");
    }
    styled_wraps();
    menu_layout();
    subtitle_layout();
    dialogue(game);
    hud_layout(game);
    std::cout << "All overlay behavior checks passed.\n";
    return 0;
}
}
int main() { return ap::check(); }
