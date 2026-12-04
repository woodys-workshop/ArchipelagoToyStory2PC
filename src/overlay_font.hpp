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

// Game thread. Resolve against the current level; native texture slots are reused on unload.
inline int overlay_font(const Game& game) {
    static const auto index = reinterpret_cast<int (*)(int)>(game.address("NGNLoader::GetTextureDataIndex"));
    const int texture = index(31);
    const auto* slot = hud_font::TextureSlot::get(game, texture);
    return slot && slot->bitmap && slot->bitmap->drawable(game) ? texture : 0;
}
}
