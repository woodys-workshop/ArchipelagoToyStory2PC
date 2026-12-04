#include "overlay_font.hpp"

#include <windows.h>
#include <cstring>

namespace ap {
namespace {
constexpr char mask_name[] = "ToyStory2AP_HUD";

using hud_font::BitmapNode;
using hud_font::TextureSlot;
static_assert(offsetof(BitmapNode, pixels) == 0x84 && offsetof(BitmapNode, name) == 0xac);
static_assert(offsetof(TextureSlot, bitmap) == 0x10);

int create_mask(const Game& game, const std::uint32_t* pixels) {
    const auto create = reinterpret_cast<int (__cdecl*)(HBITMAP, const char*, int)>(game.address("Nu3D::CreateTextureResource"));
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = info.bmiHeader.biHeight = 64;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) return 0;
    for (int y = 0; y < 64; ++y) {
        // The loaded texture and the DIB both store their bottom row first.
        const auto* source = pixels + (255 - (64 + y)) * 256 + 128;
        auto* row = static_cast<RGBTRIPLE*>(bits) + (63 - y) * 64;
        for (int x = 0; x < 64; ++x) {
            const auto shade = static_cast<BYTE>(source[x] >> 16);
            row[x] = (source[x] >> 24) ? RGBTRIPLE{shade, shade, shade} : RGBTRIPLE{0, 255, 0};
        }
    }
    const int index = create(bitmap, mask_name, 8); // Native green color key.
    DeleteObject(bitmap);
    return index;
}
}

int overlay_mask_texture(const Game& game, const std::uint32_t* pixels) {
    if (!pixels) return 0;
    static TextureSlot* mask = nullptr;
    static const std::uint32_t* source_pixels = nullptr;
    static ULONGLONG retry_after = 0;
    // The slot pool is permanent; level cleanup clears its bitmap and can reuse the same slot for other art.
    const bool ours = mask && mask->bitmap && std::memcmp(mask->bitmap->name, mask_name, sizeof(mask_name)) == 0;
    if (ours && pixels == source_pixels && mask->bitmap->drawable(game)) return mask->index;
    const auto now = GetTickCount64();
    if (pixels == source_pixels && now < retry_after) return 0;
    if (ours) {
        const auto release = reinterpret_cast<TextureSlot* (__cdecl*)(TextureSlot*)>(game.address("NGNLoader::ReleaseTextureData"));
        release(mask);
    }
    source_pixels = pixels;
    const int index = create_mask(game, source_pixels);
    mask = TextureSlot::get(game, index);
    if (mask && mask->bitmap && mask->bitmap->drawable(game)) {
        retry_after = 0;
        return index;
    }
    retry_after = now + 1000; // Creation can leave a named slot without a usable texture.
    return 0;
}
}
