// SPDX-License-Identifier: GPL-2.0-or-later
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

#pragma once

#include <cstdint>

namespace cw {

// The v4 standalone ABI delivers LCD frames with no timestamp. Measure their
// period against the on-chip RTC; different panels use different refresh rates.
class FrameClock {
    unsigned last_second = 60, last_edge = 0, window_frames = 0, window_seconds = 0;
    unsigned numerator = 1000000, denominator = 60, fraction = 0;

   public:
    unsigned elapsed_us(unsigned frame, unsigned second) {
        if (second < 60 && second != last_second) {
            const unsigned frames = frame - last_edge;
            if (last_edge && (last_second + 1) % 60 == second && frames >= 8 && frames <= 160) {
                window_frames += frames;
                ++window_seconds;
                numerator = window_seconds * 1000000;
                denominator = window_frames;
                fraction = 0;
                if (window_seconds >= 8) window_frames = window_seconds = 0;
            } else {
                window_frames = window_seconds = 0;
            }
            last_edge = last_second < 60 ? frame : 0;
            last_second = second;
        }
        fraction += numerator;
        const auto dt = fraction / denominator;
        fraction %= denominator;
        return dt;
    }
};

struct Glyph {
    char symbol;
    uint16_t bits;
};

// Subset of the ITU table in firmware/common/morse.hpp, in Codebook order.
// The high bits store dashes and the low nibble stores the element count.
inline constexpr Glyph alphabet[] = {
    {'A', 0b0100000000000010},  // .-
    {'B', 0b1000000000000100},  // -...
    {'C', 0b1010000000000100},  // -.-.
    {'D', 0b1000000000000011},  // -..
    {'E', 0b0000000000000001},  // .
    {'F', 0b0010000000000100},  // ..-.
    {'G', 0b1100000000000011},  // --.
    {'H', 0b0000000000000100},  // ....
    {'I', 0b0000000000000010},  // ..
    {'J', 0b0111000000000100},  // .---
    {'K', 0b1010000000000011},  // -.-
    {'L', 0b0100000000000100},  // .-..
    {'M', 0b1100000000000010},  // --
    {'N', 0b1000000000000010},  // -.
    {'O', 0b1110000000000011},  // ---
    {'P', 0b0110000000000100},  // .--.
    {'Q', 0b1101000000000100},  // --.-
    {'R', 0b0100000000000011},  // .-.
    {'S', 0b0000000000000011},  // ...
    {'T', 0b1000000000000001},  // -
    {'U', 0b0010000000000011},  // ..-
    {'V', 0b0001000000000100},  // ...-
    {'W', 0b0110000000000011},  // .--
    {'X', 0b1001000000000100},  // -..-
    {'Y', 0b1011000000000100},  // -.--
    {'Z', 0b1100000000000100},  // --..
    {'0', 0b1111100000000101},  // -----
    {'1', 0b0111100000000101},  // .----
    {'2', 0b0011100000000101},  // ..---
    {'3', 0b0001100000000101},  // ...--
    {'4', 0b0000100000000101},  // ....-
    {'5', 0b0000000000000101},  // .....
    {'6', 0b1000000000000101},  // -....
    {'7', 0b1100000000000101},  // --...
    {'8', 0b1110000000000101},  // ---..
    {'9', 0b1111000000000101},  // ----.
    {'.', 0b0101010000000110},  // .-.-.-
    {',', 0b1100110000000110},  // --..--
    {'?', 0b0011000000000110},  // ..--..
    {'/', 0b1001000000000101},  // -..-.
    {'=', 0b1000100000000101},  // -...-
    {'+', 0b0101000000000101},  // .-.-.
    {'@', 0b0110100000000110},  // .--.-.
};
constexpr int glyph_count = sizeof(alphabet) / sizeof(alphabet[0]);
constexpr uint16_t code(char c) {
    for (const auto& glyph : alphabet) {
        if (glyph.symbol == c) return glyph.bits;
    }
    return 0;
}
constexpr int elements(uint16_t bits) {
    return bits & 15;
}
constexpr bool dash(uint16_t bits, int i) {
    return (bits & (0x8000u >> i)) != 0;
}

// The words-per-minute reference PARIS has 31 fixed and 19 spacing units.
struct Timing {
    int character = 18;
    int effective = 12;
    uint32_t dot_us() const { return (1200000u + character / 2) / character; }
    uint32_t space_us() const {
        return ((60000000u + effective / 2) / effective - 31 * dot_us() + 9) / 19;
    }
};

struct Span {
    bool mark;
    uint32_t us;
};

// Streams one mark or one gap at a time. No leading/trailing gap in a clip.
struct Sequence {
    const char* text = "";
    int element = 0;
    bool next_mark = true;
    void reset(const char* message) {
        text = message;
        element = 0;
        next_mark = true;
    }
    bool next(const Timing& speed, Span& result) {
        if (!*text) return false;
        const uint16_t bits = code(*text);
        if (next_mark) {
            result = {true, speed.dot_us() * (dash(bits, element) ? 3u : 1u)};
            next_mark = false;
            return true;
        }
        next_mark = true;
        if (++element < elements(bits)) {
            result = {false, speed.dot_us()};
        } else {
            ++text;
            element = 0;
            bool word = false;
            while (*text == ' ') {
                word = true;
                ++text;
            }
            if (!*text) return false;
            result = {false, speed.space_us() * (word ? 7u : 3u)};
        }
        return true;
    }
};

struct Phrase {
    const char* text;
    const char* meaning;
};
constexpr Phrase phrases[] = {
    {"CQ CQ DE HL1ABC", "General call / sample call"},
    {"UR RST 579", "Your signal report: 579"},
    {"QRS PSE", "Please send more slowly"},
    {"QTH SEOUL", "My location is Seoul"},
    {"RIG 5W", "My radio power is 5 watts"},
    {"TNX FER QSO", "Thanks for the contact"},
    {"73 ES GL", "Best regards and good luck"},
    {"AGN PSE", "Please repeat"},
};
constexpr int phrase_count = sizeof(phrases) / sizeof(phrases[0]);
constexpr const char* drill_words[] = {"CQ", "DE", "TU", "BK", "73", "R", "K", "KN", "QRS", "QTH", "QSL", "QRM", "QSB", "PSE", "AGN", "599"};
constexpr unsigned drill_count = sizeof(drill_words) / sizeof(drill_words[0]);

class Drill {
    uint32_t seed = 1;
    unsigned roll(unsigned limit) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 12) % limit;
    }

   public:
    unsigned choice[3]{}, answer = 0, correct = 0, attempts = 0;
    int picked = -1;
    bool heard = false;
    void start(uint32_t tick) {
        seed = tick + 1;
        correct = attempts = 0;
        next();
    }
    void next() {
        const auto previous = choice[answer];
        do {
            choice[0] = roll(drill_count);
        } while (choice[0] == previous);
        do {
            choice[1] = roll(drill_count);
        } while (choice[1] == choice[0]);
        do {
            choice[2] = roll(drill_count);
        } while (choice[2] == choice[0] || choice[2] == choice[1]);
        answer = roll(3);
        // Keep the target different from the immediately preceding round.
        if (choice[answer] == previous) answer = 0;
        picked = -1;
        heard = false;
    }
    void grade(unsigned index) {
        if (!heard || picked >= 0 || index >= 3) return;
        picked = static_cast<int>(index);
        ++attempts;
        if (index == answer) ++correct;
    }
};
}  // namespace cw
