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

#ifndef __PROC_FPV_RX_H__
#define __PROC_FPV_RX_H__

#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"

#include "fpv_video.hpp"
#include "message.hpp"

/* The phase table, the values and the sample buffers come to about 79 kB of
 * the M4's RAM; the picture itself is never held (see FpvRxRows). */
#if defined(PORTAPACK_M4_RAM_SIZE)
static_assert(PORTAPACK_M4_RAM_SIZE >= 90112, "fpv_rx needs 88 kB of M4 RAM");
#endif

/* Analog FPV video for the external app fpv_rx: 20 MS/s in, the rows of a
 * grey picture out (240 x 180, or 304 x 240 for the screen turned on its
 * side), each as soon as its line is decoded. They wait
 * in a small ring in this core's memory; the M0 is told every few rows, draws
 * what is there and moves the ring's tail on. If the M0 is slow the ring is
 * full and rows are left out: the screen then keeps the old ones. */
class FpvRxProcessor : public BasebandProcessor {
   public:
    FpvRxProcessor();

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t baseband_fs = 20000000;
    static constexpr uint32_t kQuietBuffers = 1000; /* 0.1 s */

    static constexpr uint32_t kTellRows = 8; /* the M0 is woken every so many rows */

    fpv::VideoDecoder decoder_{};
    uint32_t told_{0}; /* the ring's head when the M0 was last told */

    /* Time spent in execute(), in CPU cycles, since the last figures. */
    uint32_t used_sum_{0};
    uint32_t used_peak_{0};
    uint32_t buffers_{0};
    uint32_t since_{0};
    uint32_t missed_base_{0};

    /* A sparse measurement of what is on the channel, for the app's scan:
     * power, and the sums whose angle is the signal's mean frequency. */
    void measure(const buffer_c8_t& buffer);
    uint32_t power_sum_{0};
    int32_t cross_sum_{0};
    int32_t dot_sum_{0};
    uint32_t pairs_{0};

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{
        baseband_fs, this, baseband::Direction::Receive, /*auto_start*/ false};
    RSSIThread rssi_thread{};
};

#endif /* __PROC_FPV_RX_H__ */
