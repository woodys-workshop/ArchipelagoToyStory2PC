#include "overlay.hpp"
#include "api.hpp"
#include "commands.hpp"
#include "hints.hpp"
#include "hooks.hpp"
#include "overlay_font.hpp"
#include "save_binding.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <deque>
#include <optional>

namespace ap {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// The HUD font advances 8 units on a 512-wide screen. Leave 16 units on each side.
constexpr std::size_t columns = 60;
constexpr std::string_view glyphs = "abcdefghijklmnopqrstuvwxyz0123456789.,:;?!/\\<>()'-";
struct Glyph { char c; HudColor color; };
using Row = std::vector<Glyph>;
using Message = std::array<Row, 2>;

struct Notice {
    Message lines;
    Clock::time_point until = Clock::time_point::max(); // Set when the entry is first drawn.
};

constexpr std::size_t shown = 5, limit = 20; // Items drawn at once, and items kept including those that wait.
std::deque<Notice> items, notices; // Protected by world_mutex. notices holds at most the latest button notice.
std::optional<Clock::time_point> font_missing_since;
std::uint64_t feed_revision = 0;
const Game* native_game;
void (__cdecl *flush_sprites)();
struct UV { float u, v; };
void (__cdecl *queue_sprite)(float, float, float, float, const UV*, const UV*, int, std::uint32_t, int);
struct QueuedSprite { std::byte fields[0x40]; float width; };
float hud_width = 0; // Fraction of the render width occupied by a full-width HUD sprite.

char hud_character(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    if (glyphs.find(static_cast<char>(c)) != std::string_view::npos) return static_cast<char>(c);
    if (c >= 0x80) return '?';
    return ' ';
}

Row hud_row(const HudLine& text, bool padded) {
    Row row;
    const auto width = padded ? columns : 2 * columns + 2; // Two lines, their separator and one character of overflow.
    row.reserve(width);
    std::size_t bytes_left = 512;
    for (const auto& span : text) {
        if (!bytes_left || row.size() == width) break;
        auto bytes = std::string_view(span.text).substr(0, bytes_left);
        bytes_left -= bytes.size();
        for (unsigned char byte : bytes) {
            if ((byte & 0xc0) == 0x80) continue; // One placeholder per non-ASCII UTF-8 character.
            char c = hud_character(byte);
            if (!padded && c == ' ' && (row.empty() || row.back().c == ' ')) continue;
            row.push_back({c, span.color});
            if (row.size() == width) break;
        }
    }
    if (!padded && !row.empty() && row.back().c == ' ') row.pop_back();
    return row;
}

Message wrap(const HudLine& text) {
    auto row = hud_row(text, false);
    if (row.size() <= columns) return {std::move(row), Row{}};

    constexpr std::size_t indent = 2, second_width = columns - indent;
    auto split = columns;
    while (split && row[split].c != ' ') --split;
    // Split a word if an early space would truncate text that fits across both rows.
    if (!split || (row.size() > split + 1 + second_width && row.size() <= columns + second_width)) split = columns;
    const auto start = row[split].c == ' ' ? split + 1 : split;
    Row continuation(indent, {' ', HudColor::stock});
    continuation.insert(continuation.end(), row.begin() + start, row.end());
    if (continuation.size() > columns) {
        const Glyph dot{'.', continuation[columns - 3].color};
        continuation.resize(columns - 3);
        continuation.insert(continuation.end(), 3, dot);
    }
    row.resize(split);
    return {std::move(row), std::move(continuation)};
}

struct Page {
    std::vector<Notice> entries; // A notice and items, or Hamm's shop and its Jump line.
    bool shop = false;
    int message_y = 52;
};

void show_shop(Page& page, const World& state) {
    const auto& talk = state.npc_dialogue;
    page.shop = true;
    page.message_y = 30;
    const auto emphasis = talk.rows.empty() ? HudColor::stock : HudColor::lime;
    HudLine greeting;
    if (talk.rows.empty()) greeting = {{"My shop is empty! "}};
    else greeting = {{"Hamm's "}, {"AP items", emphasis}, {". "}};
    greeting.push_back({"You keep your " + std::to_string(talk.coins) + " coins", emphasis});
    const auto claimed = talk.scouts.size() - talk.rows.size();
    greeting.push_back({". " + std::to_string(claimed) + " of " + std::to_string(talk.scouts.size()) + " claimed."});
    page.entries.push_back({wrap(greeting)});
    for (const auto& [id, prefix] : talk.rows) {
        HudLine line{{prefix}};
        auto found = state.npc_rewards.find(id);
        if (found == state.npc_rewards.end()) line.push_back({state.online ? "Waiting for the room..." : "Room offline."});
        else {
            const auto& reward = found->second;
            std::string who = "Player " + std::to_string(reward.player);
            const auto& aliases = state.command_room->aliases;
            if (auto it = aliases.find(reward.player); it != aliases.end()) who = it->second;
            if (who.size() > 24) who = who.substr(0, 21) + "...";
            line.push_back({who + "'s "});
            line.push_back({reward.label, reward.progressive ? HudColor::lime : HudColor::stock});
        }
        page.entries.push_back({wrap(line)});
    }
    if (native_game->at<int>("Toy2::Dialogue::g_subtitleBoxAnim") == 4096)
        page.entries.push_back({wrap({{"Press Jump to continue."}})}); // The band covers the native prompt.
}

// The Russian native box uses Cyrillic; the HUD has the Latin item and player names.
void show_russian_reward(Page& page, const World& state) {
    const auto& talk = state.npc_dialogue;
    const auto reward = state.npc_rewards.find(talk.reward);
    if (reward == state.npc_rewards.end()) return;
    if (!talk.class_only) page.entries.push_back({wrap({{"Item: "}, {reward->second.label, HudColor::lime}})});
    if (state.command_room) {
        const auto alias = state.command_room->aliases.find(reward->second.player);
        if (alias != state.command_room->aliases.end()) page.entries.push_back({wrap({{"For: "}, {alias->second}})});
    }
}

bool visible_message(Page& page) {
    if (!save_binding_ready()) return false;
    std::lock_guard lock(world_mutex); // A frame without the offer page would show the native box.
    const auto& talk = world.npc_dialogue;
    if (!world.ready || (!talk.shop && !talk.reward && notices.empty() && items.empty())) return false;
    const int file = native_game->file();
    if (file < 1 || file > 15) return false;
    const bool subtitle_open = native_game->at<int>("Toy2::Dialogue::g_unk50A518") != 0;
    // MainLoop queues the box before accepting Pause. PauseLoop keeps the dialogue open without drawing it.
    const bool subtitle_visible = subtitle_open && in_gameplay_frame();
    const bool paused = native_game->at<std::int16_t>("Toy2::g_isPaused") != 0;
    if (talk.shop && talk.file == file && subtitle_visible) {
        show_shop(page, world);
        return true;
    }
    if (subtitle_visible && paused) return false;
    if (paused) page.message_y = 170; // Below the pause panels and the Randomizer row.
    else if (subtitle_visible) page.message_y = 72; // The tallest native subtitle box ends at y=68.
    const auto now = Clock::now();
    int bottom = page.message_y;
    if (subtitle_visible && talk.file == file && talk.reward && native_game->region == "russian" &&
        native_game->at<int>("Toy2::Dialogue::g_subtitleBoxAnim") == 4096) {
        show_russian_reward(page, world);
        for (const auto& entry : page.entries) bottom += entry.lines[1].empty() ? 10 : 20;
    }
    for (auto* queue : {&notices, &items}) {
        while (!queue->empty() && now >= queue->front().until) queue->pop_front();
        for (std::size_t i = 0; i < queue->size() && i < shown; ++i) {
            auto& entry = (*queue)[i];
            bottom += entry.lines[1].empty() ? 10 : 20;
            if (bottom > 200) break; // The lower HUD starts there. The rest waits and starts its time when first drawn.
            if (entry.until == Clock::time_point::max()) entry.until = now + 5s;
            page.entries.push_back(entry);
        }
    }
    return !page.entries.empty();
}

std::uint32_t tint(HudColor color) {
    switch (color) {
    case HudColor::red: return 0xffff0000;
    case HudColor::lime: return 0xff00ff00;
    case HudColor::cyan: return 0xff00ffff;
    case HudColor::magenta: return 0xffff00ff;
    // At the default gamma the renderer doubles each vertex color channel.
    case HudColor::green: return 0xff247024;
    case HudColor::orange: return 0xff7c3800;
    case HudColor::grey: return 0xff484848;
    default: return 0xffffffff;
    }
}

void draw_line(const Row& line, float anchor, int x, int y, const OverlayFont& font, int& mask) {
    const float unit = (hud_width > 0 ? hud_width : 1.0f) / 512;
    for (const auto& glyph : line) {
        auto tile = glyphs.find(glyph.c);
        if (tile != glyphs.npos) {
            if (glyph.color != HudColor::stock && mask < 0) mask = overlay_mask_texture(*native_game, font);
            const bool colored = glyph.color != HudColor::stock && mask > 0;
            // UVs use the stock atlas's 256x256 coordinates or the mask's logical 64x64 alphabet block.
            int u = (colored ? 0 : 128) + 8 * static_cast<int>(tile % 8);
            int v = (colored ? 0 : 64) + 8 * static_cast<int>(tile / 8);
            float size = colored ? 64.0f : 256.0f;
            UV first{u / size, v / size}, last{(u + 8) / size, (v + 8) / size};
            queue_sprite(anchor + x * unit, y / 256.0f, 8 * unit, 8 / 256.0f, &first, &last,
                         colored ? mask : font.texture, colored ? tint(glyph.color) : 0xffffffff, 0xc40);
        }
        x += 8;
    }
}

void __cdecl draw_and_flush() {
    const auto font = overlay_font(*native_game);
    if (!font.texture) {
        if (!font_missing_since) font_missing_since = Clock::now();
        close_hints_menu();
        flush_sprites();
        return;
    }
    if (font_missing_since) {
        const auto hidden = Clock::now() - *font_missing_since;
        font_missing_since.reset();
        std::lock_guard lock(world_mutex);
        for (auto* queue : {&notices, &items}) {
            for (auto& entry : *queue) {
                if (entry.until != Clock::time_point::max()) entry.until += hidden;
            }
        }
    }
    int mask = -1; // Resolve once, on the first colored glyph of this frame.
    std::vector<HudLine> menu;
    if (native_game->at<std::int16_t>("Toy2::g_isPaused") && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        menu = hints_menu_frame(*native_game, world);
    }
    // One line is the row under the native menu, whose panels end by y=154. More are a page, on black over the native sprites.
    const bool page_open = menu.size() > 1;
    if (page_open) flush_sprites();
    int black = page_open ? 256 : 0; // The screen is black from its top edge down to this y.
    Page page;
    if (visible_message(page)) {
        int y = page.message_y;
        // The game's sprite list draws in reverse insertion order. Put the offer above its native subtitle box.
        if (page.shop) flush_sprites();
        for (const auto& entry : page.entries) {
            for (const auto& line : entry.lines) {
                if (line.empty()) continue;
                draw_line(line, 0, 16, y, font, mask);
                y += 10;
            }
        }
        if (page.shop) black = std::max(y + 2, 70); // The native box ends at y=68 on nine discs.
    }
    int y = page_open ? 100 - 5 * static_cast<int>(menu.size()) : 157;
    for (const auto& spans : menu) {
        const auto line = hud_row(spans, true);
        draw_line(line, 0.5f, -4 * static_cast<int>(line.size()), y, font, mask);
        y += 10;
    }
    UV first{0, 0}, last{1, 1};
    if (black) queue_sprite(0, 0, 1, black / 256.0f, &first, &last, 0, 0xff000000, 0xc40); // Queued last, so drawn first.
    flush_sprites();
}
}

void measure_overlay_hud() {
    if (hud_width > 0) return;
    auto& available = native_game->at<int>("Renderer::Sprite::g_spriteBuffer2DCount");
    if (available <= 0) return;
    auto& head = native_game->at<const QueuedSprite*>("Renderer::Sprite::g_queued2DSprite");
    const auto* previous = head;
    const int count = available;
    // Sample the native HUD transform and return the zero-height sprite's slot before scene rendering.
    const UV uv{};
    queue_sprite(0, 0, 1, 0, &uv, &uv, 0, 0, 0xc40);
    if (head && head != previous && available == count - 1) {
        hud_width = head->width;
        head = previous;
        available = count;
    }
}

HudColor item_color(int flags) {
    if (flags < 0) return HudColor::stock;
    if (flags & 4) return HudColor::red;
    if (flags & 1) return HudColor::lime;
    return flags == 0 ? HudColor::cyan : HudColor::magenta;
}

std::uint64_t item_feed_revision() { return feed_revision; }

int feed_mode(const World& state) {
    for (const char* key : {"pending_feed_mode", "feed_mode"}) {
        const auto found = state.local.find(key);
        if (found != state.local.end() && in_range(*found, 0, 3)) return found->get<int>();
    }
    return state.option("on_screen_item_feed");
}

void reset_item_feed() {
    ++feed_revision;
    items.clear();
}

void set_item_feed(World& state, int mode) {
    constexpr const char* names[] = {"Off", "Sent", "Received", "Both"};
    if (mode < 0 || mode > 3) return;
    state.local["pending_feed_mode"] = mode;
    state.local["pending_feed_base"] = nullptr; // This selection has not been sent.
    reset_item_feed();
    queue_overlay(state, OverlayCategory::system, {{"Item Feed: "}, {names[mode], HudColor::lime}});
}

void queue_overlay(const World& state, OverlayCategory category, std::string_view text) {
    queue_overlay(state, category, HudLine{{std::string(text.substr(0, 512))}});
}

bool queue_overlay(const World& state, OverlayCategory category, const HudLine& text) {
    if (!state.ready || !save_binding_ready()) return false;
    const bool system = category == OverlayCategory::system;
    if (!system) {
        const int direction = category == OverlayCategory::sent ? 1 : 2;
        if (!(feed_mode(state) & direction)) return false;
    }
    auto& queue = system ? notices : items;
    if (system) queue = {}; // A notice confirms the latest button press and replaces an older one.
    if (queue.size() == limit) return false;
    auto lines = wrap(text);
    if (lines[0].empty()) return false;
    queue.push_back({std::move(lines)});
    return true;
}

bool install_overlay(const Game& game, std::string& reason) {
    const auto render = game.address("Toy2::RenderGame");
    native_game = &game;
    hud_width = 0;
    flush_sprites = reinterpret_cast<decltype(flush_sprites)>(game.address("Renderer::Sprite::DrawQueuedSprite"));
    queue_sprite = reinterpret_cast<decltype(queue_sprite)>(game.address("Renderer::Sprite::Queue2DSprite"));
    return register_game_call(render + 0x985, flush_sprites, draw_and_flush, reason);
}
}
