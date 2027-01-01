/*
 * Copyright (C) 2026 Mayhem firmware contributors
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

#ifndef __RSSI_WINDOW_H__
#define __RSSI_WINDOW_H__

#include "ch.h"
#include "message.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

/* The RSSI during one channel statistics measurement, so that both belong to the
 * same frequency and antenna. The RSSI messages have a pace of their own. The RSSI
 * thread adds to it, the baseband thread takes it when the measurement is over. */
class RSSIWindow {
   public:
    void add(uint8_t min, uint8_t max, uint32_t sum, size_t count, uint8_t seq) {
        chSysLock();
        if (seq != seq_) {
            seq_ = seq;
            count_ = 0;
            /* 1 ms each: one may be waiting already, one is being filled, and the
             * tuner settles during the next one. */
            skip_ = 3;
        }
        if (skip_ > 0) {
            skip_--;
        } else {
            min_ = count_ == 0 ? min : std::min(min_, min);
            max_ = count_ == 0 ? max : std::max(max_, max);
            sum_ = count_ == 0 ? sum : sum_ + sum;
            count_ += count;
        }
        chSysUnlock();
    }

    void take(ChannelStatistics& statistics) {
        chSysLock();
        const uint32_t sum = sum_;
        const uint32_t count = count_;
        statistics.rssi_min = min_;
        statistics.rssi_max = max_;
        count_ = 0;
        chSysUnlock();

        if (count > 0)
            statistics.rssi_avg = sum / count;
        else
            statistics.rssi_min = statistics.rssi_avg = statistics.rssi_max = 0;
    }

   private:
    uint32_t sum_{0};
    uint32_t count_{0};
    uint8_t min_{0};
    uint8_t max_{0};
    uint8_t seq_{0};
    uint8_t skip_{0};
};

inline RSSIWindow rssi_window{};

#endif /*__RSSI_WINDOW_H__*/
