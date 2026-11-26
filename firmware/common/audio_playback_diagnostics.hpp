/*
 * Copyright (C) 2024 Mark Thompson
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

#ifndef AUDIO_PLAYBACK_DIAGNOSTICS_HPP
#define AUDIO_PLAYBACK_DIAGNOSTICS_HPP

#include <cstdint>
#include <type_traits>

namespace audio::playback {
// Phase 1 only: bb_data.data belongs exclusively to this image and its launcher.
// M4 publishes at <= 20 Hz using an odd/even sequence; M0 only reads while loaded.
constexpr uint32_t diagnostics_magic = 0x41504C59;  // APLY
constexpr uint32_t diagnostics_version = 3;
enum class Fault : uint32_t {
    None,
    Ordering,
    Deadline,
    Underrun,
    Ownership,
    DMA,
    HaltTimeout,
    Source,
    Position,
    CommitBudget
};
// The first timeout record is captured before sync_fail changes the registers.
enum class HaltSite : uint32_t {
    None,
    PrepareWait,
    SubmitWait,
    SubmitCopy,
    SubmitResume,
    StopWait,
    ContinuousPrecheck,
    ContinuousPostcheck,
    ContinuousCommit
};
struct HaltRecord {
    HaltSite site;
    uint32_t elapsed_cycles;
    uint32_t config_before;
    uint32_t config_at_fault;
    uint32_t i2s_dao;
    uint32_t i2s_state;
};
struct Diagnostics {
    uint32_t sequence;
    uint32_t magic;
    uint32_t version;
    uint32_t bytes;
    uint32_t running;
    uint32_t fault;
    uint32_t completions;
    uint32_t submissions;
    uint32_t descriptor;
    uint32_t generation[4];
    uint32_t missed_deadlines;
    uint32_t underruns;
    uint32_t ownership_errors;
    uint32_t dma_errors;
    uint32_t irq_cycles;
    uint32_t max_irq_interval_cycles;
    uint32_t last_worker_cycles;
    uint32_t max_worker_cycles;
    uint32_t max_latency_cycles;
    uint32_t max_halt_cycles;
    uint32_t max_commit_cycles;
    uint32_t min_fifo_words;
    uint32_t generated_frames;
    uint32_t worker_stack_bytes;
    uint32_t worker_stack_free_bytes;
    uint32_t core_clock_hz;
    HaltRecord first_halt;
    uint32_t max_copy_cycles;
    uint32_t position_rejections;
    uint32_t position_lli;
    uint32_t position_source;
    uint32_t position_control;
};
static_assert(std::is_trivially_copyable<Diagnostics>::value, "Word snapshot required");
static_assert(sizeof(Diagnostics) <= 512 && sizeof(Diagnostics) % 4 == 0,
              "Diagnostics must fit shared scratch memory");
}  // namespace audio::playback
#endif
