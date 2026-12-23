// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "standalone_app.hpp"
#include <cstring>

namespace cw {
struct Box {
    int x, y, w, h;
};

// The LCD exposes each write immediately. Compose changed 16x16 tiles in RAM
// so a button or glyph is never erased on the LCD before its replacement exists.
class Display {
    struct Item {
        int16_t x, y, w, h;
        uint16_t fg, bg;
        char label[31];
    };
    struct Scene {
        Item items[48];
        unsigned count;
    };
    Scene scenes[2]{};
    ui::Color pixels[16 * 16]{};
    uint16_t dirty[19]{};
    unsigned current = 0;

    void invalidate(const Item& item) {
        const int first = item.x / 16, last = (item.x + item.w - 1) / 16;
        const auto mask = ((1u << (last - first + 1)) - 1) << first;
        for (int row = (item.y - 16) / 16; row <= (item.y + item.h - 17) / 16; ++row)
            dirty[row] |= mask;
    }
    void composite(const Item& item, int x, int y, const uint8_t* font) {
        int left = item.x > x ? item.x : x, top = item.y > y ? item.y : y;
        int right = item.x + item.w < x + 16 ? item.x + item.w : x + 16;
        int bottom = item.y + item.h < y + 16 ? item.y + item.h : y + 16;
        if (left >= right || top >= bottom) return;
        for (int py = top; py < bottom; ++py) {
            auto* out = &pixels[(py - y) * 16 + left - x];
            for (int px = left; px < right; ++px) {
                uint16_t color = item.fg;
                if (item.label[0]) {
                    unsigned dx = px - item.x;
                    unsigned glyph = item.label[dx / 8] - ' ';
                    auto bits = font[glyph * 16 + py - item.y];
                    if (!(bits & (1u << (dx % 8)))) color = item.bg;
                }
                *out++ = ui::Color(color);
            }
        }
    }

   public:
    void add(Box b, uint16_t fg, uint16_t bg, const char* label = "") {
        auto& scene = scenes[current];
        if (scene.count == sizeof(scene.items) / sizeof(Item) || b.w <= 0 || b.h <= 0) return;
        auto& item = scene.items[scene.count++];
        item = {int16_t(b.x), int16_t(b.y), int16_t(b.w), int16_t(b.h), fg, bg, {}};
        if (*label) std::memcpy(item.label, label, b.w / 8);
    }
    void present(const standalone_application_api_t& api, int ox, int oy, uint16_t paper, bool force) {
        const auto& scene = scenes[current];
        const auto& previous = scenes[1 - current];
        for (auto& row : dirty) row = force ? 0x7fff : 0;
        if (!force) {
            unsigned count = scene.count > previous.count ? scene.count : previous.count;
            for (unsigned i = 0; i < count; ++i) {
                if (i < scene.count && i < previous.count && std::memcmp(&scene.items[i], &previous.items[i], sizeof(Item)) == 0) continue;
                if (i < scene.count) invalidate(scene.items[i]);
                if (i < previous.count) invalidate(previous.items[i]);
            }
        } else {
            if (oy) {
                api.fill_rectangle(0, 16, *api.screen_width, oy, paper);
                api.fill_rectangle(0, oy + 320, *api.screen_width, *api.screen_height - oy - 320, paper);
            }
            if (ox) {
                api.fill_rectangle(0, oy + 16, ox, 304, paper);
                api.fill_rectangle(ox + 240, oy + 16, *api.screen_width - ox - 240, 304, paper);
            }
        }
        for (int row = 0; row < 19; ++row) {
            for (int col = 0; dirty[row] >> col; ++col) {
                if (!(dirty[row] & (1u << col))) continue;
                int x = col * 16, y = 16 + row * 16;
                for (auto& pixel : pixels) pixel = ui::Color(paper);
                for (unsigned i = 0; i < scene.count; ++i) composite(scene.items[i], x, y, api.fixed_8x16_glyph_data);
                api.draw_pixels({ox + x, oy + y, 16, 16}, pixels, 256);
            }
        }
        current = 1 - current;
        scenes[current].count = 0;
    }
};
}  // namespace cw
