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

#ifndef __MORSE_H__
#define __MORSE_H__

#include "morse_alphabet.hpp"
#include "tonesets.hpp"
#include "portapack_shared_memory.hpp"

#define MORSE_DOT 1
#define MORSE_DASH 3
#define MORSE_SYMBOL_SPACE 1
#define MORSE_LETTER_SPACE 3
#define MORSE_WORD_SPACE 7

namespace morse {

const uint32_t morse_symbols[5] = {
    MORSE_DOT,
    MORSE_DASH,
    MORSE_SYMBOL_SPACE,
    MORSE_LETTER_SPACE,
    MORSE_WORD_SPACE};

size_t morse_encode(std::string& message, const uint32_t time_unit_ms, const uint32_t tone, uint32_t* const time_units);

constexpr char foxhunt_codes[11][4] = {
    {"MOE"},  // -----.
    {"MOI"},  // -----..
    {"MOS"},  // -----...
    {"MOH"},  // -----....
    {"MO5"},  // -----.....
    {"MON"},  // ------.
    {"MOD"},  // ------..
    {"MOB"},  // ------...
    {"MO6"},  // ------....
    {"MO"},   // -----
    {"S"}     // ...
};

constexpr uint16_t prosigns[12] = {
    // 	  Code		Size
    0b0001110000001001,  // <SOS>: 000111000	1001
    0b0101000000000100,  // <AA>:  0101----- 0100
    0b0101000000000101,  // <AR>:  01010---- 0101
    0b0100000000000101,  // <AS>:  01000---- 0101
    0b1000100000000101,  // <BT>:  10001---- 0101
    0b1010100000000101,  // <CT>:  10101---- 0101
    0b0000000000001000,  // <HH>:  00000000- 1000
    0b1010000000000011,  // <K>:   101------ 0011
    0b1011000000000101,  // <KN>:  10110---- 0101
    0b1001110000000110,  // <NJ>:  100111--- 0110
    0b0001010000000110,  // <SK>:  000101--- 0110
    0b0001100000000101,  // <SN>:  00010---- 0101
};

} /* namespace morse */

#endif /*__MORSE_H__*/
