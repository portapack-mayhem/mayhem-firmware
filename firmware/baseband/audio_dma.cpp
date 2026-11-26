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

#include "audio_dma.hpp"

#include <cstdint>
#include <cstddef>
#include <array>
#include <cstring>

#include "hal.h"
#include "gpdma.hpp"
#include "tone_gen.hpp"
#include "i2s.hpp"
#include "hackrf_hal.hpp"

using namespace lpc43xx;

#include "portapack_dma.hpp"

namespace audio {
namespace dma {

ToneGen tone_gen{};

constexpr uint32_t gpdma_ahb_master_peripheral = 1;
constexpr uint32_t gpdma_ahb_master_memory = 0;
constexpr uint32_t gpdma_ahb_master_lli_fetch = 0;

constexpr uint32_t gpdma_rx_peripheral = 0x9; /* I2S0 DMA request 1 */
constexpr uint32_t gpdma_rx_src_peripheral = gpdma_rx_peripheral;
constexpr uint32_t gpdma_rx_dest_peripheral = gpdma_rx_peripheral;

constexpr uint32_t gpdma_tx_peripheral = 0xa; /* I2S0 DMA request 2 */
constexpr uint32_t gpdma_tx_src_peripheral = gpdma_tx_peripheral;
constexpr uint32_t gpdma_tx_dest_peripheral = gpdma_tx_peripheral;

constexpr gpdma::channel::LLIPointer lli_pointer(const void* lli) {
    return {
        .lm = gpdma_ahb_master_lli_fetch,
        .r = 0,
        .lli = reinterpret_cast<uint32_t>(lli),
    };
}

constexpr gpdma::channel::Control control_tx(const size_t transfer_bytes) {
    return {
        .transfersize = gpdma::buffer_words(transfer_bytes, 4),
        .sbsize = 4, /* Burst size: 32 */
        .dbsize = 4, /* Burst size: 32 */
        .swidth = 2, /* Source transfer width: word (32 bits) */
        .dwidth = 2, /* Destination transfer width: word (32 bits) */
        .s = gpdma_ahb_master_memory,
        .d = gpdma_ahb_master_peripheral,
        .si = 1,
        .di = 0,
        .prot1 = 0,
        .prot2 = 0,
        .prot3 = 0,
        .i = 1,
    };
}

constexpr gpdma::channel::Config config_tx() {
    return {
        .e = 0,
        .srcperipheral = gpdma_tx_src_peripheral,
        .destperipheral = gpdma_tx_dest_peripheral,
        .flowcntrl = gpdma::FlowControl::MemoryToPeripheral_DMAControl,
        .ie = 1,
        .itc = 1,
        .l = 0,
        .a = 0,
        .h = 0,
    };
}

constexpr gpdma::channel::Control control_rx(const size_t transfer_bytes) {
    return {
        .transfersize = gpdma::buffer_words(transfer_bytes, 4),
        .sbsize = 4, /* Burst size: 32 */
        .dbsize = 4, /* Burst size: 32 */
        .swidth = 2, /* Source transfer width: word (32 bits) */
        .dwidth = 2, /* Destination transfer width: word (32 bits) */
        .s = gpdma_ahb_master_peripheral,
        .d = gpdma_ahb_master_memory,
        .si = 0,
        .di = 1,
        .prot1 = 0,
        .prot2 = 0,
        .prot3 = 0,
        .i = 1,
    };
}

constexpr gpdma::channel::Config config_rx() {
    return {
        .e = 0,
        .srcperipheral = gpdma_rx_src_peripheral,
        .destperipheral = gpdma_rx_dest_peripheral,
        .flowcntrl = gpdma::FlowControl::PeripheralToMemory_DMAControl,
        .ie = 1,
        .itc = 1,
        .l = 0,
        .a = 0,
        .h = 0,
    };
}

/* TODO: Clean up terminology around "buffer", "transfer", "samples" */

constexpr size_t buffer_samples_log2n = 7;
constexpr size_t buffer_samples = (1 << buffer_samples_log2n);  // 2^7 = 128 byte circular DMA buffer
constexpr size_t transfers_per_buffer_log2n = 2;
constexpr size_t transfers_per_buffer = (1 << transfers_per_buffer_log2n);  // 2^2 = 4 transfer buffers in the circular buffer
constexpr size_t transfer_samples = buffer_samples / transfers_per_buffer;  // 128/4 = 32 samples in each transfer buffer
constexpr size_t transfers_mask = transfers_per_buffer - 1;

constexpr size_t buffer_bytes = buffer_samples * sizeof(sample_t);
constexpr size_t transfer_bytes = transfer_samples * sizeof(sample_t);

static std::array<sample_t, buffer_samples> buffer_tx;
static std::array<sample_t, buffer_samples> buffer_rx;

static std::array<gpdma::channel::LLI, transfers_per_buffer> lli_tx_loop;
static std::array<gpdma::channel::LLI, transfers_per_buffer> lli_rx_loop;

static constexpr auto& gpdma_channel_i2s0_tx = gpdma::channels[portapack::i2s0_tx_gpdma_channel_number];
static constexpr auto& gpdma_channel_i2s0_rx = gpdma::channels[portapack::i2s0_rx_gpdma_channel_number];

static volatile const gpdma::channel::LLI* tx_next_lli = nullptr;
static volatile const gpdma::channel::LLI* rx_next_lli = nullptr;

static bool single_tx_buffer = false;
static uint32_t beep_duration_downcounter = 0;

// This state is accessed only with the M4 kernel locked. No legacy caller opts in.
static SyncStatus sync_status{};
static SyncNotify sync_notify = nullptr;
static void* sync_context = nullptr;
static bool sync_owned = false, sync_running = false, sync_pending = false;
static uint32_t sync_primed = 0;
constexpr uint32_t sync_descriptor_cycles = hackrf::one::base_m4_clk_f / 1500;
constexpr uint32_t sync_halt_budget = hackrf::one::base_m4_clk_f / 100000;  // 10 us (lifecycle only)
static_assert(transfer_samples == sync_frames && transfers_per_buffer == sync_descriptors,
              "Synchronized ownership requires the existing four 32-frame blocks");
static_assert(sizeof(sample_t) == 4 && transfer_bytes == 128 && buffer_bytes == 512,
              "Continuous copy and pipeline accounting require PCM16 stereo");
constexpr uint32_t sync_commit_budget = hackrf::one::base_m4_clk_f / 100000;  // 10 us, no peripheral wait
// If current=j+1 and next=j+2, conservatively discard the entire current block.
// Two whole blocks still precede j. Reserve 16 frames for the 4-word DMA FIFO,
// 8-word I2S FIFO, shifter/in-flight word, and position-sampling uncertainty.
constexpr uint32_t sync_guard_frames = 2 * sync_frames - 16;
constexpr uint32_t sync_guard_cycles = (uint64_t{hackrf::one::base_m4_clk_f} * sync_guard_frames) / 48000;
static_assert(sync_guard_cycles >= 100 * sync_commit_budget, "Copy must fit far inside the ownership guard");

static void sync_fail(playback::Fault fault) {
    if (sync_status.fault == playback::Fault::None) {
        sync_status.fault = fault;
        if (fault == playback::Fault::Deadline) ++sync_status.missed_deadlines;
        if (fault == playback::Fault::Underrun) ++sync_status.underruns;
        if (fault == playback::Fault::Ownership) ++sync_status.ownership_errors;
        if (fault == playback::Fault::DMA) ++sync_status.dma_errors;
    }
    sync_running = false;
    i2s::i2s0::tx_mute();
    i2s::i2s0::tx_stop();
    gpdma_channel_i2s0_tx.disable();
    if (sync_notify) sync_notify(sync_context);
}

static int sync_next_index() {
    const auto address = reinterpret_cast<uintptr_t>(gpdma_channel_i2s0_tx.next_lli()) & ~uintptr_t{3};
    const auto begin = reinterpret_cast<uintptr_t>(lli_tx_loop.data());
    if (address < begin || address >= begin + sizeof(lli_tx_loop) ||
        (address - begin) % sizeof(gpdma::channel::LLI)) return -1;
    return (address - begin) / sizeof(gpdma::channel::LLI);
}

static void sync_complete() {
    if (!sync_running) return;
    const uint32_t now = DWT->CYCCNT;
    const uint32_t elapsed = now - sync_status.irq_cycles;
    if (sync_status.completions) {
        if (elapsed > sync_status.max_irq_interval_cycles) sync_status.max_irq_interval_cycles = elapsed;
        // An IRQ bit can coalesce: position alone cannot detect a whole lost lap.
        if (elapsed > sync_descriptor_cycles * 3 / 2) {
            sync_fail(playback::Fault::Deadline);
            return;
        }
    }
    const uint32_t completed = sync_status.completions & 3;
    if (sync_next_index() != int((completed + 2) & 3)) {
        ++sync_status.position_rejections;
        sync_status.position_lli = LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number].LLI;
        sync_status.position_source = LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number].SRCADDR;
        sync_status.position_control = LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number].CONTROL;
        sync_fail(playback::Fault::Ordering);
        return;
    }
    if (sync_pending) {
        // Require every refill before the next completion, well before reuse.
        sync_fail(playback::Fault::Underrun);
        return;
    }
    ++sync_status.completions;
    sync_status.descriptor = completed;
    ++sync_status.generation[completed];
    sync_status.irq_cycles = now;
    sync_pending = true;
    if (sync_notify) sync_notify(sync_context);
}

static void tx_transfer_complete() {
    tx_next_lli = gpdma_channel_i2s0_tx.next_lli();
    if (sync_owned) {
        sync_complete();
        return;
    }

    if (beep_duration_downcounter != 0)
        if (--beep_duration_downcounter == 0)
            beep_stop();
}

static void tx_error() {
    if (sync_owned) {
        sync_fail(playback::Fault::DMA);
        return;
    }
    disable();
}

static void rx_transfer_complete() {
    rx_next_lli = gpdma_channel_i2s0_rx.next_lli();
}

static void rx_error() {
    disable();
}

static void configure_tx() {
    const auto peripheral = reinterpret_cast<uint32_t>(&LPC_I2S0->TXFIFO);
    const auto control_value = control_tx(transfer_bytes);
    for (size_t i = 0; i < lli_tx_loop.size(); i++) {
        const auto memory = reinterpret_cast<uint32_t>(&buffer_tx[i * transfer_samples]);
        lli_tx_loop[i].srcaddr = memory;
        lli_tx_loop[i].destaddr = peripheral;
        lli_tx_loop[i].lli = lli_pointer(&lli_tx_loop[(i + 1) % lli_tx_loop.size()]);
        lli_tx_loop[i].control = control_value;
    }
}

static void configure_rx() {
    const auto peripheral = reinterpret_cast<uint32_t>(&LPC_I2S0->RXFIFO);
    const auto control_value = control_rx(transfer_bytes);
    for (size_t i = 0; i < lli_rx_loop.size(); i++) {
        const auto memory = reinterpret_cast<uint32_t>(&buffer_rx[i * transfer_samples]);
        lli_rx_loop[i].srcaddr = peripheral;
        lli_rx_loop[i].destaddr = memory;
        lli_rx_loop[i].lli = lli_pointer(&lli_rx_loop[(i + 1) % lli_rx_loop.size()]);
        lli_rx_loop[i].control = control_value;
    }
}

static void enable_tx() {
    const auto gpdma_config_tx = config_tx();
    gpdma_channel_i2s0_tx.configure(lli_tx_loop[0], gpdma_config_tx);
    gpdma_channel_i2s0_tx.enable();
}

static void enable_rx() {
    const auto gpdma_config_rx = config_rx();
    gpdma_channel_i2s0_rx.configure(lli_rx_loop[0], gpdma_config_rx);
    gpdma_channel_i2s0_rx.enable();
}

void init_audio_out() {
    gpdma_channel_i2s0_tx.set_handlers(tx_transfer_complete, tx_error);
    // LPC_GPDMA->SYNC |= (1 << gpdma_tx_peripheral);
    configure_tx();
    enable_tx();
}

void init_audio_in() {
    gpdma_channel_i2s0_rx.set_handlers(rx_transfer_complete, rx_error);
    // LPC_GPDMA->SYNC |= (1 << gpdma_rx_peripheral);
    configure_rx();
    enable_rx();
}

void disable() {
    gpdma_channel_i2s0_tx.disable();
    gpdma_channel_i2s0_rx.disable();
}

void shrink_tx_buffer(bool shrink) {
    single_tx_buffer = shrink;

    if (transfers_per_buffer == 1)
        return;

    if (single_tx_buffer)
        lli_tx_loop[0].lli = lli_pointer(&lli_tx_loop[0]);
    else
        lli_tx_loop[0].lli = lli_pointer(&lli_tx_loop[1]);
}

void beep_start(uint32_t freq, uint32_t sample_rate, uint32_t beep_duration_ms) {
    // Prevent divide-by-0
    if (freq == 0 || sample_rate == 0)
        return;

    // Fill entire buffer with sine waves
    tone_gen.configure_beep(freq, sample_rate);
    for (size_t i = 0; i < buffer_samples; i++)
        buffer_tx[i].left = buffer_tx[i].right = tone_gen.process_beep();

    // Try to adjust DMA transfer count to align with full sine waves for a better tone
    float samples_per_sine_wave = float(sample_rate) / freq;
    uint32_t sine_waves_per_buffer = buffer_samples / samples_per_sine_wave;
    size_t sample_count = (sine_waves_per_buffer == 0) ? buffer_samples : sine_waves_per_buffer * samples_per_sine_wave + 0.5;

    // Use single larger transfer buffer with sample count determined above
    lli_tx_loop[0].lli = lli_pointer(&lli_tx_loop[0]);
    lli_tx_loop[0].control = control_tx(sample_count * sizeof(sample_t));

    // Convert duration ms to number of buffers to send before stopping
    // NB: beep_duration_ms==0 means beep continuously until stopped
    uint32_t beep_interrupt_count = beep_duration_ms * sample_rate / (1000 * sample_count);
    if ((beep_duration_ms != 0) && (beep_interrupt_count == 0))
        beep_interrupt_count = 1;
    beep_duration_downcounter = beep_interrupt_count;
}

void beep_stop() {
    // Clear audio DMA buffer
    memset(&buffer_tx, 0, buffer_bytes);

    // Restore DMA linked list to use multiple smaller buffers
    lli_tx_loop[0].control = control_tx(transfer_bytes);
    if (!single_tx_buffer && (transfers_per_buffer > 1)) {
        lli_tx_loop[0].lli = lli_pointer(&lli_tx_loop[1]);
    }
}

// Halt drains any outstanding DMA burst before memory ownership is inspected.
// CPU interrupt masking by itself would NOT exclude a concurrent DMA read.
static void sync_halt_timeout(playback::HaltSite site, uint32_t elapsed, uint32_t config_before) {
    if (sync_status.fault == playback::Fault::None) {
        // Capture before sync_fail clears Enable and changes I2S STOP/MUTE.
        const uint32_t config_at_fault = LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number].CONFIG;
        const uint32_t dao = LPC_I2S0->DAO;
        const uint32_t state = LPC_I2S0->STATE;
        sync_status.first_halt = {site, elapsed, config_before, config_at_fault, dao, state};
    }
    sync_fail(playback::Fault::HaltTimeout);
}

static bool sync_halt(playback::HaltSite site, uint32_t* before_out = nullptr) {
    auto& config = LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number].CONFIG;
    const uint32_t config_before = config;
    if (before_out) *before_out = config_before;
    const uint32_t start = DWT->CYCCNT;
    config |= 1U << 18;
    while (config & (1U << 17)) {
        const uint32_t elapsed = DWT->CYCCNT - start;
        if (elapsed > sync_halt_budget) {
            sync_halt_timeout(site, elapsed, config_before);
            return false;
        }
    }
    __DSB();
    return true;
}


bool sync_tx_prepare(SyncNotify notify, void* context) {
    chSysLock();
    sync_owned = true;
    sync_running = sync_pending = false;
    sync_notify = notify;
    sync_context = context;
    sync_status = {};
    sync_status.min_fifo_words = 8;
    sync_primed = 0;
    // Entry/exit may discard old payload: I2S is stopped, so do not wait for
    // an inherited DMA FIFO to drain into a stopped peripheral.
    gpdma_channel_i2s0_tx.disable();
    if (!sync_halt(playback::HaltSite::PrepareWait)) {
        chSysUnlock();
        return false;
    }
    gpdma_channel_i2s0_tx.clear_interrupts();
    single_tx_buffer = false;
    beep_duration_downcounter = 0;
    tx_next_lli = nullptr;
    i2s::i2s0::tx_mute();
    i2s::i2s0::tx_stop();
    LPC_I2S0->DAO |= 1U << 4;  // Flush inherited I2S TX FIFO while stopped.
    __DSB();
    LPC_I2S0->DAO &= ~(1U << 4);
    configure_tx();
    // Single-word bursts limit payload prefetch; legacy configure_tx() stays unchanged.
    for (auto& lli : lli_tx_loop) lli.control &= ~((7U << 12) | (7U << 15));
    memset(buffer_tx.data(), 0, buffer_bytes);
    gpdma_channel_i2s0_tx.set_handlers(tx_transfer_complete, tx_error);
    chSysUnlock();
    return true;
}

bool sync_tx_prime(size_t descriptor, const sample_t* samples) {
    chSysLock();
    const bool valid = sync_owned && !sync_running && sync_status.fault == playback::Fault::None &&
                       descriptor < sync_descriptors && samples && !gpdma_channel_i2s0_tx.is_enabled();
    if (valid) {
        memcpy(&buffer_tx[descriptor * transfer_samples], samples, transfer_bytes);
        sync_primed |= 1U << descriptor;
    } else
        sync_fail(playback::Fault::Ownership);
    chSysUnlock();
    return valid;
}

bool sync_tx_start() {
    chSysLock();
    const bool valid = sync_owned && !sync_running && sync_primed == 15 &&
                       sync_status.fault == playback::Fault::None;
    if (valid) {
        sync_running = true;
        __DMB();
        enable_tx();  // configure() clears the previous HALT bit.
    } else
        sync_fail(playback::Fault::Ownership);
    chSysUnlock();
    return valid;
}

bool sync_tx_token(SyncToken& token) {
    chSysLock();
    const bool ready = sync_running && sync_pending;
    if (ready) token = {sync_status.descriptor, sync_status.generation[sync_status.descriptor], sync_status.irq_cycles};
    chSysUnlock();
    return ready;
}

// Live channel registers are observations, not a hardware ownership flag. Read
// them twice without progress; a boundary or an unsettled prefetch is rejected.
// There are exactly two attempts, never a wait for hardware to become idle.
struct SyncPosition {
    uint32_t config, lli, source, control, sampled_cycles;
};
static bool sync_read_position(SyncPosition& position) {
    auto& channel = LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number];
    constexpr uint32_t config_mask = (1U << 18) | 1U;  // Halt and Enable, NOT Active
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        const uint32_t start = DWT->CYCCNT;
        const uint32_t config = channel.CONFIG;
        const uint32_t lli = channel.LLI;
        const uint32_t source = channel.SRCADDR;
        const uint32_t control = channel.CONTROL;
        __DMB();
        position.config = channel.CONFIG;
        position.lli = channel.LLI;
        position.source = channel.SRCADDR;
        position.control = channel.CONTROL;
        position.sampled_cycles = DWT->CYCCNT;
        if (((config ^ position.config) & config_mask) == 0 &&
            lli == position.lli && source == position.source && control == position.control &&
            position.sampled_cycles - start <= sync_commit_budget) return true;
    }
    return false;
}

static bool sync_position_valid(const SyncPosition& position, uint32_t retired) {
    constexpr uint32_t config_mask = (1U << 18) | 1U;
    if ((position.config & config_mask) != 1U) return false;  // Enabled, not halted; Active may be 1.
    const uint32_t current = (retired + 1) & 3;
    const uint32_t next = (retired + 2) & 3;
    if (position.lli != reinterpret_cast<uint32_t>(&lli_tx_loop[next])) return false;
    const uint32_t begin = lli_tx_loop[current].srcaddr;
    // Exclude the one-past-end address, zero-count/reload windows and malformed widths.
    if (position.source < begin || position.source >= begin + transfer_bytes ||
        (position.source - begin) % sizeof(sample_t)) return false;
    const uint32_t count = position.control & 0xfff;
    return count >= 1 && count <= transfer_samples &&
           (position.control & ~0xfffU) == (lli_tx_loop[current].control & ~0xfffU);
}

static void sync_record_position(const SyncPosition& position) {
    sync_status.position_lli = position.lli;
    sync_status.position_source = position.source;
    sync_status.position_control = position.control;
}

static void sync_continuous_fault(playback::Fault fault, playback::HaltSite site, uint32_t elapsed, uint32_t config_before) {
    if (sync_status.fault == playback::Fault::None) {
        if (fault == playback::Fault::Position) ++sync_status.position_rejections;
        // Reuse the first-fault register record; no Halt is requested here.
        sync_status.first_halt = {site, elapsed, config_before,
                                  LPC_GPDMA->CH[portapack::i2s0_tx_gpdma_channel_number].CONFIG,
                                  LPC_I2S0->DAO, LPC_I2S0->STATE};
    }
    sync_fail(fault);
}

bool sync_tx_submit(const SyncToken& token, const sample_t* samples) {
    chSysLock();
    const uint32_t start = DWT->CYCCNT;
    if (!sync_running || !sync_pending || !samples || token.descriptor >= sync_descriptors ||
        token.descriptor != sync_status.descriptor || token.generation != sync_status.generation[token.descriptor]) {
        sync_fail(playback::Fault::Ownership);
        chSysUnlock();
        return false;
    }
    SyncPosition before{};
    const bool stable = sync_read_position(before);
    sync_record_position(before);
    if (!stable || !sync_position_valid(before, token.descriptor)) {
        sync_continuous_fault(playback::Fault::Position, playback::HaltSite::ContinuousPrecheck,
                              DWT->CYCCNT - start, before.config);
        chSysUnlock();
        return false;
    }
    // Reject delayed/coalesced notifications. Age is measured AFTER the live snapshot.
    const uint32_t checked = DWT->CYCCNT;
    if (checked - token.irq_cycles > sync_descriptor_cycles / 2 ||
        checked - start > sync_commit_budget ||
        checked - before.sampled_cycles + sync_commit_budget >= sync_guard_cycles) {
        sync_continuous_fault(playback::Fault::Deadline, playback::HaltSite::ContinuousPrecheck,
                              checked - start, before.config);
        chSysUnlock();
        return false;
    }
    const uint32_t fifo_words = (LPC_I2S0->STATE >> 16) & 15;
    if (fifo_words < sync_status.min_fifo_words) sync_status.min_fifo_words = fifo_words;
    if (fifo_words < 2) {
        sync_fail(playback::Fault::Underrun);
        chSysUnlock();
        return false;
    }
    const uint32_t copy_start = DWT->CYCCNT;
    __DMB();
    // Fixed 32 loads/stores from local SRAM. Volatile stores prevent conversion to
    // a general libc memcpy; no allocation, callbacks, FP, locks or waits in the copy.
    // This is a bounded-real-time contract, not exclusion against an arbitrary NMI,
    // debugger stop or unbounded bus stall. Postchecks cannot undo such a violation.
    volatile sample_t* destination = &buffer_tx[token.descriptor * transfer_samples];
    for (size_t i = 0; i < transfer_samples; ++i) destination[i].raw = samples[i].raw;
    __DSB();  // Publish all PCM writes before recording a successful generation.
    const uint32_t copy_cycles = DWT->CYCCNT - copy_start;
    if (copy_cycles > sync_status.max_copy_cycles) sync_status.max_copy_cycles = copy_cycles;
    SyncPosition after{};
    const bool after_stable = sync_read_position(after);
    sync_record_position(after);
    const bool after_valid = after_stable && sync_position_valid(after, token.descriptor);
    const uint32_t elapsed = DWT->CYCCNT - start;
    if (elapsed > sync_status.max_commit_cycles) sync_status.max_commit_cycles = elapsed;
    if (elapsed > sync_commit_budget) {
        sync_continuous_fault(playback::Fault::CommitBudget, playback::HaltSite::ContinuousCommit,
                              elapsed, before.config);
        chSysUnlock();
        return false;
    }
    if (!after_valid) {
        sync_continuous_fault(playback::Fault::Position, playback::HaltSite::ContinuousPostcheck,
                              elapsed, before.config);
        chSysUnlock();
        return false;
    }
    ++sync_status.submissions;
    sync_pending = false;
    chSysUnlock();
    return true;
}


void sync_tx_fault(playback::Fault fault) {
    chSysLock();
    sync_fail(fault);
    chSysUnlock();
}

SyncStatus sync_tx_status() {
    chSysLock();
    const auto result = sync_status;
    chSysUnlock();
    return result;
}

void sync_tx_stop() {
    chSysLock();
    sync_running = false;
    gpdma_channel_i2s0_tx.disable();
    sync_halt(playback::HaltSite::StopWait);
    gpdma_channel_i2s0_tx.clear_interrupts();
    sync_notify = nullptr;
    sync_context = nullptr;
    sync_pending = sync_owned = false;
    chSysUnlock();
}

buffer_t tx_empty_buffer() {
    const auto next_lli = tx_next_lli;
    if (next_lli) {
        const size_t next_index = next_lli - &lli_tx_loop[0];
        const size_t free_index = (single_tx_buffer) ? 0 : (next_index + transfers_per_buffer - 2) & transfers_mask;
        return {reinterpret_cast<sample_t*>(lli_tx_loop[free_index].srcaddr), transfer_samples};
    } else {
        return {nullptr, 0};
    }
}

buffer_t rx_empty_buffer() {
    const auto next_lli = rx_next_lli;
    if (next_lli) {
        const size_t next_index = next_lli - &lli_rx_loop[0];
        const size_t free_index = (next_index + transfers_per_buffer - 2) & transfers_mask;
        return {reinterpret_cast<sample_t*>(lli_rx_loop[free_index].destaddr), transfer_samples};
    } else {
        return {nullptr, 0};
    }
}

} /* namespace dma */
} /* namespace audio */
