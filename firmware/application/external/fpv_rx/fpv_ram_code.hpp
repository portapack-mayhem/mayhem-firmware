/*
 * Copyright (C) 2026 Villu (LB4TK)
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

#ifndef __FPV_RAM_CODE_H__
#define __FPV_RAM_CODE_H__

#include <cstdint>

/* The two loops that send a row of the picture to the LCD, written for the
 * Cortex-M0 by hand and made to be run from a copy on the heap.
 *
 * Why by hand: the picture is up to two million pixels a second. Through the
 * display's stream calls a pixel costs a call (about 48 cycles), and the
 * compiler's own loop for a pixel in colour came to 58; these are 27 and 34.
 *
 * Why a copy: an external app's code lies in the RAM bank the M4 runs its
 * own code from, and every instruction this core fetches there holds the M4
 * up. With a pixel loop run in place the M4, which has no time to spare in
 * this app, lost sample buffers. Run from this core's own RAM it does not
 * notice. The loops call nothing and hold no addresses, so they run wherever
 * they are put. */

namespace fpv {

/* What a loop is given. The assembly below knows these offsets. */
struct RowJob {
    const uint8_t* grey;         /*  0 the row's pixels, as the M4 wrote them */
    const uint16_t* lut;         /*  4 grey only: the pixel for each of the 256 */
    uint32_t pixels;             /*  8 grey only: how many */
    volatile uint32_t* data;     /* 12 the LCD's data port, masked to its eight lines */
    volatile uint32_t* wr_clear; /* 16 a write here pulls the LCD's WR low */
    volatile uint32_t* wr_set;   /* 20 and here lets it go */
    uint32_t wr_bit;             /* 24 what is written to those two */
    const uint8_t* cells;        /* 28 colour: U and V of the first cell to draw; moved on by the loop */
    const uint8_t* runs;         /* 32 colour: how many pixels that cell covers; moved on by the loop */
    int32_t step;                /* 36 colour: 1, or -1 for cells taken from the last to the first */
    const uint16_t* sat;         /* 40 colour: Palette::sat() */
    const int16_t* cell_tables;  /* 44 colour: Palette::cell_tables() */
};

static constexpr uint32_t kRowCells = 36; /* = kChromaCells, written into the assembly */

/* Not a function to call: two words, then the code.
 *   word 0: bytes of code
 *   word 1: where in it the colour loop starts (the grey loop starts at 0)
 * Both loops are  void loop(RowJob*).
 *
 * A pixel goes out as lcd_write_data() in portapack_io.hpp sends it: high
 * byte to the port, WR low (the CPLD keeps that byte), low byte to the port,
 * WR high (the LCD takes both). The waits between are no shorter than there. */
__attribute__((naked, noinline, used, aligned(4), section(".text.ui_external_app_fpv_rx_ram"))) static void ram_code() {
    __asm__ volatile(
        ".syntax unified\n"
        ".word 99f - 10f\n"
        ".word 20f - 10f\n"

        /* ---- grey: pixel = lut[grey] ---- */
        "10:\n"
        "push {r4, r5, r6, r7, lr}\n"
        "ldr  r1, [r0, #4]\n"  /* lut */
        "ldr  r7, [r0, #12]\n" /* data port */
        "ldr  r2, [r0, #16]\n" /* WR low */
        "ldr  r3, [r0, #20]\n" /* WR high */
        "ldr  r6, [r0, #24]\n" /* WR bit */
        "ldr  r5, [r0, #8]\n"
        "ldr  r0, [r0, #0]\n"
        "adds r5, r5, r0\n" /* where the row ends */
        "cmp  r0, r5\n"
        "beq  2f\n"
        "1:\n"
        "ldrb r4, [r0]\n"
        "adds r0, #1\n"
        "lsls r4, r4, #1\n"
        "ldrh r4, [r1, r4]\n"
        "str  r4, [r7]\n" /* high byte */
        "lsls r4, r4, #8\n"
        "nop\n"
        "nop\n"
        "nop\n"
        "str  r6, [r2]\n" /* WR low */
        "str  r4, [r7]\n" /* low byte */
        "nop\n"
        "nop\n"
        "nop\n"
        "nop\n"
        "nop\n"
        "str  r6, [r3]\n" /* WR high */
        "cmp  r0, r5\n"
        "bne  1b\n"
        "2:\n"
        "pop  {r4, r5, r6, r7, pc}\n"

        /* ---- colour: Palette::row_to() ---- */
        ".balign 4\n"
        "20:\n"
        "push {r4, r5, r6, r7, lr}\n"
        "mov  r4, r8\n"
        "mov  r5, r9\n"
        "mov  r6, r10\n"
        "mov  r7, r11\n"
        "push {r4, r5, r6, r7}\n"
        "sub  sp, #8\n"
        "ldr  r1, [r0, #24]\n"
        "mov  r8, r1\n" /* WR bit */
        "ldr  r1, [r0, #16]\n"
        "mov  r9, r1\n" /* WR low */
        "ldr  r1, [r0, #20]\n"
        "mov  r10, r1\n"       /* WR high */
        "ldr  r7, [r0, #12]\n" /* data port */
        "mov  r12, r0\n"       /* the job */
        "ldr  r0, [r0, #0]\n"  /* the row's pixels */
        "movs r1, #36\n"
        "str  r1, [sp]\n" /* cells still to do */

        /* A cell: its three tables, each already moved by what the cell's
         * colour adds, so that a pixel is table[2 * grey]. */
        "2:\n"
        "mov  r6, r12\n"
        "ldr  r3, [r6, #36]\n" /* step */
        "ldr  r1, [r6, #32]\n"
        "ldrb r2, [r1]\n" /* pixels in this cell */
        "adds r1, r1, r3\n"
        "str  r1, [r6, #32]\n"
        "adds r2, r2, r0\n"
        "mov  r11, r2\n" /* where the cell ends */
        "ldr  r1, [r6, #28]\n"
        "ldrb r4, [r1]\n"     /* U */
        "ldrb r5, [r1, #1]\n" /* V */
        "adds r1, r1, r3\n"
        "adds r1, r1, r3\n"
        "str  r1, [r6, #28]\n"
        "adds r4, #128\n"
        "adds r5, #128\n"
        "movs r3, #254\n"
        "ands r4, r3\n"        /* 2 * (uint8_t(U + 128) >> 1) */
        "ands r5, r3\n"        /* the same of V */
        "ldr  r3, [r6, #44]\n" /* r_v, g_u, g_v, b_u: 256 bytes each */
        "ldr  r6, [r6, #40]\n" /* sat */
        "ldrsh r1, [r3, r5]\n" /* r_v[v] */
        "lsls r1, r1, #1\n"
        "adds r1, r1, r6\n" /* red */
        "adds r3, #128\n"
        "adds r3, #128\n"
        "ldrsh r2, [r3, r4]\n" /* g_u[u] */
        "adds r3, #128\n"
        "adds r3, #128\n"
        "ldrsh r5, [r3, r5]\n" /* g_v[v] */
        "adds r2, r2, r5\n"
        "lsls r2, r2, #1\n"
        "adds r2, r2, r6\n" /* green */
        "adds r3, #128\n"
        "adds r3, #128\n"
        "ldrsh r3, [r3, r4]\n" /* b_u[u] */
        "lsls r3, r3, #1\n"
        "adds r3, r3, r6\n" /* blue */
        "cmp  r0, r11\n"
        "beq  3f\n"

        "1:\n"
        "ldrb r4, [r0]\n"
        "adds r0, #1\n"
        "lsls r4, r4, #1\n"
        "ldrh r5, [r1, r4]\n"
        "ldrh r6, [r2, r4]\n"
        "orrs r5, r6\n"
        "ldrh r6, [r3, r4]\n"
        "orrs r5, r6\n"
        "str  r5, [r7]\n" /* high byte */
        "mov  r4, r8\n"
        "mov  r6, r9\n"
        "nop\n"
        "nop\n"
        "str  r4, [r6]\n" /* WR low */
        "lsls r5, r5, #8\n"
        "str  r5, [r7]\n" /* low byte */
        "mov  r6, r10\n"
        "nop\n"
        "nop\n"
        "nop\n"
        "nop\n"
        "str  r4, [r6]\n" /* WR high */
        "cmp  r0, r11\n"
        "bne  1b\n"

        "3:\n"
        "ldr  r1, [sp]\n"
        "subs r1, #1\n"
        "str  r1, [sp]\n"
        "bne  2b\n"

        "add  sp, #8\n"
        "pop  {r4, r5, r6, r7}\n"
        "mov  r8, r4\n"
        "mov  r9, r5\n"
        "mov  r10, r6\n"
        "mov  r11, r7\n"
        "pop  {r4, r5, r6, r7, pc}\n"
        ".balign 4\n"
        "99:\n");
}

} /* namespace fpv */

#endif /*__FPV_RAM_CODE_H__*/
