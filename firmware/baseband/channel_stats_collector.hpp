/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#ifndef __CHANNEL_STATS_COLLECTOR_H__
#define __CHANNEL_STATS_COLLECTOR_H__

#include "dsp_types.hpp"
#include "message.hpp"
#include "utility.hpp"

#include <algorithm>
#include <cstdint>
#include <cstddef>

#include <hal.h>

class ChannelStatsCollector {
   public:
    /* A new seq restarts the measurement: the frequency or the antenna changed. */
    template <typename Callback>
    void feed(const buffer_c16_t& src, const uint32_t interval_ms, const uint8_t seq, Callback callback) {
        if (seq != last_seq) {
            last_seq = seq;
            max_squared = 0;
            count = 0;
            /* The buffer being processed and the one being filled are older than the
             * change. Then the tuner settles (0.5 ms), and the longest channel filter
             * (64 taps) has to run empty. */
            skip = 2 * src.count + src.sampling_rate / 2000 + 64;
        }
        if (skip > 0) {
            skip -= std::min(skip, src.count);
            return;
        }

        void* src_p = src.p;
        while (src_p < &src.p[src.count]) {
            const uint32_t sample = *__SIMD32(src_p)++;
            const uint32_t mag_sq = __SMUAD(sample, sample);
            if (mag_sq > max_squared) {
                max_squared = mag_sq;
            }
        }
        count += src.count;

        const size_t samples_per_update = src.sampling_rate * interval_ms / 1000;  // fits up to 42 MHz

        if (count >= samples_per_update) {
            const float max_squared_f = max_squared;
            const int32_t max_db = mag2_to_dbv_norm(max_squared_f * (1.0f / (32768.0f * 32768.0f)));
            callback({max_db, count, seq});

            max_squared = 0;
            count = 0;
        }
    }

   private:
    uint32_t max_squared{0};
    size_t count{0};
    size_t skip{0};
    uint8_t last_seq{0};
};

#endif /*__CHANNEL_STATS_COLLECTOR_H__*/
