/*
 * Copyright (C) 2026 zxkmm
 * Copyright (C) 2026 gullradriel, Nilorea Studio Inc.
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

#include "spec_an_sweep.hpp"

#include "baseband_api.hpp"
#include "operacake_manager.hpp"
#include "portapack.hpp"
#include "radio.hpp"
#include "receiver_model.hpp"

#include <algorithm>

using namespace portapack;

namespace spec_an {

namespace {

/* Ascending. Narrow spans take the lowest rate that covers them in one tune:
 * finer bins for the same FFT size and a narrower anti-alias filter. */
constexpr uint32_t kSampleRates[] = {2'500'000, 5'000'000, 10'000'000, 20'000'000};

/* A request or reply lost on the way would stall the sweep. */
constexpr systime_t kReissueTicks = 250;

/* The M0 handles the M4's replies until its queue is empty, before anything
 * else: input, frame sync, drawing. Unpaced, each reply asks for the next
 * capture at once, so the replies keep coming and the UI lags (each retune
 * costs the M0 time) or freezes outright (a single tune range repeats the
 * same capture every DMA buffer and the queue never empties). So a sweep
 * may (Params::frame_paced) only issue requests during the first part of
 * each display frame, sweep after sweep, and the rest of the frame is left
 * to the UI. */
constexpr systime_t kFrameBudgetTicks = 8;

/* Shared by every Sweep, so a generation is not reused within a boot: replies
 * still queued when an app closes cannot pass for the next app's. */
uint16_t last_gen = 0;

inline void compiler_barrier() {
    __asm__ volatile("" ::: "memory");
}

}  // namespace

void Sweep::compute_plan() {
    const auto layout = params_.layout;
    const uint64_t span = params_.span;
    const uint32_t points = std::clamp<uint32_t>(params_.points, 2, kPoints);
    /* Display points sit at start + x * span / (P - 1); each one owns the
     * frequencies half a point either side of it. */
    const uint64_t coverage = span + span / (points - 1);

    /* One tune covers layout_count(N) / N of fs, whatever N is. */
    uint32_t fs = kSampleRates[3];
    for (const uint32_t rate : kSampleRates) {
        const uint64_t capacity = static_cast<uint64_t>(rate) * layout_count(layout, 256) / 256;
        if (capacity >= coverage + coverage / 32) {
            fs = rate;
            break;
        }
    }

    uint8_t log2n = kMaxFftLog2;
    if (params_.rbw_idx == 0) {
        /* Auto RBW: the coarsest FFT whose bins are no wider than a point. */
        for (uint8_t l = kMinFftLog2; l <= kMaxFftLog2; l++) {
            if (static_cast<uint64_t>(fs) * (points - 1) <= (span << l)) {
                log2n = l;
                break;
            }
        }
    } else {
        log2n = std::clamp<uint8_t>(7 + params_.rbw_idx, kMinFftLog2, kMaxFftLog2);
    }

    const uint32_t n = 1u << log2n;
    const uint32_t k_max = layout_count(layout, n);
    /* +3: interpolation needs a bin either side of the outermost points. */
    const uint64_t bins_needed = (coverage * n + fs - 1) / fs + 3;
    const uint32_t slices = static_cast<uint32_t>((bins_needed + k_max - 1) / k_max);
    const uint32_t k = static_cast<uint32_t>((bins_needed + slices - 1) / slices);

    plan_.fs = fs;
    plan_.log2n = log2n;
    plan_.avg = std::max<uint16_t>(params_.avg, 1);
    plan_.bin_first = static_cast<int16_t>(layout_first(layout, n));
    plan_.bins_per_slice = static_cast<uint16_t>(k);
    plan_.slices = static_cast<uint16_t>(std::min<uint32_t>(slices, 65535));
    plan_.f_bin0 = static_cast<int64_t>(params_.start) - static_cast<int64_t>(span / (2 * (points - 1)));
    plan_.filter_bw = (fs / 4) * 3;
    plan_.rbw_hz = static_cast<uint32_t>(static_cast<uint64_t>(fs) * window_enbw_centibins(params_.window) / (100ULL * n));
    /* One DMA buffer straddles the retune, then whole buffers for settling. */
    plan_.settle_bufs = static_cast<uint8_t>(1 + (static_cast<uint64_t>(params_.settle_us) * fs + kDmaBufferSamples * 1'000'000ULL - 1) / (kDmaBufferSamples * 1'000'000ULL));
}

void Sweep::start(const Params& params) {
    params_ = params;
    params_.points = std::clamp<uint16_t>(params_.points, 2, kPoints);
    params_.span = std::max<uint64_t>(params_.span, 1);
    compute_plan();

    /* The Upper layout tunes below the range. Near 0 Hz the tuner cannot
     * follow, so start the points where the first tune can be honoured. A
     * narrower span never needs a higher rate, so one replan settles it. */
    const int64_t lo = raw_slice_lo(0);
    if (params_.raise_start && lo < 0 && static_cast<uint64_t>(-lo) < params_.span) {
        params_.start += static_cast<uint64_t>(-lo);
        params_.span -= static_cast<uint64_t>(-lo);
        compute_plan();
    }

    if (plan_.fs != cur_fs_) {
        receiver_model.set_sampling_rate(plan_.fs);
        cur_fs_ = plan_.fs;
    }
    if (plan_.filter_bw != cur_filter_) {
        receiver_model.set_baseband_bandwidth(plan_.filter_bw);
        cur_filter_ = plan_.filter_bw;
    }

    gen_ = ++last_gen;
    const SpecAnConfigMessage message{
        &shared_,
        plan_.fs,
        gen_,
        plan_.log2n,
        plan_.avg,
        plan_.bin_first,
        plan_.bins_per_slice,
        plan_.slices,
        static_cast<uint64_t>(plan_.fs) * (params_.points - 1),
        params_.span << plan_.log2n,
        params_.window,
        params_.detector};
    baseband::set_spec_an_config(message);

    resume();
}

void Sweep::resume() {
    sweep_++;
    slice_ = 0;
    sweeping_ = true;
    reply_next_ = 0;
    done_sweep_ = sweep_ - 1;  // nothing of sweep_ - 1 is left to read
    frame_at_ = chTimeNow();
    issue(0, true);
}

uint64_t Sweep::point_freq(uint32_t x) const {
    return params_.start + static_cast<uint64_t>(x) * params_.span / (params_.points - 1);
}

uint8_t Sweep::power(int16_t cdb) const {
    const int32_t v = (static_cast<int32_t>(cdb) - kPowerFloorCdb) / 20;
    return static_cast<uint8_t>(std::clamp<int32_t>(v, 0, 255));
}

int64_t Sweep::raw_slice_lo(uint16_t slice) const {
    const int64_t bins = static_cast<int64_t>(slice) * plan_.bins_per_slice - plan_.bin_first;
    return plan_.f_bin0 + ((bins * plan_.fs) >> plan_.log2n);
}

int64_t Sweep::slice_lo(uint16_t slice) const {
    return std::clamp<int64_t>(raw_slice_lo(slice), 0, kMaxSweepFreq);
}

/* Middle of the bins taken from a slice. The LO is outside of them in the Upper layout. */
uint64_t Sweep::slice_centre(uint16_t slice) const {
    const int64_t bins = static_cast<int64_t>(slice) * plan_.bins_per_slice + plan_.bins_per_slice / 2;
    return std::clamp<int64_t>(plan_.f_bin0 + ((bins * plan_.fs) >> plan_.log2n), 0, kMaxSweepFreq);
}

void Sweep::request(uint16_t slice, bool retune) {
    if (!params_.frame_paced || chTimeNow() - frame_at_ < kFrameBudgetTicks)
        issue(slice, retune);
    else
        defer(retune);
}

void Sweep::defer(bool retune) {
    deferred_ = true;
    deferred_retune_ = retune;
}

void Sweep::issue(uint16_t slice, bool retune) {
    deferred_ = false;
    if (retune) {
        operacake::OperaCakeManager::instance().on_frequency_changed(slice_centre(slice), rf::Direction::Receive);
        radio::set_tuning_frequency(slice_lo(slice));
    }
    shared_.req_slice = slice;
    shared_.req_sweep = sweep_;
    shared_.req_settle = retune ? plan_.settle_bufs : 0;
    compiler_barrier();
    shared_.req_seq = ++seq_;
    issued_at_ = chTimeNow();
}

void Sweep::on_captured(const SpecAnCapturedMessage& message) {
    if (message.gen != gen_ || message.seq != seq_ || !sweeping_) return;

    /* The M4 has its samples: retune now, it FFTs while we do. */
    if (slice_ + 1u < plan_.slices) {
        slice_++;
        request(slice_, true);
    } else if (params_.continuous) {
        sweep_++;
        slice_ = 0;
        if (start_ready())
            request(0, plan_.slices > 1);
        else
            defer(plan_.slices > 1);  // accept() or on_frame() issues it
    } else {
        sweeping_ = false;
    }
}

bool Sweep::start_ready() const {
    /* pix is double buffered by sweep: sweep_ overwrites the points of
     * sweep_ - 2, whose last slice the M0 may not have read yet when the
     * next sweep could start (its reply can queue behind the capture of
     * sweep_ - 1). */
    if (!params_.wait_for_read) return true;
    return static_cast<uint8_t>(sweep_ - done_sweep_ - 1) < 2;
}

const int16_t* Sweep::accept(const SpecAnSliceMessage& message) {
    if (message.gen != gen_) return nullptr;

    /* A sweep start waiting for the points of an earlier accept(): its
     * caller is done with them by now. */
    if (sweeping_ && deferred_ && slice_ == 0 && start_ready())
        request(0, deferred_retune_);

    /* A timed out request that the M4 had in fact captured gets answered
     * twice; the M4 replays the same points, so drop the repeat. */
    const uint32_t id = (static_cast<uint32_t>(message.sweep) << 16) | message.slice;
    if (id == last_reply_) return nullptr;
    last_reply_ = id;

    /* Slices reply in order: a gap means one was dropped. */
    if (message.slice == 0) {
        reply_sweep_ = message.sweep;
        sweep_complete_ = true;
    } else if (message.sweep != reply_sweep_ || message.slice != reply_next_) {
        sweep_complete_ = false;
    }
    reply_next_ = message.slice + 1;
    if (message.last)
        done_sweep_ = message.sweep;

    return shared_.pix[message.sweep & 1];
}

void Sweep::on_frame() {
    frame_at_ = chTimeNow();
    if (!sweeping_) return;

    /* A start still waiting for a last slice is issued by the accept()
     * after that one, or here once ready. Not before: that reply may have
     * been queued since the M0 last read the queue. If it was lost, the
     * next last slice makes the start ready, else the reissue below. */
    if (deferred_ && (slice_ != 0 || start_ready()))
        issue(slice_, deferred_retune_);
    else if (frame_at_ - issued_at_ > kReissueTicks)
        issue(slice_, true);
}

} /* namespace spec_an */
