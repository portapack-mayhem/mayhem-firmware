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

#include "audio_playback_output.hpp"
#include "portapack_shared_memory.hpp"
#include "lpc43xx_cpp.hpp"
#include "hackrf_hal.hpp"

#include <new>
#include <cstddef>

namespace audio::playback {
namespace {
WORKING_AREA(worker_area, 1024);
static_assert(sizeof(Diagnostics) <= sizeof(shared_memory.bb_data.data), "Scratch capacity");
static_assert(offsetof(SharedMemory, bb_data) % alignof(Diagnostics) == 0, "Scratch alignment");
// Shared scratch is exclusive to this image: no source/tone messages use it.
volatile Diagnostics& published() {
    return *reinterpret_cast<volatile Diagnostics*>(shared_memory.bb_data.data);
}
}  // namespace

AudioPlaybackOutput::AudioPlaybackOutput(Fill fill, void* context)
    : fill_{fill}, context_{context} {
    chBSemInit(&semaphore_, TRUE);
}
AudioPlaybackOutput::~AudioPlaybackOutput() {
    stop();
}

void AudioPlaybackOutput::start() {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    // Do not reset CYCCNT; it is also useful to other instrumentation.
    new (shared_memory.bb_data.data) Diagnostics{};
    diagnostics_ = {};
    diagnostics_.magic = diagnostics_magic;
    diagnostics_.version = diagnostics_version;
    diagnostics_.bytes = sizeof(Diagnostics);
    diagnostics_.core_clock_hz = hackrf::one::base_m4_clk_f;
    diagnostics_.worker_stack_bytes = sizeof(worker_area) - sizeof(Thread);
    if (!dma::sync_tx_prepare(notify, this)) {
        publish();
        return;
    }
    for (size_t i = 0; i < dma::sync_descriptors; ++i) {
        if (!fill_(context_, staging_, dma::sync_frames)) {
            dma::sync_tx_fault(Fault::Source);
            publish();
            return;
        }
        diagnostics_.generated_frames += dma::sync_frames;
        if (!dma::sync_tx_prime(i, staging_)) {
            publish();
            return;
        }
    }
    diagnostics_.running = 1;
    publish();
    thread_ = chThdCreateStatic(worker_area, sizeof(worker_area), NORMALPRIO + 10, thread_fn, this);
    dma::sync_tx_start();  // Any fault signals the worker, which publishes it.
}

void AudioPlaybackOutput::stop() {
    if (!diagnostics_.magic || stopping_) return;
    // Detach while the context and semaphore are still alive.
    dma::sync_tx_stop();
    chSysLock();
    stopping_ = true;
    chBSemSignalI(&semaphore_);
    chSysUnlock();
    if (thread_) {
        chThdWait(thread_);
        thread_ = nullptr;
    }
    diagnostics_.running = 0;
    publish();  // Stable final snapshot until the next image owns scratch.
}

void AudioPlaybackOutput::notify(void* context) {
    chBSemSignalI(&static_cast<AudioPlaybackOutput*>(context)->semaphore_);
}
msg_t AudioPlaybackOutput::thread_fn(void* context) {
    static_cast<AudioPlaybackOutput*>(context)->run();
    return 0;
}

uint32_t AudioPlaybackOutput::free_stack_bytes() const {
#if CH_DBG_FILL_THREADS
    // Exclude the Thread control block; ChibiOS fills the remaining area with 0x55.
    const auto begin = reinterpret_cast<const uint8_t*>(worker_area) + sizeof(Thread);
    const auto end = reinterpret_cast<const uint8_t*>(worker_area) + sizeof(worker_area);
    const uint8_t* p = begin;
    while (p < end && *p == CH_STACK_FILL_VALUE) ++p;
    return p - begin;
#else
    return 0;
#endif
}

void AudioPlaybackOutput::run() {
    uint32_t last_completion = 0;
    systime_t last_activity = chTimeNow();
    while (true) {
        chBSemWaitTimeout(&semaphore_, MS2ST(100));
        chSysLock();
        const bool stop = stopping_;
        chSysUnlock();
        if (stop) break;
        dma::SyncToken token{};
        if (dma::sync_tx_token(token)) {
            const uint32_t start = DWT->CYCCNT;
            const uint32_t latency = start - token.irq_cycles;
            if (latency > diagnostics_.max_latency_cycles) diagnostics_.max_latency_cycles = latency;
            if (!fill_(context_, staging_, dma::sync_frames)) {
                dma::sync_tx_fault(Fault::Source);
            } else if (dma::sync_tx_submit(token, staging_)) {
                diagnostics_.generated_frames += dma::sync_frames;
            }
            const uint32_t elapsed = DWT->CYCCNT - start;
            diagnostics_.last_worker_cycles = elapsed;
            if (elapsed > diagnostics_.max_worker_cycles) diagnostics_.max_worker_cycles = elapsed;
        }
        const auto status = dma::sync_tx_status();
        if (status.completions != last_completion) {
            last_completion = status.completions;
            last_activity = chTimeNow();
        } else if (status.fault == Fault::None &&
                   chTimeNow() - last_activity > MS2ST(last_completion ? 10 : 1000)) {
            // Covers stopped clocks/no IRQs too; startup allows M0 to start I2S.
            dma::sync_tx_fault(Fault::Deadline);
        }
        if (dma::sync_tx_status().fault != Fault::None ||
            chTimeNow() - last_publish_ >= MS2ST(50)) publish();
    }
    diagnostics_.worker_stack_free_bytes = free_stack_bytes();
}

void AudioPlaybackOutput::publish() {
    const auto status = dma::sync_tx_status();
    diagnostics_.fault = static_cast<uint32_t>(status.fault);
    diagnostics_.first_halt = status.first_halt;
    if (status.fault != Fault::None) diagnostics_.running = 0;
    diagnostics_.completions = status.completions;
    diagnostics_.submissions = status.submissions;
    diagnostics_.descriptor = status.descriptor;
    for (size_t i = 0; i < dma::sync_descriptors; ++i) diagnostics_.generation[i] = status.generation[i];
    diagnostics_.missed_deadlines = status.missed_deadlines;
    diagnostics_.underruns = status.underruns;
    diagnostics_.ownership_errors = status.ownership_errors;
    diagnostics_.dma_errors = status.dma_errors;
    diagnostics_.irq_cycles = status.irq_cycles;
    diagnostics_.max_irq_interval_cycles = status.max_irq_interval_cycles;
    diagnostics_.max_halt_cycles = status.max_halt_cycles;
    diagnostics_.max_commit_cycles = status.max_commit_cycles;
    diagnostics_.max_copy_cycles = status.max_copy_cycles;
    diagnostics_.position_rejections = status.position_rejections;
    diagnostics_.position_lli = status.position_lli;
    diagnostics_.position_source = status.position_source;
    diagnostics_.position_control = status.position_control;
    diagnostics_.min_fifo_words = status.min_fifo_words;
    if (thread_) diagnostics_.worker_stack_free_bytes = free_stack_bytes();
    // Single writer: only this worker while alive, start before creation, stop after join.
    auto& target = published();
    const uint32_t sequence = target.sequence;
    target.sequence = sequence + 1;
    __DMB();
    const auto source = reinterpret_cast<const uint32_t*>(&diagnostics_);
    auto destination = reinterpret_cast<volatile uint32_t*>(&target);
    for (size_t i = 1; i < sizeof(Diagnostics) / 4; ++i) destination[i] = source[i];
    __DMB();
    target.sequence = sequence + 2;
    last_publish_ = chTimeNow();
}
}  // namespace audio::playback
