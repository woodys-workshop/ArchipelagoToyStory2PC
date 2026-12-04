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
#include <deque>

namespace ap {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// The HUD font advances 8 units on a 512-wide screen. Leave 16 units on each side.
constexpr std::size_t columns = 60;
constexpr std::string_view glyphs = "abcdefghijklmnopqrstuvwxyz0123456789.,:;?!/\\<>()'-";
using Message = std::array<std::string, 2>;

struct Notice {
    Message lines;
    std::uint32_t color = 0;
    Clock::time_point until = Clock::time_point::max(); // Set when the entry is first drawn.
};

struct ItemStyle { const char* label; std::uint32_t color; };

ItemStyle item_style(int flags) {
    if (flags & 4) return {"Trap: ", 0xffff0000};
    if (flags & 1) return {"Progression: ", 0xff00ff00};
    if (flags == 0) return {"Filler: ", 0xff00ffff};
    return {"Useful: ", 0xffff00ff};
}

constexpr std::size_t shown = 5, limit = 20; // Items drawn at once, and items kept including those that wait.
std::deque<Notice> items, notices; // Protected by world_mutex. notices holds at most the latest button notice.
std::uint64_t feed_revision = 0;
const Game* native_game;
void (__cdecl *flush_sprites)();
struct UV { float u, v; };
void (__cdecl *queue_sprite)(float, float, float, float, const UV*, const UV*, int, std::uint32_t, int);

int feed_mode(const World& state) {
    const auto found = state.local.find("feed_mode");
    if (found != state.local.end() && in_range(*found, 0, 3)) return found->get<int>();
    return state.option("on_screen_item_feed");
}

char hud_character(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    if (glyphs.find(static_cast<char>(c)) != std::string_view::npos) return static_cast<char>(c);
    if (c >= 0x80) return '?';
    return ' ';
}

Message wrap(std::string_view input) {
    std::string clean;
    for (unsigned char byte : input.substr(0, 512)) {
        if ((byte & 0xc0) == 0x80) continue; // One placeholder per non-ASCII UTF-8 character.
        char c = hud_character(byte);
        if (c == ' ' && (clean.empty() || clean.back() == ' ')) continue;
        clean += c;
        if (clean.size() == 2 * columns + 2) break; // Both lines, their separator and one character of overflow.
    }
    if (!clean.empty() && clean.back() == ' ') clean.pop_back();
    if (clean.size() <= columns) return {clean, ""};

    auto split = clean.rfind(' ', columns);
    if (split == clean.npos) split = columns;
    Message lines{clean.substr(0, split), "  " + clean.substr(clean[split] == ' ' ? split + 1 : split)};
    if (lines[1].size() > columns) lines[1] = lines[1].substr(0, columns - 3) + "...";
    return lines;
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
    std::string greeting = talk.rows.empty() ? "My shop is empty!" : "Hamm's shop.";
    const auto claimed = talk.scouts.size() - talk.rows.size();
    greeting += " You keep your " + std::to_string(talk.coins) + " coins. " + std::to_string(claimed) +
                " of " + std::to_string(talk.scouts.size()) + " claimed.";
    page.entries.push_back({wrap(greeting)});
    for (const auto& [id, prefix] : talk.rows) {
        std::string line = prefix;
        std::uint32_t color = 0;
        auto found = state.npc_rewards.find(id);
        if (found == state.npc_rewards.end()) line += state.online ? "Waiting for the room..." : "Room offline.";
        else {
            const auto& reward = found->second;
            std::string who = "Player " + std::to_string(reward.player);
            const auto& aliases = state.command_room->aliases;
            if (auto it = aliases.find(reward.player); it != aliases.end()) who = it->second;
            if (who.size() > 24) who = who.substr(0, 21) + "...";
            if (reward.progressive) color = item_style(1).color;
            line += who + "'s " + reward.label;
        }
        page.entries.push_back({wrap(line), color});
    }
    page.entries.push_back({wrap("Press Jump to continue.")}); // The band covers the native prompt.
}

bool visible_message(Page& page) {
    if (!save_binding_ready()) return false;
    std::lock_guard lock(world_mutex); // A frame without the offer page would show the native box.
    if (!world.ready || (!world.npc_dialogue.shop && notices.empty() && items.empty())) return false;
    const int file = native_game->file();
    if (file < 1 || file > 15) return false;
    const bool subtitle_open = native_game->at<int>("Toy2::Dialogue::g_unk50A518") != 0;
    // MainLoop queues the box before accepting Pause. PauseLoop keeps the dialogue open without drawing it.
    const bool subtitle_visible = subtitle_open && in_gameplay_frame();
    const bool paused = native_game->at<std::int16_t>("Toy2::g_isPaused") != 0;
    if (world.npc_dialogue.shop && world.npc_dialogue.file == file && subtitle_visible) {
        show_shop(page, world);
        return true;
    }
    if (subtitle_visible && paused) return false;
    if (paused) page.message_y = 170; // Below the pause panels and the hints row.
    else if (subtitle_visible) page.message_y = 72; // The tallest native subtitle box ends at y=68.
    const auto now = Clock::now();
    int bottom = page.message_y;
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

void draw_line(const std::string& line, int x, int y, int texture) {
    for (char c : line) {
        auto tile = glyphs.find(c);
        if (tile != glyphs.npos) {
            // Texture 31 has the same small Latin alphabet even on the Russian disc.
            int u = 128 + 8 * static_cast<int>(tile % 8);
            int v = 64 + 8 * static_cast<int>(tile / 8);
            UV first{u / 256.0f, v / 256.0f}, last{(u + 8) / 256.0f, (v + 8) / 256.0f};
            queue_sprite(x / 512.0f, y / 256.0f, 8 / 512.0f, 8 / 256.0f, &first, &last, texture, 0xffffffff, 0xc40);
        }
        x += 8;
    }
}

void __cdecl draw_and_flush() {
    const int texture = overlay_font(*native_game);
    std::vector<std::string> menu;
    if (texture && native_game->at<std::int16_t>("Toy2::g_isPaused") && save_binding_ready()) {
        std::lock_guard lock(world_mutex);
        menu = hints_menu_frame(*native_game, world);
    }
    // One line is the row under the native menu, whose panels end by y=154. More are a page, on black over the native sprites.
    const bool page_open = menu.size() > 1;
    if (page_open) flush_sprites();
    int black = page_open ? 256 : 0; // The screen is black from its top edge down to this y.
    Page page;
    if (visible_message(page)) {
        if (texture) {
            int y = page.message_y;
            // The game's sprite list draws in reverse insertion order. Put the offer above its native subtitle box.
            if (page.shop) flush_sprites();
            for (const auto& entry : page.entries) {
                if (entry.color) {
                    // The Latin glyphs are gold. An untextured sprite preserves the item's actual hue.
                    UV first{0, 0}, last{1, 1};
                    queue_sprite(8 / 512.0f, (y + 2) / 256.0f, 5 / 512.0f, 5 / 256.0f, &first, &last, 0, entry.color, 0xc40);
                }
                for (const auto& line : entry.lines) {
                    if (line.empty()) continue;
                    draw_line(line, 16, y, texture);
                    y += 10;
                }
            }
            if (page.shop) black = std::max(y + 2, 70); // The native box ends at y=68 on nine discs.
        }
    }
    int y = page_open ? 100 - 5 * static_cast<int>(menu.size()) : 157;
    for (const auto& line : menu) {
        draw_line(line, 256 - 4 * static_cast<int>(line.size()), y, texture);
        y += 10;
    }
    UV first{0, 0}, last{1, 1};
    if (black) queue_sprite(0, 0, 1, black / 256.0f, &first, &last, 0, 0xff000000, 0xc40); // Queued last, so drawn first.
    flush_sprites();
}
}

std::uint64_t item_feed_revision() { return feed_revision; }

void cycle_item_feed(World& state) {
    constexpr const char* names[] = {"Off", "Sent", "Received", "Both"};
    const int mode = (feed_mode(state) + 1) % 4;
    state.local["feed_mode"] = mode;
    ++feed_revision;
    items = {};
    queue_overlay(state, OverlayCategory::system, std::string("Item Feed: ") + names[mode]);
}

void queue_overlay(const World& state, OverlayCategory category, std::string_view text) {
    queue_overlay(state, category, text, -1);
}

void queue_overlay(const World& state, OverlayCategory category, std::string_view text, int item_flags) {
    if (!state.ready || !save_binding_ready()) return;
    const bool system = category == OverlayCategory::system;
    if (!system) {
        const int direction = category == OverlayCategory::sent ? 1 : 2;
        if (!(feed_mode(state) & direction)) return;
    }
    auto& queue = system ? notices : items;
    if (system) queue = {}; // A notice confirms the latest button press and replaces an older one.
    if (queue.size() == limit || text.empty()) return;
    const auto style = !system && item_flags >= 0 ? item_style(item_flags) : ItemStyle{"", 0};
    const auto lines = wrap(style.label + std::string(text));
    if (!lines[0].empty()) queue.push_back({lines, style.color});
}

bool install_overlay(const Game& game, std::string& reason) {
    const auto render = game.address("Toy2::RenderGame");
    native_game = &game;
    flush_sprites = reinterpret_cast<decltype(flush_sprites)>(game.address("Renderer::Sprite::DrawQueuedSprite"));
    queue_sprite = reinterpret_cast<decltype(queue_sprite)>(game.address("Renderer::Sprite::Queue2DSprite"));
    return register_game_call(render + 0x985, flush_sprites, draw_and_flush, reason);
}
}
