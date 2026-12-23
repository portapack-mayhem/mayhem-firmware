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

/* The picture, the phase table and the sample buffers come to about 111 kB. */
#if defined(PORTAPACK_M4_RAM_SIZE)
static_assert(PORTAPACK_M4_RAM_SIZE >= 131072, "fpv_rx needs the HackRF Pro's 128 kB of M4 RAM");
#endif

/* Analog FPV video for the external app fpv_rx: 20 MS/s in, one 240 x 180
 * grey picture per field out. The picture stays in this core's memory; the
 * M0 is told where it is, draws it, and clears `busy_`. Until then the
 * decoder keeps its timing but draws nothing, so the M0 never reads a picture
 * that is being written. */
class FpvRxProcessor : public BasebandProcessor {
   public:
    FpvRxProcessor();

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t baseband_fs = 20000000;
    static constexpr uint32_t kQuietBuffers = 1000; /* 0.1 s */

    fpv::VideoDecoder decoder_{};
    volatile uint8_t busy_{0};

    /* Time spent in execute(), in CPU cycles, since the last picture. */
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
