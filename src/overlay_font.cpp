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

bool copy_mask(const OverlayFont& font, RGBTRIPLE* dest) {
    const int size = font.atlas_side / 4;
    const int origin = font.atlas_side / 2;
    for (int y = 0; y < size; ++y) {
        // Both buffers are bottom-up. The glyph block starts halfway across and halfway up.
        const auto* row = font.mask_pixels + (origin + y) * font.atlas_side + origin;
        for (int x = 0; x < size; ++x) {
            const auto pixel = row[x];
            if (!hud_font::valid_pixel(pixel)) return false;
            const auto shade = static_cast<BYTE>(pixel >> 16);
            *dest++ = pixel ? RGBTRIPLE{shade, shade, shade} : RGBTRIPLE{0, 255, 0};
        }
    }
    return true;
}

int create_mask(const Game& game, const OverlayFont& font) {
    const auto create = reinterpret_cast<int (__cdecl*)(HBITMAP, const char*, int)>(game.address("Nu3D::CreateTextureResource"));
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = info.bmiHeader.biHeight = font.atlas_side / 4;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) return 0;
    int index = 0;
    if (bits && copy_mask(font, static_cast<RGBTRIPLE*>(bits))) index = create(bitmap, mask_name, 8);
    DeleteObject(bitmap);
    return index;
}
}

int overlay_mask_texture(const Game& game, const OverlayFont& font) {
    if (!font.mask_pixels) return 0;
    static TextureSlot* mask = nullptr;
    static OverlayFont source{};
    static ULONGLONG retry_after = 0;
    const bool same_source = font == source;
    const bool software = hud_font::software_renderer(game);
    // The slot pool is permanent; level cleanup clears its bitmap and can reuse the same slot for other art.
    const bool ours = mask && mask->bitmap && std::memcmp(mask->bitmap->name, mask_name, sizeof(mask_name)) == 0;
    if (ours && same_source && mask->bitmap->drawable(software)) return mask->index;
    const auto now = GetTickCount64();
    if (same_source && now < retry_after) return 0;
    if (ours) {
        const auto release = reinterpret_cast<TextureSlot* (__cdecl*)(TextureSlot*)>(game.address("NGNLoader::ReleaseTextureData"));
        release(mask);
    }
    source = font;
    const int index = create_mask(game, font);
    mask = TextureSlot::get(game, index);
    if (mask && mask->bitmap && mask->bitmap->drawable(software)) {
        retry_after = 0;
        return index;
    }
    retry_after = now + 1000; // Creation can leave a named slot without a usable texture.
    return 0;
}
}
