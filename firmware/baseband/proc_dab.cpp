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

#include "proc_dab.hpp"

#include "audio_dma.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstring>

namespace {

inline uint32_t sample_power(int32_t i, int32_t q) {
    return static_cast<uint32_t>(i * i + q * q) >> 4;
}
constexpr uint32_t kQuietRatio = 4;

/* The envelope uses one sample in kPowerDecim. Block and reference are built
 * the same way, so the ratio the detector tests is unchanged. */
constexpr size_t kPowerDecim = 4;

/* Samples the symbol phase starts after the null detector fires; 96 measured
 * best, 640 and up lose the guard. */
constexpr uint32_t kStartOffset = 96;

/* Samples the early-late gate moves the grid per frame: large enough to close
 * the null detector's error before the next re-acquisition, small enough not
 * to jitter around the correlation peak once there. */
constexpr int32_t kTimingStep = 16;

/* |acc| / n in thousandths, saturated at `limit`: an r4 accumulator as
 * published. */
uint32_t r4_milli(float re, float im, uint32_t n, uint32_t limit) {
    const float r4 = __builtin_sqrtf(re * re + im * im) / static_cast<float>(n);
    const uint32_t scaled = static_cast<uint32_t>(r4 * 1000.0f);
    return scaled > limit ? limit : scaled;
}

inline void barrier() {
    __asm__ volatile("" ::: "memory");
}

} /* namespace */

namespace {
/* floor(n / d) for a quotient known to be below 2^bits, by restoring division:
 * libgcc's 64-bit divide would cost ~750 bytes of the code bank. */
uint32_t udiv64_small(uint64_t n, uint64_t d, unsigned bits) {
    uint32_t q = 0;
    for (unsigned b = bits; b-- > 0;) {
        if (n >= (d << b)) {
            n -= d << b;
            q |= 1u << b;
        }
    }
    return q;
}

/* The audio DMA interrupt's view of the processor. */
dab::AudioRing* volatile audio_ring_isr = nullptr;

void audio_ring_refill(audio::sample_t* p, size_t count) {
    dab::AudioRing* const ring = audio_ring_isr;
    if (ring == nullptr)
        return;
    static_assert(sizeof(audio::sample_t) == sizeof(uint32_t), "packed stereo frame");
    ring->render(reinterpret_cast<uint32_t*>(p), count);
}

/* The AAC decoder runs here, so the stack is the baseband thread's size. */
WORKING_AREA(dab_worker_wa, 4096);

msg_t dab_worker_main(void* arg) {
    static_cast<DabProcessor*>(arg)->worker_run();
    return 0;
}
}  // namespace

DabProcessor::DabProcessor() {
    audio_ring_.attach(aac_pcm_.data());
    audio_ring_isr = &audio_ring_;
    audio::dma::set_tx_refill(audio_ring_refill);
    chBSemInit(&worker_sem_, TRUE);
    /* Below the event thread too: on_message() must not wait for decoding. */
    worker_thread_ = chThdCreateStatic(dab_worker_wa, sizeof(dab_worker_wa), NORMALPRIO - 10, dab_worker_main, this);
    baseband_thread.start();
    rssi_thread.start();
}

DabProcessor::~DabProcessor() {
    audio::dma::set_tx_refill(nullptr);
    audio_ring_isr = nullptr;
    worker_stop_ = true;
    chBSemSignal(&worker_sem_);
    if (worker_thread_ != nullptr)
        chThdWait(worker_thread_);
}

void DabProcessor::execute(const buffer_c8_t& buffer) {
    if (pending_config_valid_) {
        pending_config_valid_ = false;
        const PendingConfig config = pending_config_;
        apply_configure(config);
    }

    execute_fast(buffer);

    /* Once a transfer: new jobs, and an audio slot the interrupt may have freed. */
    chBSemSignal(&worker_sem_);
}

bool DabProcessor::push_job(const Job& job) {
    const uint32_t head = jobs_head_;
    if (head - jobs_tail_ >= kJobs)
        return false;
    jobs_[head & (kJobs - 1)] = job;
    barrier();
    jobs_head_ = head + 1;
    return true;
}

/* Copies symbol_'s transform window into a free slot that `refs` jobs will
 * read; kNoSlot when the worker holds them all. */
uint8_t DabProcessor::claim_slot(uint8_t refs) {
    for (size_t k = 0; k < kSlots; k++) {
        if (slot_refs_[k] != 0)
            continue;
        std::memcpy(slots_[k].data(), &symbol_[kWindowStart], sizeof(slots_[k]));
        barrier();
        slot_refs_[k] = refs;
        return static_cast<uint8_t>(k);
    }
    return kNoSlot;
}

void DabProcessor::release_slot(uint8_t slot) {
    barrier();
    slot_refs_[slot] = static_cast<uint8_t>(slot_refs_[slot] - 1);
}

/* Runs in the EventDispatcher thread, which execute() (BasebandThread, higher
 * priority) preempts at every DMA transfer: changing the subchannel state here
 * could be seen half done. So only latch it; execute() applies it between
 * buffers. The flag is cleared before the copy, so execute() never reads a
 * half-written one, and execute() cannot be preempted by this thread. */
void DabProcessor::on_message(const Message* const message) {
    if (message->id != Message::ID::DabConfigure)
        return;

    const auto* config = static_cast<const DabConfigureMessage*>(message);
    pending_config_valid_ = false;
    barrier();
    pending_config_.start_cu = config->start_cu;
    pending_config_.size_cu = config->size_cu;
    pending_config_.protection_level = config->protection_level;
    pending_config_.protection_option_b = config->protection_option_b;
    pending_config_.is_dab_plus = config->is_dab_plus;
    pending_config_.carrier_hz = config->carrier_hz;
    barrier();
    pending_config_valid_ = true;
}

namespace {
/* Whether the chain can carry the subchannel, decided the same way on both
 * threads: refused rather than overrun a buffer or the decoder's bound. */
bool subchannel_supported(uint16_t start_cu, uint16_t size_cu, bool dab_plus, const dab::MscSchedule& schedule, size_t max_mother_bits) {
    return size_cu > 0 && schedule.valid &&
           dab::subchannel_placement_ok(start_cu, size_cu) &&
           static_cast<size_t>(size_cu) * 64 <= dab::kMaxCodedBitsPerCif &&
           schedule.payload_bits <= dab::kViterbiMaxPayloadBits &&
           schedule.mother_bits <= max_mother_bits &&
           (!dab_plus || dab::SuperframeAssembler::accepts(schedule.payload_bits / 8));
}

dab::MscSchedule schedule_for(uint16_t size_cu, uint8_t level, bool option_b) {
    dab::ProtectionProfile profile{};
    profile.kind = dab::ProtectionKind::Eep;
    profile.level = level;
    profile.option_b = option_b;
    return dab::msc_schedule(size_cu, profile);
}
}  // namespace

void DabProcessor::apply_configure(const PendingConfig& config) {
    if (config.carrier_hz != 0)
        drift_per_hz_ = static_cast<float>(kSamplesPerFrame) / static_cast<float>(config.carrier_hz);

    const bool was_on = msc_on_;
    msc_on_ = false;
    msc_wanted_ = dab::FrameSymbolMask{};
    if (config.size_cu > 0) {
        const auto schedule = schedule_for(config.size_cu, config.protection_level, config.protection_option_b);
        if (subchannel_supported(config.start_cu, config.size_cu, config.is_dab_plus, schedule, kMaxMotherBits)) {
            msc_on_ = true;
            msc_wanted_ = dab::subchannel_symbols(config.start_cu, config.size_cu);
        }
    }

    Job job{};
    job.kind = JobKind::Configure;
    job.config = config;
    push_job(job);

    /* A selection does not restart acquisition: the grid is unrelated, and
     * re-acquiring costs a couple of hundred frames. A release does: ui_dab
     * sends one only once the lock is gone, and the dead grid would free-run
     * until the periodic re-hunt. */
    if (was_on && config.size_cu == 0)
        restart_acquisition();
}

void DabProcessor::restart_acquisition(bool rehunt) {
    state_ = State::Searching;
    block_power_ = 0;
    block_fill_ = 0;
    /* Keep block_history_, window_power_ and the reference: they describe the
     * signal, not the frame, and rebuilding them costs a null. */
    symbol_fill_ = 0;
    symbol_index_ = 0;
    idle_samples_ = 0;
    preroll_write_ = 0;
    /* Re-prime the frequency estimate: the corrector's reset clears only the
     * rotator, so a re-hunt would keep applying the offset the previous grid
     * settled on, and guard_quality_ is a magnitude, blind to a bad prime. */
    corrector_primed_ = false;
    corrector_offset_ = 0.0f;
    /* Also timing_adjust_ (Sync zeroes only the total) and the frame-long
     * frequency accumulator. */
    timing_adjust_ = 0;
    timing_total_ = 0;
    freq_acc_re_ = 0;
    freq_acc_im_ = 0;
    freq_acc_n_ = 0;
    prs_frame_ = 0;
    /* A correlation still on its way belongs to the old grid. */
    ++grid_epoch_;
    /* Not frames_since_fib_: keep-lock wants it below kFramesBeforeRehunt, so
     * zeroing it would hold a fresh grid on r4 alone, the misnumbered grid
     * kFibHuntFrames exists to catch. */

    Job job{};
    job.kind = JobKind::Reset;
    job.flags = rehunt ? kJobRehunt : 0;
    push_job(job);
}

bool DabProcessor::consume_power_block(uint32_t block) {
    window_power_ -= block_history_[history_write_];
    block_history_[history_write_] = block;
    window_power_ += block;

    history_write_ = history_write_ + 1;
    if (history_write_ >= kNullWindowBlocks) {
        history_write_ = 0;
        window_filled_ = true;
    }

    /* The reference must average over frames: a shift of 12 spans ~1.3 frames
     * of power blocks, so the null (41 blocks a frame) barely moves it, where a
     * short one would track the null down and never fire. */
    /* Same IIR, accumulated at full precision: `window_power_ >> 12` is zero
     * for any window under 4,096, which pins the reference at 1. */
    reference_acc_ = reference_acc_ - (reference_acc_ >> 12) + window_power_;
    reference_power_ = static_cast<uint32_t>(reference_acc_ >> 12);
    if (reference_power_ == 0)
        reference_power_ = 1;

    if (!window_filled_)
        return false;

    /* Deepest point of the frame so far: the null's depth. */
    if (window_power_ < frame_dip_window_) {
        frame_dip_window_ = window_power_;
        frame_dip_reference_ = reference_power_;
    }

    return window_power_ * kQuietRatio < reference_power_;
}

void DabProcessor::execute_fast(const buffer_c8_t& buffer) {
    size_t i = 0;

    while (i < buffer.count) {
        if (state_ != State::Symbols) {
            /* Hunting: accumulate the envelope over a chunk and enter the
             * state machine only when a power block completes. */
            size_t n = buffer.count - i;
            const size_t block_room = kPowerBlock - block_fill_;
            if (n > block_room)
                n = block_room;

            const complex8_t* __restrict src = &buffer.p[i];
            uint32_t power = block_power_;
            size_t phase = block_fill_ % kPowerDecim;

            for (size_t k = 0; k < n; k++) {
                if (phase == 0)
                    power += sample_power(src[k].real(), src[k].imag());
                if (++phase == kPowerDecim)
                    phase = 0;
            }

            block_power_ = power;
            block_fill_ += n;
            idle_samples_ += n;
            if (null_remaining_ > 0)
                null_remaining_ = null_remaining_ > n ? null_remaining_ - n : 0;

            /* The pre-roll matters only when the symbol phase starts, so keep
             * just the tail of the chunk. */
            const size_t keep = n < kPreRollSamples ? n : kPreRollSamples;
            for (size_t k = 0; k < keep; k++) {
                const auto& sm = src[n - keep + k];
                preroll_[preroll_write_] = dab::Iq8{sm.real(), sm.imag()};
                preroll_write_ = (preroll_write_ + 1) % kPreRollSamples;
            }

            i += n;

            if (block_fill_ >= kPowerBlock) {
                const bool quiet = consume_power_block(block_power_);
                block_power_ = 0;
                block_fill_ = 0;
                on_power_block(quiet);
            }

            if (state_ != State::Symbols && idle_samples_ >= kSamplesPerFrame) {
                idle_samples_ = 0;
                Job job{};
                job.kind = JobKind::Status;
                push_job(job);
                fic_duty_ = 0;
            }

            continue;
        }

        /* Chunk bounded by the buffer, the symbol and the next power block. */
        size_t n = buffer.count - i;
        const size_t symbol_room = dab::kSymbolSamples - symbol_fill_;
        if (n > symbol_room)
            n = symbol_room;
        const size_t block_room = kPowerBlock - block_fill_;
        if (n > block_room)
            n = block_room;

        const complex8_t* __restrict src = &buffer.p[i];

        /* The envelope keeps running inside symbols: hunting-only, it would see
         * little but the null and drag the reference down. Its samples sit at
         * multiples of kPowerDecim within the block, and a chunk never crosses
         * a block, so they get their own loop. */
        uint32_t power = block_power_;
        {
            const size_t first = (kPowerDecim - (block_fill_ % kPowerDecim)) % kPowerDecim;
            for (size_t kk = first; kk < n; kk += kPowerDecim)
                power += sample_power(src[kk].real() >> kInputShift, src[kk].imag() >> kInputShift);
        }

        static_assert(sizeof(dab::Iq8) == sizeof(complex8_t) && kInputShift == 0,
                      "symbol_ holds the front end's samples as they come");
        std::memcpy(static_cast<void*>(&symbol_[symbol_fill_]), src, n * sizeof(complex8_t));

        block_power_ = power;
        block_fill_ += n;
        symbol_fill_ += n;
        idle_samples_ += n;
        i += n;

        if (block_fill_ >= kPowerBlock) {
            /* The verdict matters only while hunting. */
            (void)consume_power_block(block_power_);
            block_power_ = 0;
            block_fill_ = 0;
        }

        if (symbol_fill_ >= dab::kSymbolSamples) {
            symbol_fill_ = 0;
            on_symbol_complete();
        }
    }
}

/* The acquisition state machine, driven once per completed power block. */
void DabProcessor::on_power_block(bool quiet) {
    if (state_ == State::Searching) {
        /* One quiet window decides: it is full of null by then, so the null
         * began kNullWindowBlocks blocks ago and ends a known distance on.
         * Waiting for the window to clear lags by its own length. */
        if (quiet) {
            state_ = State::Sync;
            /* A fresh placement from the null; the trim budget starts over. */
            timing_total_ = 0;
            fine_phase_ = 0;

            const size_t seen = kNullWindowBlocks * kPowerBlock;
            null_remaining_ = dab::kNullSamples > seen ? dab::kNullSamples - seen : 0;

            /* The detector fires on the power dip, about half a guard interval
             * early; kStartOffset sets where in the guard the symbol phase
             * lands. Once per acquisition. */
            null_remaining_ += kStartOffset;
        }
        return;
    }

    /* Sync: the rest of the null is counted out, not watched; the phase
     * reference is the first symbol after it. */
    if (null_remaining_ == 0) {
        state_ = State::Symbols;

        /* Replay the pre-roll so the symbol starts before the detected edge
         * rather than after it. */
        symbol_fill_ = 0;
        for (size_t n = fine_phase_; n < kPreRollSamples; n++)
            symbol_[symbol_fill_++] = preroll_[(preroll_write_ + n) % kPreRollSamples];

        /* The frame's deepest dip against the reference is the null's depth:
         * (S+N)/N, which the view shows as an SNR. */
        const uint32_t dip_window = frame_dip_window_ ? frame_dip_window_ : 1;
        const uint32_t dip_ratio = frame_dip_reference_ / dip_window;
        null_dip_ratio_ = static_cast<uint16_t>(dip_ratio > 0xFFFF ? 0xFFFF : dip_ratio);
        frame_dip_window_ = 0xFFFFFFFF;
        frame_dip_reference_ = 1;

        symbol_index_ = 0;
        /* With a subchannel running, always codeword 0: it spans one symbol
         * pair (codewords 1 and 2 span two) and it holds FIB 0, where FIG 0/0
         * and its change flags are. Without one, all four in turn for the
         * station list. */
        if (msc_on_)
            fic_rotate_ = 0;
        else
            fic_rotate_ = static_cast<uint8_t>((fic_rotate_ + 1) % dab::kFicCodewordsPerFrame);

        Job job{};
        job.kind = JobKind::FrameStart;
        job.index = fic_rotate_;
        push_job(job);
    }
}

/* Partial guard correlation at a shifted window, in arbitrary units. Only the
 * magnitude relative to its neighbours matters, so this skips the
 * normalisation and every fourth sample. */
static uint32_t guard_energy(const dab::Iq8* symbol, int32_t shift, int32_t bias) {
    /* The far tap, base + t + kFftSize, stays inside kSymbolSamples (2552) for
     * shifts in [-64, +64]: at bias 0 it reaches 2428. The static_assert on
     * kGateBias bounds `bias`. */
    const size_t base = static_cast<size_t>(64 + bias + shift);
    int64_t re = 0, im = 0;
    for (size_t t = 0; t < 256; t += 4) {
        const auto& a = symbol[base + t];
        const auto& b = symbol[base + t + dab::kFftSize];
        re += static_cast<int32_t>(b.i) * a.i + static_cast<int32_t>(b.q) * a.q;
        im += static_cast<int32_t>(b.q) * a.i - static_cast<int32_t>(b.i) * a.q;
    }
    const int64_t mag2 = re * re + im * im;
    return static_cast<uint32_t>(mag2 >> 20);
}

/* From every other sample of symbol 0's useful part: as many doublings as keep
 * the mean power at most kFftBoostPower. */
void DabProcessor::set_fft_boost() {
    uint32_t sum = 0;
    for (size_t n = dab::kGuardSamples; n < dab::kSymbolSamples; n += 2) {
        const int32_t i = symbol_[n].i;
        const int32_t q = symbol_[n].q;
        sum += static_cast<uint32_t>(i * i + q * q);
    }
    const uint32_t mean = sum / (dab::kFftSize / 2);
    uint8_t boost = 0;
    while (boost < kFftBoostMax && (mean << (2 * (boost + 1))) <= kFftBoostPower)
        ++boost;
    fft_boost_ = boost;
}

/* The frame's control loop runs here, on the raw symbol; what needs a
 * transform goes to the worker as a copy of the window. */
void DabProcessor::on_symbol_complete() {
    /* Symbol 0 is skipped, as the references do. */
    if (symbol_index_ != 0) {
        dab::accumulate_frequency_offset(symbol_.data(), &freq_acc_re_, &freq_acc_im_);
        if (freq_acc_n_ < 0xFFFF)
            ++freq_acc_n_;
    }

    if (symbol_index_ == 0) {
        /* Timing trim while acquiring, frozen once a subchannel runs: the gate
         * reads symbol 0, which the subchannel's load makes unreliable, and a
         * subchannel is selected only at a good r4, so the grid was right then. */
        bool prs_drove = false;
        /* The phase reference measures the error outright. Consumed once
         * applied, so a stale measurement is never re-applied. */
        const uint32_t prs_seq = prs_timing_seq_;
        if (prs_seq != prs_timing_used_) {
            prs_timing_used_ = prs_seq;
            barrier();
            const int32_t prs_error = prs_timing_error_;
            if (prs_timing_epoch_ == grid_epoch_ && prs_timing_shots_ < kPrsTimingShots) {
                ++prs_timing_shots_;
                timing_adjust_ = prs_error;
                const int32_t next = timing_total_ + prs_error;
                if (next <= kTimingTrimLimit && next >= -kTimingTrimLimit)
                    timing_total_ = next;
                else
                    timing_adjust_ = 0;
                prs_drove = true;
            }
        }
        const bool trim_settled = (kTimingFreezeR4 != 0 && constellation_r4_ >= kTimingFreezeR4) || msc_on_;
        if (prs_drove) {
            /* already steered from the impulse response */
        } else if (trim_settled) {
            timing_adjust_ = 0;
        } else {
            /* Early-late gate on the guard correlation (plateau ~640 samples). */
            const uint32_t early = guard_energy(symbol_.data(), -64, kGateBias);
            const uint32_t centre = guard_energy(symbol_.data(), 0, kGateBias);
            const uint32_t late = guard_energy(symbol_.data(), +64, kGateBias);
            int32_t step = 0;
            if (late > centre && late > early)
                step = kTimingStep;
            else if (early > centre && early > late)
                step = -kTimingStep;

            /* Never let the trim walk off the null: the guard correlation repeats
             * every symbol, so the gate could settle a whole symbol out. The null
             * sets the frame; this only trims inside it. */
            const int32_t next = timing_total_ + step;
            if (next > kTimingTrimLimit || next < -kTimingTrimLimit)
                step = 0;
            else
                timing_total_ = next;

            timing_adjust_ = step;
        }

        /* Follow the sample clock's drift once the PRS shots are spent and the
         * trim is frozen. Tuner and ADC share a crystal, so an offset of f Hz at
         * carrier C walks the frame -f/C * kSamplesPerFrame samples a frame;
         * whole samples steer now, the rest is carried. */
        if (corrector_primed_ && drift_per_hz_ != 0.0f) {
            drift_owed_ -= corrector_offset_ * drift_per_hz_;
            const int32_t whole = static_cast<int32_t>(drift_owed_);
            timing_adjust_ += whole;
            drift_owed_ -= static_cast<float>(whole);
        }

        /* guard_quality_ from symbol 0 says where the window sits. The offset
         * comes from the sum over the frame's data symbols when there are
         * enough: symbol 0 alone is far noisier. */
        float error = dab::estimate_frequency_offset(symbol_.data(), &guard_quality_);
        if (freq_acc_n_ >= kFreqAccMinSymbols)
            error = dab::frequency_offset_from_sum(freq_acc_re_, freq_acc_im_);
        freq_acc_re_ = 0;
        freq_acc_im_ = 0;
        freq_acc_n_ = 0;
        /* A raw per-frame estimate's median is within a couple of Hz but its
         * tail reaches hundreds, which destroys the frame. The true offset is a
         * TCXO's and barely moves: gate on guard quality and smooth slowly. */
        if (guard_quality_ >= kCorrectorGate) {
            if (!corrector_primed_) {
                corrector_offset_ = error;
                corrector_primed_ = true;
            } else {
                corrector_offset_ += (error - corrector_offset_) * (1.0f / kCorrectorIir);
            }
        }

        set_fft_boost();

        Job job{};
        job.kind = JobKind::Corrector;
        job.set_offset = corrector_primed_;
        job.offset_hz = corrector_offset_;
        job.boost = fft_boost_;
        push_job(job);
    }

    /* The reference is the symbol at fic_offset - 1 and the FIC the three after
     * it; offset 1 is the specification's layout (dab_common.hpp). */
    const size_t fic_first = fic_start_;

    /* Only the symbols this frame's codeword is made of. A codeword is 2304
     * bits and a symbol pair yields 3072, so codeword r spans pairs
     * floor(r*2304/3072) to floor(((r+1)*2304-1)/3072): {0}, {0,1}, {1,2},
     * {2} for r = 0..3. */
    const size_t cw_first_bit = static_cast<size_t>(fic_rotate_) * dab::kFicPuncturedBits;
    const size_t cw_last_bit = cw_first_bit + dab::kFicPuncturedBits - 1;
    const size_t pair_first = cw_first_bit / kSoftBitsPerSymbol;
    const size_t pair_last = cw_last_bit / kSoftBitsPerSymbol;

    /* Once a subchannel runs the FIC is only a watch for reconfigurations,
     * which are announced seconds ahead: decode one frame in kFicDutyFrames
     * and leave the transforms and the trellis to the MSC. */
    const bool fic_this_frame = !msc_on_ || (fic_duty_ == 0);
    const bool want_fic = fic_this_frame &&
                          symbol_index_ + 1 >= fic_first + pair_first &&
                          symbol_index_ <= fic_first + pair_last;
    /* The subchannel's symbols plus the one before each, the differential
     * reference: for a subchannel from CU 0 that is the FIC's last symbol. */
    const bool want_msc = msc_on_ && symbol_index_ >= dab::kFicSymbols &&
                          (msc_symbol_wanted(symbol_index_) || msc_symbol_wanted(symbol_index_ + 1));
    bool want_prs = false;
    if (symbol_index_ == 0 && ++prs_frame_ >= kPrsFrameDivider) {
        prs_frame_ = 0;
        want_prs = true;
    }

    const bool want_transform = want_fic || want_msc;
    const uint8_t refs = static_cast<uint8_t>((want_transform ? 1 : 0) + (want_prs ? 1 : 0));
    /* Room for this symbol's jobs, else the window is not taken: a slot whose
     * job was dropped would never come back. */
    const bool room = jobs_head_ - jobs_tail_ + 4 <= kJobs;
    const uint8_t slot = (refs != 0 && room) ? claim_slot(refs) : kNoSlot;

    /* The correlation first: the transform writes its demap over the window. */
    if (want_prs && slot != kNoSlot) {
        Job job{};
        job.kind = JobKind::Prs;
        job.slot = slot;
        job.epoch = grid_epoch_;
        push_job(job);
    }
    if (want_transform) {
        Job job{};
        job.kind = JobKind::Transform;
        job.slot = slot;
        job.index = static_cast<uint8_t>(symbol_index_);
        if (want_fic)
            job.flags = static_cast<uint8_t>(kJobFic | (symbol_index_ == fic_first + pair_last ? kJobFicLast : 0));
        push_job(job);
    }

    /* End of a CIF: decode it whether or not its final symbol happened to
     * carry any of the subchannel. */
    if (msc_on_ && symbol_index_ > dab::kFicSymbols && symbol_index_ < dab::kSymbolsPerFrame &&
        ((symbol_index_ - dab::kFicSymbols - 1) % kMscSymbolsPerCif) + 1 == kMscSymbolsPerCif) {
        Job job{};
        job.kind = JobKind::DecodeCif;
        job.index = static_cast<uint8_t>(symbol_index_);
        push_job(job);
    }

    ++symbol_index_;
    if (symbol_index_ >= dab::kSymbolsPerFrame)
        end_of_frame();
}

void DabProcessor::end_of_frame() {
    Job job{};
    job.kind = JobKind::FrameEnd;
    push_job(job);
    idle_samples_ = 0;
    if (msc_on_)
        fic_duty_ = static_cast<uint8_t>((fic_duty_ + 1) % kFicDutyFrames);
    else
        fic_duty_ = 0;

    /* The worker counts FIBs; a new one since last frame resets the count. */
    const uint32_t fib_ok = fib_ok_count_;
    if (fib_ok != fib_ok_seen_) {
        fib_ok_seen_ = fib_ok;
        frames_since_fib_ = 0;
    }

    /* Free-run to the next frame: it is exactly 196608 samples from a
     * 0.5 ppm TCXO. Re-hunt every kFramesBeforeRehunt frames unless r4 is
     * good and a FIB passed recently; r4 alone is not enough, as a grid one
     * symbol out has a perfect constellation and no FIB passing CRC. */
    /* constellation_r4_ is refreshed on FIC frames only, so one low reading
     * stands for several frames: hold until it has stayed low for
     * kRehuntGrace frames. */
    const uint16_t r4 = constellation_r4_;
    if (r4 < kRehuntKeepR4) {
        if (r4_low_frames_ < 0xFF)
            ++r4_low_frames_;
    } else {
        r4_low_frames_ = 0;
    }
    const bool r4_holds = r4 >= kRehuntKeepR4 || r4_low_frames_ <= kRehuntGrace;
    const bool keep_lock = kRehuntKeepR4 != 0 && r4_holds &&
                           frames_since_fib_ < kFramesBeforeRehunt;

    if (frames_since_fib_ < 0xFFFF)
        ++frames_since_fib_;

    /* No FIB for kFibHuntFrames, at any r4: a misnumbered grid, which the PRS
     * gate takes two sweeps to see. Only on a hunt that old: frames_since_fib_
     * survives a re-hunt. */
    const bool grid_never_decoded = kFibHuntFrames != 0 &&
                                    frames_since_fib_ >= kFibHuntFrames &&
                                    frames_since_hunt_ >= kFibHuntFrames;

    /* A grid on a symbol but the wrong one, which neither guard nor r4
     * can see. */
    const bool grid_prs_dead = prs_low_sweeps_ >= kPrsHuntSweeps;

    if (!grid_never_decoded && !grid_prs_dead &&
        (frames_since_hunt_ < kFramesBeforeRehunt || keep_lock)) {
        if (frames_since_hunt_ < kFramesBeforeRehunt)
            ++frames_since_hunt_;
        state_ = State::Sync;

        /* One frame from symbol start to symbol start; the pre-roll replays
         * samples already taken, so add kPreRollSamples back. */
        int32_t wait = static_cast<int32_t>(dab::kNullSamples + kPreRollSamples);

        /* Sync -> Symbols happens only on a power block boundary: whole
         * blocks go into the wait and the remainder is skipped off the
         * pre-roll replay. The wait also gives back the previous frame's
         * skip, which its symbols consumed. */
        const int32_t phase = static_cast<int32_t>(fine_phase_) + timing_adjust_;
        wait += (phase & ~static_cast<int32_t>(kPowerBlock - 1)) - fine_phase_;
        fine_phase_ = static_cast<uint8_t>(phase & static_cast<int32_t>(kPowerBlock - 1));

        null_remaining_ = static_cast<uint32_t>(wait > 0 ? wait : 0);
        return;
    }

    frames_since_hunt_ = 0;
    /* The new grid gets its own one-shot correction. */
    prs_timing_shots_ = 0;
    restart_acquisition(true);
}

/* ---- The worker ---- */

void DabProcessor::worker_run() {
    while (!worker_stop_) {
        chBSemWait(&worker_sem_);
        while (!worker_stop_ && worker_step()) {
        }
    }
}

/* Jobs first, in order: they come from symbols already gone by. Decoding then
 * fills what is left, in slices short enough for the next job not to wait. */
bool DabProcessor::worker_step() {
    bool worked = true;

    const uint32_t tail = jobs_tail_;
    if (tail != jobs_head_) {
        barrier();
        const Job job = jobs_[tail & (kJobs - 1)];
        barrier();
        jobs_tail_ = tail + 1;
        run_job(job);
    } else if (fic_ready_ && !fic_viterbi_.busy()) {
        decode_fic_codeword();
    } else if (!advance_fic_decode() && !advance_msc_decode() && !advance_audio_decode()) {
        worked = false;
    }

    return worked;
}

void DabProcessor::run_job(const Job& job) {
    switch (job.kind) {
        case JobKind::Transform:
            transform_job(job);
            break;
        case JobKind::Prs:
            prs_job(job);
            break;
        case JobKind::DecodeCif:
            decode_cif();
            break;
        case JobKind::FrameStart:
            fic_codeword_ = job.index;
            fic_fill_ = 0;
            fib_errors_ = 0;
            have_reference_ = false;
            break;
        case JobKind::FrameEnd:
            publish_status(true);
            break;
        case JobKind::Status:
            publish_status(false);
            break;
        case JobKind::Corrector:
            if (job.set_offset)
                corrector_.set_offset(job.offset_hz);
            corrector_.set_boost(job.boost);
            break;
        case JobKind::Configure:
            configure_job(job.config);
            break;
        case JobKind::Reset:
            reset_job((job.flags & kJobRehunt) != 0);
            break;
    }
}

void DabProcessor::configure_job(const PendingConfig& config) {
    msc_enabled_ = false;
    msc_schedule_ = dab::MscSchedule{};
    msc_pending_ = false;
    audio_tier_ = 0;
    aac_lc_.reset();
    aac_lc_configured_ = false;

    if (config.size_cu == 0)
        return;
    const auto schedule = schedule_for(config.size_cu, config.protection_level, config.protection_option_b);
    if (!subchannel_supported(config.start_cu, config.size_cu, config.is_dab_plus, schedule, kMaxMotherBits))
        return;
    if (!deinterleaver_.configure(static_cast<size_t>(config.size_cu) * 64, deinterleaver_storage_.data(), deinterleaver_storage_.size()))
        return;
    if (config.is_dab_plus && !superframe_.configure(schedule.payload_bits / 8))
        return;

    msc_schedule_ = schedule;
    msc_start_cu_ = config.start_cu;
    msc_size_cu_ = config.size_cu;
    msc_is_dab_plus_ = config.is_dab_plus;
    msc_enabled_ = true;
    /* The decoder is configured once the first superframe header parses and
     * its stream parameters are known. Classic DAB is Layer II, which this
     * receiver does not decode; tier 1 would feed it to the AAC decoder. */
    audio_tier_ = config.is_dab_plus ? 2 : 0;
}

void DabProcessor::reset_job(bool rehunt) {
    fic_fill_ = 0;
    fic_ready_ = false;
    have_reference_ = false;
    fib_errors_ = 0;
    fibs_seen_ = 0;
    corrector_.reset();
    deinterleaver_.reset();
    superframe_.reset();
    /* Pending units pointed into the reset assembler. Not counted as stale:
     * nothing a working receiver would have played was dropped. */
    pending_unit_count_ = 0;
    pending_unit_next_ = 0;
    /* Both trellises: advance_msc_decode() gates on busy(), not msc_enabled_.
     * And use_a_, which pairs carriers_a_ and carriers_b_ by toggle. */
    viterbi_.reset();
    fic_viterbi_.reset();
    msc_pending_ = false;
    use_a_ = true;

    if (!rehunt)
        return;
    prs_low_sweeps_ = 0;
    /* The pin survives the hunt (the carrier offset is the tuner's), saving
     * re-sweep frames just when the new grid needs judging; unless
     * kPrsPinRetries hunts have failed. */
    if (prs_pinned_ && ++prs_pinned_hunts_ >= kPrsPinRetries) {
        prs_pinned_hunts_ = 0;
        prs_pinned_ = false;
        prs_shift_ = -kPrsSweep;
    }
}

/* Corrects the window into fft_, transforms it, and demaps it against the
 * symbol before when that one was transformed too. */
void DabProcessor::transform_job(const Job& job) {
    const size_t index = job.index;
    const bool fic = (job.flags & kJobFic) != 0;
    const bool chained = have_reference_ && static_cast<size_t>(reference_index_) + 1 == index;
    /* Only CIF symbols carry subchannel bits; the FIC's last can be a reference. */
    const bool msc_data = !fic && msc_enabled_ && index > dab::kFicSymbols;

    size_t pair_in_cif = 0;
    if (index > dab::kFicSymbols && index < dab::kSymbolsPerFrame)
        pair_in_cif = (index - dab::kFicSymbols - 1) % kMscSymbolsPerCif;
    const size_t fic_pair = index >= dab::fic_offset ? index - dab::fic_offset : 0;

    if (job.slot == kNoSlot) {
        /* The worker fell behind and the window was never taken: erasures,
         * and the differential chain is broken. */
        if (msc_data)
            accumulate_msc(pair_in_cif, nullptr);
        have_reference_ = false;
    } else {
        /* The residual offset turns the differential phase by 2*pi*f*T_symbol
         * (50 Hz is over 20 degrees a symbol), which r4 cannot see. The phase
         * runs over the whole symbol, so consecutive symbols keep their
         * differential. It also applies the boost. */
        corrector_.advance(kWindowStart);
        corrector_.apply(slots_[job.slot].data(), fft_.data(), dab::kFftSize);
        corrector_.advance(dab::kSymbolSamples - kWindowStart - dab::kFftSize);
        /* The window is in fft_ now, so the slot takes the demap, in place: this
         * job is its last reader (symbol 0's correlation is queued first). */
        int8_t* const soft = reinterpret_cast<int8_t*>(slots_[job.slot].data());

        dab::fft2048(fft_.data(), nullptr);

        /* Pull the active carriers out in frequency-deinterleaved order. Adding
         * kFftSize/4 to the bin is the whole of the fs/4 down-conversion. */
        constexpr size_t kFsOver4Bins = dab::kFftSize / 4;
        auto& current = use_a_ ? carriers_a_ : carriers_b_;
        const auto& previous = use_a_ ? carriers_b_ : carriers_a_;
        const int16_t* map = dab::variant_freq_inverse() ? dab::frequency_map_inverse()
                                                         : dab::frequency_map();

        /* An integer carrier offset moves every carrier by whole bins and is
         * invisible to the guard correlation; see dab_common.hpp. Not a table:
         * it would cost 3 KB of heap to save an add. */
        const int16_t shift = static_cast<int16_t>(dab::carrier_shift) - dab::kCarrierShiftBias;

        for (size_t k = 0; k < dab::kCarriers; k++) {
            const size_t bin =
                (dab::carrier_to_fft_bin(static_cast<int16_t>(map[k] + shift)) + kFsOver4Bins) &
                (dab::kFftSize - 1);
            current[k] = dab::Iq16{fft_[bin].re, fft_[bin].im};
        }

        if (chained) {
            /* r4 folds the four DQPSK points onto one: (z/|z|)^4 = z^4/|z|^4, no
             * atan2. The FIC's alone judges the grid. */
            if (fic) {
                for (size_t k = 0; k < dab::kCarriers; k++) {
                    const float re = static_cast<float>(static_cast<int32_t>(current[k].i) * previous[k].i +
                                                        static_cast<int32_t>(current[k].q) * previous[k].q);
                    const float im = static_cast<float>(static_cast<int32_t>(current[k].q) * previous[k].i -
                                                        static_cast<int32_t>(current[k].i) * previous[k].q);
                    const float m2 = re * re + im * im;
                    if (m2 <= 0.0f)
                        continue;
                    const float z2re = re * re - im * im;
                    const float z2im = 2.0f * re * im;
                    const float inv = 1.0f / (m2 * m2);
                    r4_acc_re_ += (z2re * z2re - z2im * z2im) * inv;
                    r4_acc_im_ += (2.0f * z2re * z2im) * inv;
                    ++r4_count_;
                }
            }

            dab::dqpsk_demap(previous.data(), current.data(), dab::kCarriers, soft);

            if (fic)
                accumulate_fic(fic_pair, soft);
            else if (msc_data)
                accumulate_msc(pair_in_cif, soft);
        } else if (msc_data) {
            /* Its reference was not transformed: erasures, not the last CIF's bits. */
            accumulate_msc(pair_in_cif, nullptr);
        }

        have_reference_ = true;
        reference_index_ = static_cast<uint8_t>(index);
        use_a_ = !use_a_;
        release_slot(job.slot);
    }

    /* The frame's last FIC pair: its constellation is complete, and execute()
     * judges the grid on it at the end of the frame. */
    if ((job.flags & kJobFicLast) != 0) {
        if (r4_count_ > 0)
            constellation_r4_ = static_cast<uint16_t>(r4_milli(r4_acc_re_, r4_acc_im_, r4_count_, 0xFFFF));
        r4_acc_re_ = 0.0f;
        r4_acc_im_ = 0.0f;
        r4_count_ = 0;
    }
}

/* Phase reference correlation against EN 300 401 table 44, the only measure
 * that sees an integer carrier offset. Spectrum times the reference's
 * conjugate, transformed back, is the impulse response: peak-to-mean says
 * whether the carriers are where assumed, the peak's position the window error.
 * On the raw window: symbol 0 is not corrected for this. */
void DabProcessor::prs_job(const Job& job) {
    for (size_t n = 0; n < dab::kFftSize; n++) {
        fft_[n].re = slots_[job.slot][n].i;
        fft_[n].im = slots_[job.slot][n].q;
    }
    release_slot(job.slot);

    uint8_t sh = 0;
    dab::fft2048(fft_.data(), &sh);
    /* The block sits kFftSize/4 bins up (nothing rotates it to DC); the
     * candidate carrier shift rides on top. */
    const size_t shift = (dab::kFftSize / 4 + dab::kFftSize +
                          static_cast<size_t>(static_cast<int32_t>(dab::kFftSize) + prs_shift_)) %
                         dab::kFftSize;
    dab::prs_conjugate_multiply(fft_.data(), shift);
    /* Conjugate for the inverse transform, which is the forward one with the
     * input and the output conjugated. */
    for (size_t n = 0; n < dab::kFftSize; n++)
        fft_[n].im = static_cast<int16_t>(-fft_[n].im);

    sh = 0;
    dab::fft2048(fft_.data(), &sh);

    /* Peak of the impulse response over the mean as its noise floor: the ratio
     * says whether the reference matched, the height only the signal strength. */
    uint32_t peak = 0;
    size_t peak_at = 0;
    uint64_t total = 0;
    for (size_t n = 0; n < dab::kFftSize; n++) {
        const int32_t re = fft_[n].re;
        const int32_t im = fft_[n].im;
        const uint32_t mag = static_cast<uint32_t>(re * re + im * im);
        total += mag;
        if (mag > peak) {
            peak = mag;
            peak_at = n;
        }
    }
    const uint32_t mean = static_cast<uint32_t>(total / dab::kFftSize);
    /* Peak over mean in tenths, saturated at 65535. */
    const uint64_t tenths = static_cast<uint64_t>(peak) * 10;
    uint32_t ratio = 0;
    if (mean > 0)
        ratio = tenths >= (static_cast<uint64_t>(mean) << 16) ? 65535 : udiv64_small(tenths, mean, 16);

    if (ratio > prs_sweep_best_) {
        prs_sweep_best_ = static_cast<uint16_t>(ratio);
        prs_sweep_best_shift_ = prs_shift_;
    }

    /* Close the timing loop: a correctly timed window puts the impulse at
     * kFftWindowBias, and any other position is that many samples of error,
     * which the early-late gate cannot see on a ~640-sample guard plateau. */
    if (ratio >= kPrsTrustPeak && prs_shift_ == 0) {
        int32_t error = static_cast<int32_t>(peak_at) - static_cast<int32_t>(kFftWindowBias);
        if (error > static_cast<int32_t>(dab::kFftSize) / 2)
            error -= static_cast<int32_t>(dab::kFftSize);
        else if (error < -static_cast<int32_t>(dab::kFftSize) / 2)
            error += static_cast<int32_t>(dab::kFftSize);
        /* Bounded, so one bad measurement cannot throw the frame away. */
        if (error > kPrsMaxStep)
            error = kPrsMaxStep;
        else if (error < -kPrsMaxStep)
            error = -kPrsMaxStep;
        prs_timing_error_ = error;
        prs_timing_epoch_ = job.epoch;
        barrier();
        prs_timing_seq_ = prs_timing_seq_ + 1;
    }

    /* Pinned: this correlation is the verdict, so publish it and skip the
     * other candidates. */
    if (prs_pinned_) {
        prs_peak_ = static_cast<uint16_t>(ratio);
        if (count_prs_low())
            prs_pinned_hunts_ = 0;
        prs_sweep_best_ = 0;
        return;
    }

    /* Next candidate; the sweep publishes its winner when it wraps, so the
     * reported pair is always from a complete sweep. */
    if (++prs_shift_ > kPrsSweep) {
        prs_shift_ = -kPrsSweep;
        prs_peak_ = prs_sweep_best_;

        /* Pin the offset once a sweep finds it zero with a real correlation. */
        if (prs_sweep_best_shift_ == 0 && prs_sweep_best_ >= kPrsHuntMin) {
            prs_pinned_ = true;
            prs_shift_ = 0;
        }

        count_prs_low();
        prs_sweep_best_ = 0;
    }
}

/* A published peak judges the grid's numbering: under kPrsHuntMin, symbol 0
 * is not the phase reference whatever guard and r4 say. Counts those in a
 * row; true when this one cleared the threshold. */
bool DabProcessor::count_prs_low() {
    if (prs_peak_ >= kPrsHuntMin) {
        prs_low_sweeps_ = 0;
        return true;
    }
    if (prs_low_sweeps_ < 0xFF)
        ++prs_low_sweeps_;
    return false;
}

/* `soft` is FIC pair `pair`'s demap. */
void DabProcessor::accumulate_fic(size_t pair, const int8_t* soft) {
    /* Only the pairs the rotating codeword needs are transformed, so bits
     * arrive at an offset: pair p covers frame bits [p*3072, p*3072+3072) and
     * codeword r wants [r*2304, r*2304+2304). */
    const size_t pair_first_bit = pair * kSoftBitsPerSymbol;
    const size_t cw_first_bit = static_cast<size_t>(fic_codeword_) * dab::kFicPuncturedBits;
    const size_t cw_end = cw_first_bit + dab::kFicPuncturedBits;

    const size_t from = pair_first_bit > cw_first_bit ? pair_first_bit : cw_first_bit;
    const size_t pair_end = pair_first_bit + kSoftBitsPerSymbol;
    const size_t to = pair_end < cw_end ? pair_end : cw_end;

    if (from >= to)
        return;

    std::memcpy(&fic_soft_[from - cw_first_bit], &soft[from - pair_first_bit], to - from);
    fic_fill_ += to - from;

    if (fic_fill_ < dab::kFicPuncturedBits)
        return;

    /* Complete: decoded between jobs. */
    fic_ready_ = true;
    fic_fill_ = 0;
}

/* `soft` is the demap of CIF symbol `index_in_cif`; nullptr writes erasures. */
void DabProcessor::accumulate_msc(size_t index_in_cif, const int8_t* soft) {
    /* The CIF is the 18 symbols concatenated; the subchannel is a contiguous
     * slice of it, so only the overlap with this symbol needs copying. */
    const size_t symbol_start = index_in_cif * kSoftBitsPerSymbol;
    const size_t symbol_end = symbol_start + kSoftBitsPerSymbol;

    const size_t sub_start = static_cast<size_t>(msc_start_cu_) * 64;
    const size_t sub_end = sub_start + static_cast<size_t>(msc_size_cu_) * 64;

    const size_t from = (symbol_start > sub_start) ? symbol_start : sub_start;
    const size_t to = (symbol_end < sub_end) ? symbol_end : sub_end;

    /* The CIF waiting for the trellis is overwritten: dropped. */
    if (from < to)
        msc_pending_ = false;
    /* Reduced to codes on the way in. Both ends are multiples of 64 bits, so
     * the run always starts on a byte and covers whole bytes. Code 0 is level
     * 0, an erasure. */
    if (from < to && (to - sub_start) / 2 <= dab::kMaxCodedBitsPerCif / 2) {
        uint8_t* const dst = &msc_in_[(from - sub_start) / 2];
        if (soft == nullptr)
            std::memset(dst, 0, (to - from) / 2);
        else
            dab::pack_codes(&soft[from - symbol_start], dst, to - from);
    }
}

void DabProcessor::decode_fic_codeword() {
    fic_ready_ = false;

    if (dab::depuncture_fic_packed(fic_soft_.data(), fic_mother_.data(), fic_mother_.size()) != dab::kFicMotherBits)
        return;

    /* Start the trellis; the worker walks it a slice at a time, so a job
     * arriving meanwhile does not wait for the whole codeword. */
    fic_viterbi_.begin(fic_mother_.data(), dab::kFicMotherBits, fic_decoded_.data(), fic_decoded_.size());
}

/* A slice of the FIC trellis; false when it is idle. */
bool DabProcessor::advance_fic_decode() {
    if (!fic_viterbi_.busy())
        return false;

    const bool done = fic_viterbi_.advance(kViterbiSlice);

    if (!done)
        return true;

    if (fic_viterbi_.payload_bits() != dab::kFicPayloadBits)
        return true;

    /* Energy dispersal runs continuously over the whole 768-bit codeword, not
     * restarted per FIB. Restarting it would leave FIBs 1 and 2 at the wrong
     * PRBS phase and only the first of every three would pass CRC. */
    dab::prbs_descramble(fic_decoded_.data(), dab::kFicPayloadBits / 8);

    for (size_t f = 0; f < 3; f++) {
        const uint8_t* fib = &fic_decoded_[f * dab::kFibBytes];

        if (fibs_seen_ < dab::kFibsPerFrame)
            ++fibs_seen_;
        if (!dab::fib_crc_ok(fib)) {
            if (fib_errors_ < 255)
                ++fib_errors_;
            continue;
        }
        fib_ok_count_ = fib_ok_count_ + 1;
        const DabFibMessage message{fib};
        shared_memory.application_queue.push(message);
    }
    return true;
}

void DabProcessor::decode_cif() {
    if (!msc_enabled_ || !msc_schedule_.valid)
        return;

    /* Deinterleaves in place; msc_in_ then holds the deinterleaved CIF.
     * Nothing comes out until the 15-CIF delay lines have filled. */
    const bool deinterleaved = deinterleaver_.push_packed(msc_in_.data());
    if (!deinterleaved)
        return;

    /* The running trellis reads mother_ a slice at a time, so a busy one
     * leaves this CIF pending for advance_msc_decode() to depuncture. */
    if (viterbi_.busy()) {
        msc_pending_ = true;
        return;
    }

    start_msc_codeword();
}

/* Depuncture the deinterleaved CIF in msc_in_ and start the trellis on it,
 * which the worker then walks a slice at a time. */
bool DabProcessor::start_msc_codeword() {
    if (dab::depuncture_msc_packed(msc_schedule_, msc_in_.data(), mother_.data(), mother_.size()) != msc_schedule_.mother_bits)
        return false;
    return viterbi_.begin(mother_.data(), msc_schedule_.mother_bits, decoded_.data(), decoded_.size());
}

/* A slice of the outstanding CIF, or its start; false when idle. */
bool DabProcessor::advance_msc_decode() {
    if (!viterbi_.busy()) {
        if (!msc_pending_)
            return false;
        msc_pending_ = false;
        start_msc_codeword();
        return true;
    }

    const bool done = viterbi_.advance(kViterbiSlice);

    if (!done)
        return true;

    if (viterbi_.payload_bits() != msc_schedule_.payload_bits)
        return true;

    const size_t payload_bytes = viterbi_.payload_bits() / 8;
    dab::prbs_descramble(decoded_.data(), payload_bytes);
    handle_logical_frame(decoded_.data(), payload_bytes);
    return true;
}

void DabProcessor::handle_logical_frame(const uint8_t* data, size_t length) {
    if (!msc_is_dab_plus_) {
        /* Classic DAB: the logical frame is one MPEG Layer II frame, 1152
         * samples of 48 kHz audio, with its PAD at the end. */
        decode_audio(data, length);
        emit_pad(data, length);
        return;
    }

    if (!superframe_.push_logical_frame(data))
        return;

    {
        const auto& h = superframe_.header();
        const uint32_t core_rate = h.core_sample_rate();
        const uint8_t channels = h.aac_channel_mode ? 2 : 1;
        /* The service may change its stream parameters, or the first header
         * may have been a firecode false positive: follow the header. */
        if (aac_lc_configured_ && (core_rate != aac_core_rate_ || channels != aac_channels_)) {
            aac_lc_.reset();
            aac_lc_configured_ = false;
        }
        if (!aac_lc_configured_) {
            aac_core_rate_ = core_rate;
            aac_channels_ = channels;
            /* The decoder borrows fft_, free between jobs and the only place
             * with 7.7 KB to spare. */
            aac_lc_configured_ = aac_lc_.configure(
                core_rate, channels,
                reinterpret_cast<float*>(fft_.data()),
                (fft_.size() * sizeof(dab::FftComplex)) / sizeof(float));
        }
    }

    /* Decoded one per free playout slot by advance_audio_decode(). Units still
     * pending are lost, as try_parse() has just rewritten the buffer they
     * point into. */
    pending_unit_next_ = 0;
    pending_unit_count_ = static_cast<uint8_t>(superframe_.audio_unit_count());

    /* DAB+ PAD is taken per unit from the AAC data_stream_element, in
     * decode_audio(): the trailing bytes here are AAC payload, not PAD. */
}

/* One audio unit when the ring has a free slot: the other one is playing, so
 * the unit is ready a whole frame before the codec needs it. Units are
 * referenced in place in the assembler's buffer, valid until the next
 * superframe parses 120 ms later. False when there is nothing to do. */
bool DabProcessor::advance_audio_decode() {
    if (pending_unit_next_ >= pending_unit_count_ || audio_ring_.free_slots() == 0)
        return false;

    const auto& unit = superframe_.audio_units()[pending_unit_next_++];
    if (!unit.crc_ok || unit.length == 0)
        return true;

    /* Without its CRC (crc_ok means length >= 3): the AAC reader must stop
     * at the end of the audio data. */
    if (decode_audio(unit.data, unit.length - 2) && msc_units_dec_ < 0xFF)
        ++msc_units_dec_;
    return true;
}

bool DabProcessor::decode_audio(const uint8_t* frame, size_t length) {
    if (audio_tier_ == 0)
        return false;

    if (!aac_lc_configured_)
        return false;

    /* Straight into the free slot. No expansion here: the interrupt makes the
     * 48 kHz samples as it hands them to the codec. */
    int16_t* const slot = audio_ring_.writable();
    if (slot == nullptr)
        return false;
    bool parsed_r = false;
    const size_t nr = aac_lc_.decode(frame, length, slot, &parsed_r);
    if (!parsed_r)
        return false;
    emit_aac_pad(frame, length);
    if (nr != dab::AudioRing::kCore)
        return true; /* the first unit only primes the overlap */
    audio_ring_.commit();
    return true;
}

/* DAB+ carries the PAD in the audio unit's data_stream_element, laid out as
 * classic DAB lays it at the end of a frame but not necessarily byte aligned,
 * so the last kPadRegion bytes are realigned before emit_pad() takes them. */
void DabProcessor::emit_aac_pad(const uint8_t* unit, size_t length) {
    constexpr size_t kPadRegion = 128;
    const size_t bytes = aac_lc_.dse_bytes();
    if (bytes < 3)
        return;
    const size_t take = (bytes < kPadRegion) ? bytes : kPadRegion;
    const size_t bit = aac_lc_.dse_bit() + (bytes - take) * 8;
    const unsigned shift = bit & 7;
    const uint8_t* const p = &unit[bit >> 3];
    if ((bit >> 3) + take + (shift ? 1 : 0) > length)
        return;
    uint8_t pad[kPadRegion];
    for (size_t i = 0; i < take; i++)
        pad[i] = shift ? static_cast<uint8_t>((p[i] << shift) | (p[i + 1] >> (8 - shift))) : p[i];
    emit_pad(pad, take);
}

void DabProcessor::emit_pad(const uint8_t* frame, size_t length) {
    /* F-PAD is the frame's last two bytes and X-PAD immediately precedes it;
     * the M0 parses them. 128 bytes covers every X-PAD seen in practice (the
     * maximum is four 48-byte subfields) and bounds the queue traffic. */
    constexpr size_t kPadRegion = 128;

    if (length < 3)
        return;

    /* Frames with no X-PAD carry nothing worth sending, and skipping them
     * keeps this off the message queue most of the time. */
    if (((frame[length - 2] >> 4) & 0x03) == 0)
        return;

    const size_t take = (length < kPadRegion) ? length : kPadRegion;
    const DabPadMessage message{&frame[length - take], static_cast<uint8_t>(take)};
    shared_memory.application_queue.push(message);
}

void DabProcessor::publish_status(bool locked) {
    uint16_t msc_state = 0;
    if (msc_enabled_)
        msc_state = static_cast<uint16_t>(1u | (msc_is_dab_plus_ ? 2u : 0u) |
                                          ((msc_size_cu_ & 0x7Fu) << 4) |
                                          (((msc_start_cu_ / 32u) & 0x1Fu) << 11));
    const uint32_t dry = audio_ring_.dry_transfers();
    const uint32_t fresh = dry - audio_ring_dry_last_;
    audio_ring_dry_last_ = dry;

    const DabStatusMessage message{
        locked ? DabStatusMessage::Sync::Locked : DabStatusMessage::Sync::Searching,
        locked ? report_fib_errors() : static_cast<uint8_t>(dab::kFibsPerFrame),
        constellation_r4_,
        null_dip_ratio_,
        msc_state,
        msc_units_dec_,
        static_cast<uint8_t>(fresh > 0xFF ? 0xFF : fresh)};
    shared_memory.application_queue.push(message);
    fib_errors_ = 0;
    fibs_seen_ = 0;
    msc_units_dec_ = 0;
}

uint8_t DabProcessor::report_fib_errors() const {
    /* FIBs not evaluated this frame count as failures. */
    constexpr uint8_t expected = dab::kFibsPerFrame;
    const uint8_t missing = fibs_seen_ >= expected
                                ? 0
                                : static_cast<uint8_t>(expected - fibs_seen_);
    const uint32_t total = static_cast<uint32_t>(fib_errors_) + missing;
    return static_cast<uint8_t>(total > 255 ? 255 : total);
}

/* The processor is heap allocated, outside the linker's RAM figure. 89,728
 * is the heap left in the M4 bank by statics and stacks, less the baseband
 * thread's 16 KB ring and the RSSI buffer allocated after it, rounded down to
 * 64. Past it, lower kSlots or dab::kMaxCodedBitsPerCif. */
static_assert(sizeof(DabProcessor) <= 89728,
              "DabProcessor no longer fits in the M4 bank alongside statics and stacks");

int main() {
    audio::dma::init_audio_out();

    EventDispatcher event_dispatcher{std::make_unique<DabProcessor>()};
    event_dispatcher.run();
    return 0;
}
