/*
 * Copyright (C) 2026 Villu Sepman
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

/* Colour for the FPV video app: how the M4 hands the colour of a row to the
 * M0, and how the M0 makes pixels of a row of greys and that colour.
 *
 * Plain C++, no firmware headers: the same file builds on a PC. */

#ifndef __FPV_COLOUR_H__
#define __FPV_COLOUR_H__

#include <cstddef>
#include <cstdint>

namespace fpv {

/* A row's colour is 36 cells, each as wide as seven of the 5 M values a
 * second the picture is made of (1.4 us: analog video carries its colour
 * about that coarsely, 0.4 MHz). The first cell starts five values left of
 * the small picture's edge, which is where the wide picture starts.
 *
 * A cell is two signed bytes, U then V, in 128ths of the way from black to
 * white. Both 0 is no colour. */
constexpr size_t kChromaCells = 36;
constexpr size_t kChromaBytes = 2 * kChromaCells;
constexpr size_t kCellValues = 7;
constexpr size_t kChromaLead = 5;

/* The wide picture takes 250 values for its 304 pixels. */
constexpr uint32_t kWideStepQ16 = 53895;

/* How many pixels of a row each cell colours, left to right: the small
 * picture (240 pixels, one per value) or the wide one. */
/* Where the functions that are not inlined go. An external app names a
 * section of its own image here, so that they take none of the firmware's
 * flash. Every function that calls one of them must be marked as well, or
 * always be inlined: left in the flash it would call the app's image at the
 * address it was linked for, not where it was loaded. That is why Palette
 * has no constructor: std::make_unique<Palette>() is not the app's code. */
#ifndef FPV_CODE
#define FPV_CODE
#endif

FPV_CODE inline void cell_runs(const bool wide, const size_t pixels, uint8_t* const runs) {
    for (size_t c = 0; c < kChromaCells; c++) runs[c] = 0;
    uint32_t at = kWideStepQ16 / 2;
    for (size_t x = 0; x < pixels; x++) {
        const size_t value = wide ? (at >> 16) : (x + kChromaLead);
        at += kWideStepQ16;
        const size_t cell = value / kCellValues;
        runs[cell < kChromaCells ? cell : kChromaCells - 1]++;
    }
}

/* Greys and cells to RGB565 (red in the top five bits), for the core that
 * draws. Tables instead of arithmetic: that core has no saturating add and
 * may have no fast multiply, and this runs for two million pixels a second.
 * 5.6 kB. */
class Palette {
   public:
    /* Fills the tables: once, before anything else is asked of it. */
    FPV_CODE void build() {
        /* A colour channel with y + d anywhere in -256 .. 511. */
        for (int32_t i = 0; i < kSpan; i++) {
            int32_t v = i - kReach;
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            sat_[i] = static_cast<uint16_t>((v >> 3) << 11);
            sat_[kSpan + i] = static_cast<uint16_t>((v >> 2) << 5);
            sat_[2 * kSpan + i] = static_cast<uint16_t>(v >> 3);
        }
        /* R = Y + 1.140 V, G = Y - 0.395 U - 0.581 V, B = Y + 2.032 U, with
         * U and V in 128ths and the result in 255ths, for every second
         * value of U or V. Each entry already points into its channel's part
         * of sat_. */
        for (int32_t k = 0; k < 128; k++) {
            const int32_t c = 2 * (k - 64);
            cell_[kRV + k] = static_cast<int16_t>(kReach + limit((c * 581) / 256));
            cell_[kGU + k] = static_cast<int16_t>(kSpan + kReach - (c * 201) / 256);
            cell_[kGV + k] = static_cast<int16_t>(-(c * 296) / 256);
            cell_[kBU + k] = static_cast<int16_t>(2 * kSpan + kReach + limit((c * 1036) / 256));
        }
    }

    /* One row. grey: the row's pixels as the M4 wrote them. cells: its
     * kChromaBytes of colour. runs: from cell_runs(). reversed: the pixels
     * run from the end of the line to its start. */
    void row(const uint8_t* grey, const uint8_t* const cells, const uint8_t* const runs, const bool reversed, uint16_t* out) const {
        for (size_t k = 0; k < kChromaCells; k++) {
            const size_t c = reversed ? kChromaCells - 1 - k : k;
            const uint32_t u = static_cast<uint8_t>(cells[2 * c] + 128) >> 1;
            const uint32_t v = static_cast<uint8_t>(cells[2 * c + 1] + 128) >> 1;
            const uint16_t* const r = sat_ + cell_[kRV + v];
            const uint16_t* const g = sat_ + cell_[kGU + u] + cell_[kGV + v];
            const uint16_t* const b = sat_ + cell_[kBU + u];
            for (size_t n = runs[c]; n; n--) {
                const uint32_t y = *grey++;
                *out++ = r[y] | g[y] | b[y];
            }
        }
    }

    /* For a loop that does what row() does, written out by hand
     * (fpv_ram_code.hpp): the tables. */
    const uint16_t* sat() const { return sat_; }
    const int16_t* cell_tables() const { return cell_; }

   private:
    static constexpr int32_t kReach = 256;
    static constexpr int32_t kSpan = 768;

    static int32_t limit(const int32_t d) {
        return d < -kReach ? -kReach : d > kReach - 1 ? kReach - 1
                                                      : d;
    }

    uint16_t sat_[3 * kSpan];
    /* r_v, g_u, g_v, b_u, 128 of each, one after the other. */
    static constexpr size_t kRV = 0, kGU = 128, kGV = 256, kBU = 384;
    int16_t cell_[4 * 128];
};

} /* namespace fpv */

#endif /* __FPV_COLOUR_H__ */
