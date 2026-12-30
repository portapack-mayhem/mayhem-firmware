/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#ifndef __SSTV_H__
#define __SSTV_H__

namespace sstv {

#define SSTV_SAMPLERATE 3072000
#define SSTV_DELTA_COEF ((1ULL << 32) / SSTV_SAMPLERATE)

#define SSTV_F2D(f) (uint32_t)((f) * SSTV_DELTA_COEF)
#define SSTV_MS2S(d) (uint32_t)((d) / 1000.0 * (float)SSTV_SAMPLERATE)

#define SSTV_VIS_SS SSTV_F2D(1200)
#define SSTV_VIS_ZERO SSTV_F2D(1300)
#define SSTV_VIS_ONE SSTV_F2D(1100)

enum sstv_color_seq {
    SSTV_COLOR_RGB,
    SSTV_COLOR_GBR,
    SSTV_COLOR_YUV  // Not supported for now
};

enum sstv_format {
    SSTV_FORMAT_RGB,     // Classic RGB scanlines (Martin/Scottie/SC2)
    SSTV_FORMAT_PD,      // PD modes: Y, (R-Y), (B-Y), Y (double-line output)
    SSTV_FORMAT_ROBOT36  // Robot 36: Y, then (R-Y) on even lines and (B-Y) on odd lines, at half the pixel time
};

// Robot 36: after the Y scan a separator tells which chroma follows, then a porch
#define SSTV_ROBOT36_SEPARATOR SSTV_MS2S(4.5)
#define SSTV_ROBOT36_PORCH SSTV_MS2S(1.5)
#define SSTV_ROBOT36_FREQ_RY 1500  // separator before (R-Y), even lines
#define SSTV_ROBOT36_FREQ_BY 2300  // separator before (B-Y), odd lines
#define SSTV_ROBOT36_FREQ_PORCH 1900

// How the tones go on air: FM on VHF/UHF, SSB on HF (USB is the usual)
enum sstv_modulation : uint8_t {
    SSTV_MOD_FM,
    SSTV_MOD_USB,
    SSTV_MOD_LSB
};

#define SSTV_MODES_NB 13

// From http://www.graphics.stanford.edu/~seander/bithacks.html, nice !
constexpr inline uint8_t sstv_parity(uint8_t code) {
    uint8_t out = code;
    out ^= code >> 4;
    out &= 0x0F;
    return (((0b0110100110010110 >> out) & 1) << 7) | code;
}

struct sstv_tone {
    uint32_t frequency;
    uint32_t duration;
};

struct sstv_scanline {
    sstv_tone start_tone;
    sstv_tone gap_tone;
    uint32_t pixel_duration;  // 0: the mode's
    uint8_t luma[320];
};

struct sstv_mode {
    char name[16];
    uint8_t vis_code;
    bool color;  // Unused for now
    sstv_color_seq color_sequence;
    sstv_format format;
    uint16_t pixels;
    uint16_t lines;
    uint32_t samples_per_pixel;
    bool sync_on_first;
    uint8_t sync_index;
    bool gaps;
    uint32_t samples_per_sync;
    uint32_t samples_per_gap;
    // std::pair<uint16_t, uint16_t> luma_range;
};

inline constexpr sstv_mode sstv_modes[SSTV_MODES_NB] = {
    {"Scottie 1", sstv_parity(60), true, SSTV_COLOR_GBR, SSTV_FORMAT_RGB, 320, 256, SSTV_MS2S(0.4320), true, 2, true, SSTV_MS2S(9), SSTV_MS2S(1.5)},
    {"Scottie 2", sstv_parity(56), true, SSTV_COLOR_GBR, SSTV_FORMAT_RGB, 320, 256, SSTV_MS2S(0.2752), true, 2, true, SSTV_MS2S(9), SSTV_MS2S(1.5)},
    {"Scottie DX", sstv_parity(76), true, SSTV_COLOR_GBR, SSTV_FORMAT_RGB, 320, 256, SSTV_MS2S(1.08), true, 2, true, SSTV_MS2S(9), SSTV_MS2S(1.5)},
    {"Martin 1", sstv_parity(44), true, SSTV_COLOR_GBR, SSTV_FORMAT_RGB, 320, 256, SSTV_MS2S(0.4576), false, 0, true, SSTV_MS2S(4.862), SSTV_MS2S(0.572)},
    {"Martin 2", sstv_parity(40), true, SSTV_COLOR_GBR, SSTV_FORMAT_RGB, 320, 256, SSTV_MS2S(0.2288), false, 0, true, SSTV_MS2S(4.862), SSTV_MS2S(0.572)},
    {"SC2-180", sstv_parity(55), true, SSTV_COLOR_RGB, SSTV_FORMAT_RGB, 320, 256, SSTV_MS2S(0.7344), false, 0, false, SSTV_MS2S(5.5225), SSTV_MS2S(0.5)},
    {"PD90", sstv_parity(99), true, SSTV_COLOR_RGB, SSTV_FORMAT_PD, 320, 256, SSTV_MS2S(0.5320), false, 0, false, SSTV_MS2S(20.0), SSTV_MS2S(2.08)},
    {"PD120", sstv_parity(95), true, SSTV_COLOR_RGB, SSTV_FORMAT_PD, 640, 496, SSTV_MS2S(0.1900), false, 0, false, SSTV_MS2S(20.0), SSTV_MS2S(2.08)},
    {"PD160", sstv_parity(98), true, SSTV_COLOR_RGB, SSTV_FORMAT_PD, 512, 400, SSTV_MS2S(0.3820), false, 0, false, SSTV_MS2S(20.0), SSTV_MS2S(2.08)},
    {"PD180", sstv_parity(96), true, SSTV_COLOR_RGB, SSTV_FORMAT_PD, 640, 496, SSTV_MS2S(0.2860), false, 0, false, SSTV_MS2S(20.0), SSTV_MS2S(2.08)},
    {"PD240", sstv_parity(97), true, SSTV_COLOR_RGB, SSTV_FORMAT_PD, 640, 496, SSTV_MS2S(0.3820), false, 0, false, SSTV_MS2S(20.0), SSTV_MS2S(2.08)},
    {"PD290", sstv_parity(94), true, SSTV_COLOR_RGB, SSTV_FORMAT_PD, 800, 616, SSTV_MS2S(0.2860), false, 0, false, SSTV_MS2S(20.0), SSTV_MS2S(2.08)},
    {"Robot 36", sstv_parity(8), true, SSTV_COLOR_YUV, SSTV_FORMAT_ROBOT36, 320, 240, SSTV_MS2S(0.2750), true, 0, false, SSTV_MS2S(9), SSTV_MS2S(3)},
    //{ "PASOKON 3",	sstv_parity(113),	true, SSTV_COLOR_RGB, 640, 496, SSTV_MS2S(0.2083), 	{ 1500, 2300 } },
    //{ "PASOKON 7",	sstv_parity(115),	true, SSTV_COLOR_RGB, 640, 496, SSTV_MS2S(0.4167), 	{ 1500, 2300 } }
};

} /* namespace sstv */

#endif /*__SSTV_H__*/
