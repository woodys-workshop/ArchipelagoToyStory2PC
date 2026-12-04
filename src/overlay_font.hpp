#pragma once

#include "api.hpp"
#include <cstddef>
#include <utility>

namespace ap {
namespace hud_font {
inline bool software_renderer(const Game& game) {
    static const int& software = game.at<int>("Renderer::g_isSoftwareRendering");
    return software != 0;
}

struct BitmapNode {
    void* surface;
    void* texture;
    std::byte surface_desc[0x7c];
    const std::uint32_t* pixels;
    int width, height;
    std::byte bitmap_and_slot[0x1c];
    char name[80];

    bool drawable(bool software) const {
        return software ? pixels != nullptr : texture != nullptr;
    }
};
struct TextureSlot {
    std::byte links_and_flags[0xc];
    int index;
    const BitmapNode* bitmap;

    static TextureSlot* get(const Game& game, int index) {
        if (index < 1 || index > 2000) return nullptr;
        static const auto lookup = reinterpret_cast<TextureSlot* (*)(unsigned)>(game.address("NGNLoader::GetTextureDataByIndex"));
        return lookup(index);
    }
};

inline bool supported_mask_size(int width, int height, bool software) {
    const int limit = software ? 256 : 16384; // ToyStory2Fix raises only the hardware limit.
    return width == height && width >= 256 && width <= limit && (width & (width - 1)) == 0;
}

inline bool valid_pixel(std::uint32_t pixel) {
    // Texture 31's native decoder produces opaque RGB or zero for the green key.
    return pixel == 0 || (pixel >> 24) == 255;
}

inline bool row_number_crop(const std::uint32_t* block, int side) {
    const int size = side / 4;
    for (int y = 0; y < size; ++y, block += side) {
        const auto row = static_cast<std::uint32_t>(side / 2 + y);
        for (int x = 0; x < size; ++x) {
            if (block[x] != row) return false;
        }
    }
    return true;
}
}

struct OverlayFont {
    int texture; // Zero if the stock texture is unavailable or its glyphs decoded to row numbers.
    const std::uint32_t* mask_pixels;
    int atlas_side; // Width and stride of the decoded mask source, in pixels.

    bool operator==(const OverlayFont& other) const {
        return texture == other.texture && mask_pixels == other.mask_pixels && atlas_side == other.atlas_side;
    }
};

// Game thread. Resolve against the current level; native texture slots are reused on unload.
inline OverlayFont overlay_font(const Game& game) {
    static OverlayFont rejected{};
    const auto previous = std::exchange(rejected, {}); // Forget prior pixels when the native slot unloads.
    static const auto index = reinterpret_cast<int (*)(int)>(game.address("NGNLoader::GetTextureDataIndex"));
    const int texture = index(31);
    const auto* slot = hud_font::TextureSlot::get(game, texture);
    if (!slot || !slot->bitmap) return {};
    const auto& source = *slot->bitmap;
    const bool software = hud_font::software_renderer(game);
    if (!source.drawable(software)) return {};
    const int side = source.width;
    if (!source.pixels || !hud_font::supported_mask_size(side, source.height, software))
        return {texture, nullptr, 0};
    const OverlayFont font{texture, source.pixels, side};
    const auto origin = static_cast<std::uint32_t>(side / 2);
    const auto* crop = source.pixels + origin * side + origin;
    if (hud_font::valid_pixel(*crop)) return font;

    // Unsupported BMP depths fill each decoded row with its row number, including the glyphs.
    const int last = side / 4 - 1;
    if (*crop == origin && crop[last * side + last] == origin + last &&
        (font == previous || hud_font::row_number_crop(crop, side))) {
        rejected = font;
        return {};
    }
    return {texture, nullptr, 0};
}

// Game thread. Returns zero when colored glyphs must use the stock atlas.
int overlay_mask_texture(const Game& game, const OverlayFont& font);
}
