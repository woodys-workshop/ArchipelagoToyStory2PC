#pragma once

#include "api.hpp"
#include <cstddef>

namespace ap {
namespace hud_font {
struct BitmapNode {
    void* surface;
    void* texture;
    std::byte surface_desc[0x7c];
    const std::uint32_t* pixels;
    int width, height;
    std::byte bitmap_and_slot[0x1c];
    char name[80];

    bool drawable(const Game& game) const {
        static const int& software = game.at<int>("Renderer::g_isSoftwareRendering");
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
}

struct OverlayFont {
    int texture; // Zero when the active renderer cannot draw the stock atlas.
    const std::uint32_t* mask_pixels; // Only a 256x256 atlas can supply the mask.
};

// Game thread. Resolve against the current level; native texture slots are reused on unload.
inline OverlayFont overlay_font(const Game& game) {
    static const auto index = reinterpret_cast<int (*)(int)>(game.address("NGNLoader::GetTextureDataIndex"));
    const int texture = index(31);
    const auto* slot = hud_font::TextureSlot::get(game, texture);
    if (!slot || !slot->bitmap || !slot->bitmap->drawable(game)) return {};
    const auto& source = *slot->bitmap;
    return {texture, source.width == 256 && source.height == 256 ? source.pixels : nullptr};
}

// Game thread. Returns zero when colored glyphs must use the stock atlas.
int overlay_mask_texture(const Game& game, const std::uint32_t* pixels);
}
