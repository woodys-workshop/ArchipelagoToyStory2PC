// Link with src/overlay_font.cpp and gdi32 for x86 Windows.
#include "../src/overlay_font.hpp"

#include <windows.h>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>
#include <vector>

namespace {
using namespace ap;
hud_font::BitmapNode atlas{}, mask{};
hud_font::TextureSlot stock{{}, 75, &atlas}, colored{{}, 76, nullptr};
int uploads = 0, software = 0;
bool fail_upload = false;

int texture_index(int id) { assert(id == 31); return stock.index; }
hud_font::TextureSlot* lookup(unsigned index) {
    assert(index == 75 || index == 76);
    return index == 75 ? &stock : &colored;
}

std::uint32_t glyph_pixel(int x, int y) {
    if ((x + 3 * y) % 7 == 0) return 0;
    const auto shade = static_cast<unsigned>((5 * x + 17 * y) % 256);
    return 0xff000000u | (shade << 16) | 0x57a3;
}

int upload(HBITMAP bitmap, const char* name, int flags) {
    DIBSECTION dib{};
    assert(GetObjectA(bitmap, sizeof(dib), &dib) == sizeof(dib));
    const int size = atlas.width / 4;
    assert(dib.dsBmih.biWidth == size && dib.dsBmih.biHeight == size && dib.dsBmih.biBitCount == 24);
    assert(dib.dsBm.bmWidthBytes == size * 3 && flags == 8);
    const auto* bits = static_cast<const RGBTRIPLE*>(dib.dsBm.bmBits);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const auto expected = glyph_pixel(x, y);
            const auto shade = static_cast<BYTE>(expected >> 16);
            const auto& actual = bits[(size - 1 - y) * size + x];
            assert(actual.rgbtBlue == shade && actual.rgbtRed == shade);
            assert(actual.rgbtGreen == (expected ? shade : 255));
        }
    }
    ++uploads;
    if (fail_upload) return 0;
    assert(!colored.bitmap);
    std::copy_n(name, std::strlen(name) + 1, mask.name);
    mask.texture = &mask;
    colored.bitmap = &mask;
    return colored.index;
}

hud_font::TextureSlot* release(hud_font::TextureSlot* slot) {
    assert(slot == &colored && slot->bitmap == &mask);
    slot->bitmap = nullptr;
    return nullptr;
}
}

std::uintptr_t ap::Game::address(std::string_view name) const {
    if (name == "NGNLoader::GetTextureDataIndex") return reinterpret_cast<std::uintptr_t>(&texture_index);
    if (name == "NGNLoader::GetTextureDataByIndex") return reinterpret_cast<std::uintptr_t>(&lookup);
    if (name == "Renderer::g_isSoftwareRendering") return reinterpret_cast<std::uintptr_t>(&software);
    if (name == "Nu3D::CreateTextureResource") return reinterpret_cast<std::uintptr_t>(&upload);
    assert(name == "NGNLoader::ReleaseTextureData");
    return reinterpret_cast<std::uintptr_t>(&release);
}

int main() {
    const ap::Game game;
    std::vector<std::uint32_t> pixels(1024 * 1024);
    atlas.texture = &atlas;
    atlas.pixels = pixels.data();
    for (int side : {256, 512, 1024, 2048, 4096, 8192, 16384}) {
        assert(ap::hud_font::supported_mask_size(side, side, false));
    }
    auto fallback = [&] {
        const auto font = ap::overlay_font(game);
        assert(font.texture == stock.index && !font.mask_pixels && !ap::overlay_mask_texture(game, font));
    };
    for (int side : {std::numeric_limits<int>::min(), 0, 128, 257, 768, 32768, std::numeric_limits<int>::max()}) {
        atlas.width = atlas.height = side;
        fallback();
    }
    atlas.height = 256;
    atlas.width = 512;
    fallback();
    atlas.height = 512;
    software = 1;
    fallback();
    software = 0;
    atlas.pixels = nullptr;
    fallback();
    atlas.pixels = pixels.data();

    auto unavailable = [&] {
        const auto font = ap::overlay_font(game);
        assert(!font.texture && !font.mask_pixels && !ap::overlay_mask_texture(game, font));
    };
    for (int side : {256, 512, 1024}) { // Reuse the address across all three sizes.
        atlas.width = atlas.height = side;
        const int size = side / 4;
        const int before = uploads;
        for (int y = 0; y < side; ++y) std::fill_n(pixels.data() + y * side, side, y);
        unavailable();
        auto* interior = pixels.data() + (side / 2 + size / 3) * side + side / 2;
        DWORD protection, ignored;
        assert(VirtualProtect(interior, sizeof(*interior), PAGE_NOACCESS, &protection));
        Sleep(1050);
        unavailable(); // A retry does not rescan the confirmed crop.
        assert(VirtualProtect(interior, sizeof(*interior), protection, &ignored));
        stock.bitmap = colored.bitmap = nullptr;
        unavailable();
        stock.bitmap = &atlas;
        *interior = 0xff010203;
        fallback(); // A readable pixel inside the recycled crop rules out a row-number atlas.

        std::fill(pixels.begin(), pixels.end(), 0xffff0000u);
        const int first = side / 2, last = first + size - 1;
        pixels[first * side + first] = 0x7f102030;
        fallback(); // A single unexpected alpha blocks only the mask.
        pixels[first * side + first] = 0;
        pixels[last * side + last] = last;
        const auto mixed = ap::overlay_font(game);
        assert(mixed.texture == stock.index && mixed.mask_pixels && !ap::overlay_mask_texture(game, mixed));
        assert(uploads == before);
        Sleep(1050);

        for (int y = 0; y < size; ++y) {
            auto* row = pixels.data() + (side - 1 - (size + y)) * side + side / 2;
            for (int x = 0; x < size; ++x) row[x] = glyph_pixel(x, y);
        }
        const auto font = ap::overlay_font(game);
        assert(font.texture == stock.index && font.atlas_side == side);
        assert(ap::overlay_mask_texture(game, font) == colored.index);
        assert(ap::overlay_mask_texture(game, font) == colored.index && uploads == before + 1);
    }
    const auto font = ap::overlay_font(game);
    std::memcpy(mask.name, "tex28", sizeof("tex28")); // The game recycled the mask's slot and bitmap.
    fail_upload = true;
    const int before = uploads;
    assert(!ap::overlay_mask_texture(game, font) && uploads == before + 1);
    assert(colored.bitmap == &mask);
    colored.bitmap = nullptr;
    fail_upload = false;
    assert(!ap::overlay_mask_texture(game, font) && uploads == before + 1);
    Sleep(1050);
    assert(ap::overlay_mask_texture(game, font) == colored.index && uploads == before + 2);
}
