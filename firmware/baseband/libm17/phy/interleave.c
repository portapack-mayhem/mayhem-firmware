// SPDX-License-Identifier: GPL-2.0-or-later
//-------------------------------
// M17 C library - phy/interleave.c
//
// Wojciech Kaczmarski, SP5WWP
// M17 Project, 28 December 2023
//-------------------------------
#include "m17.h"

/**
 * @brief Reorder (interleave) 368 unpacked payload bits.
 * 
 * @param outp Reordered, unpacked type-4 bits.
 * @param inp Input unpacked type-2/3 bits.
 */
void reorder_bits(uint8_t outp[SYM_PER_PLD*2], const uint8_t inp[SYM_PER_PLD*2])
{
	for(uint16_t i=0; i<SYM_PER_PLD*2; i++)
        outp[i]=inp[m17_intrl_idx(i)];
}

/**
 * @brief Reorder (interleave) 368 soft bits.
 * 
 * @param outp Reordered soft bits.
 * @param inp Input soft bits.
 */
void reorder_soft_bits(uint16_t outp[SYM_PER_PLD*2], const uint16_t inp[SYM_PER_PLD*2])
{
	for(uint16_t i=0; i<SYM_PER_PLD*2; i++)
        outp[i]=inp[m17_intrl_idx(i)];
}
