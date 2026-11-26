/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#ifndef __AUDIO_DMA_H__
#define __AUDIO_DMA_H__

#include <cstdint>
#include "audio_playback_diagnostics.hpp"

#include "buffer.hpp"

namespace audio {

struct sample_t {
    union {
        struct {
            int16_t left;
            int16_t right;
        };
        uint32_t raw;
    };
};

using buffer_t = buffer_t<sample_t>;

namespace dma {

void init_audio_in();
void init_audio_out();
void disable();
void shrink_tx_buffer(bool shrink);
void beep_start(uint32_t freq, uint32_t sample_rate, uint32_t beep_duration_ms);
void beep_stop();

// Opt-in 48 ksps TX owner. Legacy init_audio_out()/beep behavior is unchanged.
// All public operations are thread-context only. Notify runs with the RTOS locked.
constexpr size_t sync_frames = 32;
constexpr size_t sync_descriptors = 4;
struct SyncToken {
    uint32_t descriptor;
    uint32_t generation;
    uint32_t irq_cycles;
};
struct SyncStatus {
    playback::Fault fault;
    uint32_t completions, submissions, descriptor;
    uint32_t generation[sync_descriptors];
    uint32_t missed_deadlines, underruns, ownership_errors, dma_errors;
    uint32_t irq_cycles, max_irq_interval_cycles, max_halt_cycles, max_commit_cycles, min_fifo_words;
    playback::HaltRecord first_halt;
    uint32_t max_copy_cycles, position_rejections;
    uint32_t position_lli, position_source, position_control;
};
using SyncNotify = void (*)(void*);
bool sync_tx_prepare(SyncNotify notify, void* context);
bool sync_tx_prime(size_t descriptor, const sample_t* samples);
bool sync_tx_start();
bool sync_tx_token(SyncToken& token);
bool sync_tx_submit(const SyncToken& token, const sample_t* samples);
void sync_tx_fault(playback::Fault fault);
SyncStatus sync_tx_status();
void sync_tx_stop();  // Detach notification before its context can be destroyed.

audio::buffer_t tx_empty_buffer();
audio::buffer_t rx_empty_buffer();

} /* namespace dma */
} /* namespace audio */

#endif /*__AUDIO_DMA_H__*/
