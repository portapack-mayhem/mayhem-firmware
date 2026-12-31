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

#include "dab_audio_out.hpp"
#include "dab/dab_simd.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstring>

#if defined(__arm__)
/* newlib-nano's memcpy and memset copy a byte a step: the window copies in
 * execute_fast(), SBR's row clears and AAC's spectrum clears are most of their
 * 5% of the M4. These move a word a step (the M4 takes unaligned LDR/STR) and,
 * like newlib's, touch no stack: RSSIThread runs on a 128-byte working area
 * and calls memcpy for every message (a version that pushed four registers
 * overran it). */
__asm__(
    "    .syntax unified\n"
    "    .thumb\n"
    "    .section .text.memcpy,\"ax\",%progbits\n"
    "    .global memcpy\n"
    "    .thumb_func\n"
    "memcpy:\n"
    "    mov     r12, r0\n"
    "1:  subs    r2, r2, #4\n"
    "    blo     2f\n"
    "    ldr     r3, [r1], #4\n"
    "    str     r3, [r12], #4\n"
    "    b       1b\n"
    "2:  adds    r2, r2, #4\n"
    "    beq     4f\n"
    "3:  ldrb    r3, [r1], #1\n"
    "    strb    r3, [r12], #1\n"
    "    subs    r2, r2, #1\n"
    "    bne     3b\n"
    "4:  bx      lr\n"
    "    .global memset\n"
    "    .thumb_func\n"
    "memset:\n"
    "    mov     r12, r0\n"
    "    uxtb    r1, r1\n"
    "    orr     r1, r1, r1, lsl #8\n"
    "    orr     r1, r1, r1, lsl #16\n"
    "1:  subs    r2, r2, #4\n"
    "    blo     2f\n"
    "    str     r1, [r12], #4\n"
    "    b       1b\n"
    "2:  adds    r2, r2, #4\n"
    "    beq     4f\n"
    "3:  strb    r1, [r12], #1\n"
    "    subs    r2, r2, #1\n"
    "    bne     3b\n"
    "4:  bx      lr\n"
    "    .text\n");
#endif

namespace {

#if defined(__ARM_FEATURE_SIMD32)
inline __attribute__((always_inline)) uint32_t iq8_pack(const void* p) {
    uint16_t raw;
    __builtin_memcpy(&raw, p, sizeof(raw));
    const uint32_t spread = static_cast<uint32_t>(raw) | (static_cast<uint32_t>(raw) << 8);
    uint32_t out;
    __asm("sxtb16 %0, %1" : "=r"(out) : "r"(spread));
    return out;
}

inline __attribute__((always_inline)) uint32_t sample_mag2(const void* p) {
    const uint32_t x = iq8_pack(p);
    return static_cast<uint32_t>(dsp_smuad(x, x));
}

inline __attribute__((always_inline)) uint32_t sample_power(const void* p) {
    return sample_mag2(p) >> 4;
}

/* Two complex8 samples per iteration via 32-bit LDR + SXTB16 + SMLAD/SMUAD.
 * noinline gives the loop its own register frame (zero stack spills). */
__attribute__((noinline)) void guard_correlate(const dab::Iq8* __restrict a,
                                               const complex8_t* __restrict b,
                                               size_t count,
                                               int32_t acc[2]) {
    int32_t re = acc[0];
    int32_t im = acc[1];
    size_t pairs = count >> 1;
    while (pairs--) {
        uint32_t wa, wb;
        __builtin_memcpy(&wa, a, sizeof(wa));
        __builtin_memcpy(&wb, b, sizeof(wb));
        a += 2;
        b += 2;
        uint32_t ai, aq, bi, bq;
        __asm("sxtb16 %0, %1" : "=r"(ai) : "r"(wa));
        __asm("sxtb16 %0, %1, ror #8" : "=r"(aq) : "r"(wa));
        __asm("sxtb16 %0, %1" : "=r"(bi) : "r"(wb));
        __asm("sxtb16 %0, %1, ror #8" : "=r"(bq) : "r"(wb));
        re = dsp_smlad(bi, ai, re);
        re = dsp_smlad(bq, aq, re);
        im = dsp_smlad(bq, ai, im);
        im -= dsp_smuad(bi, aq);
    }
    if (count & 1u) {
        const uint32_t pa = iq8_pack(a);
        const uint32_t pb = iq8_pack(b);
        re = dsp_smlad(pb, pa, re);
        im = dsp_smlsdx(pa, pb, im);
    }
    acc[0] = re;
    acc[1] = im;
}
#else
inline uint32_t sample_mag2(const complex8_t* p) {
    const int32_t i = p->real();
    const int32_t q = p->imag();
    return static_cast<uint32_t>(i * i + q * q);
}
inline uint32_t sample_power(const complex8_t* p) {
    return sample_mag2(p) >> 4;
}
#endif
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

/* Large buffers (Ics, RS tables, IMDCT scratch) stay off the stack; peak call
 * depth is ~710 B including ISR frame, so 1536 B leaves >2x headroom. */
WORKING_AREA(dab_worker_wa, 1536);

msg_t dab_worker_main(void* arg) {
    static_cast<DabProcessor*>(arg)->worker_run();
    return 0;
}
}  // namespace

void* DabProcessor::operator new(size_t size) {
    void* const p = ::operator new(size);
    std::memset(p, 0, size);
    return p;
}

void DabProcessor::operator delete(void* ptr) noexcept {
    ::operator delete(ptr);
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Weffc++"
/* operator new zeroes the entire DabProcessor allocation before construction,
 * so zero-valued members need not emit hundreds of store/memset calls here. */
DabProcessor::DabProcessor()
    : depuncture_(dab::ZeroedTag{}),
      corrector_(dab::ZeroedTag{}),
      viterbi_(dab::ZeroedTag{}),
      deinterleaver_(dab::ZeroedTag{}),
      aac_lc_(dab::ZeroedTag{}),
#ifdef PRALINE
      sbr_(dab::ZeroedTag{}),
#endif
      audio_ring_(dab::ZeroedTag{}),
      superframe_(dab::ZeroedTag{}),
      msc_schedule_(dab::ZeroedTag{}) {
    viterbi_.reset();
    superframe_.reset();
    audio_ring_.attach(aac_pcm_.data());
    audio_ring_isr = &audio_ring_;
    dab::audio_out::set_refill(audio_ring_refill);
    chBSemInit(&worker_sem_, TRUE);
    /* Below the event thread too: on_message() must not wait for decoding. */
    worker_thread_ = chThdCreateStatic(dab_worker_wa, sizeof(dab_worker_wa), NORMALPRIO - 10, dab_worker_main, this);
    baseband_thread.start();
#ifdef PRALINE
    rssi_thread.start();
#endif
}
#pragma GCC diagnostic pop

DabProcessor::~DabProcessor() {
    dab::audio_out::set_refill(nullptr);
    audio_ring_isr = nullptr;
    worker_stop_ = true;
    chBSemSignal(&worker_sem_);
    if (worker_thread_ != nullptr)
        chThdWait(worker_thread_);
}

void DabProcessor::execute(const buffer_c8_t& buffer) {
    if (pending_config_valid_) {
        pending_config_valid_ = false;
        owed_config_ = pending_config_;
        config_owed_ = true;
    }
    if (config_owed_ && apply_configure(owed_config_))
        config_owed_ = false;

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

/* Returns the index of a free slot for execute() to stream into, or kNoSlot
 * when the worker holds them all. slot_refs_ stays 0 until on_symbol_complete()
 * publishes the slot in a Job. */
uint8_t DabProcessor::find_free_slot() const {
    for (size_t k = 0; k < kSlots; k++) {
        if (slot_refs_[k] == 0)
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
    pending_config_.restart = config->restart;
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

bool DabProcessor::apply_configure(const PendingConfig& config) {
    /* The Configure job, and the Reset of a restart. */
    if (!job_room(config.restart ? 2 : 1))
        return false;

    if (config.carrier_hz != 0)
        drift_per_hz_ = static_cast<float>(kSamplesPerFrame) / static_cast<float>(config.carrier_hz);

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
    job.arg.packed_config =
        (static_cast<uint32_t>(config.start_cu & 0x3FFu)) |
        (static_cast<uint32_t>(config.size_cu & 0x3FFu) << 10) |
        (static_cast<uint32_t>(config.protection_level & 0x7u) << 20) |
        (config.protection_option_b ? (1u << 23) : 0u) |
        (config.is_dab_plus ? (1u << 24) : 0u);
    push_job(job);

    /* Only on request: after a retune, and once the lock is gone, when the
     * dead grid would free-run until the periodic re-hunt. A selection or a
     * reconfiguration keeps the grid: re-acquiring costs a couple of hundred
     * frames. */
    if (config.restart)
        restart_acquisition();
    return true;
}

void DabProcessor::restart_acquisition(bool rehunt) {
    state_ = State::Searching;
    block_power_ = 0;
    block_fill_ = 0;
    /* Keep block_history_, window_power_ and the reference: they describe the
     * signal, not the frame, and rebuilding them costs a null. */
    symbol_fill_ = 0;
    symbol_index_ = 0;
    write_slot_ = kNoSlot;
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
    /* A new grid gets its own grace and its own one-shot PRS correction,
     * whichever path asked for it. */
    frames_since_hunt_ = 0;
    prs_timing_shots_ = 0;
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
                    power += sample_power(&src[k]);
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
                power += sample_power(&src[kk]);
        }

        static_assert(sizeof(dab::Iq8) == sizeof(complex8_t) && kInputShift == 0,
                      "guard_ and slots_ hold the front end's samples as they come");
        const size_t pos = symbol_fill_;
        const size_t end = pos + n;

        /* Guard [0..kGuardSamples) into guard_. */
        if (pos < dab::kGuardSamples) {
            const size_t g_end = end < dab::kGuardSamples ? end : dab::kGuardSamples;
            std::memcpy(static_cast<void*>(&guard_[pos]), src, (g_end - pos) * sizeof(complex8_t));
        }

        /* Transform window [kWindowStart..kWindowStart+kFftSize) directly into
         * the claimed slot, only when this symbol needs a transform or PRS. */
        if (write_slot_ != kNoSlot && end > kWindowStart && pos < kWindowStart + dab::kFftSize) {
            const size_t w_from = pos > kWindowStart ? pos : kWindowStart;
            const size_t w_to = end < (kWindowStart + dab::kFftSize) ? end : (kWindowStart + dab::kFftSize);
            std::memcpy(static_cast<void*>(&slots_[write_slot_][w_from - kWindowStart]),
                        &src[w_from - pos], (w_to - w_from) * sizeof(complex8_t));
        }

        /* Symbol 0: mean useful-part power on even samples for set_fft_boost(). */
        if (symbol_index_ == 0 && end > dab::kGuardSamples) {
            size_t s = pos > dab::kGuardSamples ? pos : dab::kGuardSamples;
            if (s & 1u)
                ++s;
            uint32_t sum = sym0_power_sum_;
            for (; s < end; s += 2)
                sum += sample_mag2(&src[s - pos]);
            sym0_power_sum_ = sum;
        }

        /* Tail [kFftSize..kSymbolSamples): guard correlation on the fly against
         * guard_[0..kGuardSamples). */
        if (end > dab::kFftSize) {
            const size_t c_from = pos > dab::kFftSize ? pos : dab::kFftSize;
            if (symbol_index_ != 0) {
#if defined(__ARM_FEATURE_SIMD32)
                guard_correlate(&guard_[c_from - dab::kFftSize], &src[c_from - pos], end - c_from, sym_freq_);
#else
                int32_t re = sym_freq_[0];
                int32_t im = sym_freq_[1];
                for (size_t s = c_from; s < end; ++s) {
                    const auto& a = guard_[s - dab::kFftSize];
                    const int32_t bi = src[s - pos].real();
                    const int32_t bq = src[s - pos].imag();
                    re += bi * a.i + bq * a.q;
                    im += bq * a.i - bi * a.q;
                }
                sym_freq_[0] = re;
                sym_freq_[1] = im;
#endif
            } else {
                int32_t re = sym_freq_[0];
                int32_t im = sym_freq_[1];
                constexpr size_t kGateEarly = static_cast<size_t>(kGateBias);
                constexpr size_t kGateCentre = static_cast<size_t>(64 + kGateBias);
                constexpr size_t kGateLate = static_cast<size_t>(128 + kGateBias);
                static_assert((kGateEarly & 3u) == (kGateCentre & 3u) &&
                                  (kGateCentre & 3u) == (kGateLate & 3u),
                              "all three early-late gate taps share stride phase");
                uint32_t en = sym0_en_;
                for (size_t s = c_from; s < end; ++s) {
                    const size_t gn = s - dab::kFftSize;
#if defined(__ARM_FEATURE_SIMD32)
                    const uint32_t pa = iq8_pack(&guard_[gn]);
                    const uint32_t pb = iq8_pack(&src[s - pos]);
                    const int32_t pr = dsp_smuad(pb, pa);
                    const int32_t pi = dsp_smusdx(pa, pb);
                    re += pr;
                    im += pi;
                    en += static_cast<uint32_t>(dsp_smuad(pa, pa)) + static_cast<uint32_t>(dsp_smuad(pb, pb));
#else
                    const auto& a = guard_[gn];
                    const int32_t bi = src[s - pos].real();
                    const int32_t bq = src[s - pos].imag();
                    const int32_t pr = bi * a.i + bq * a.q;
                    const int32_t pi = bq * a.i - bi * a.q;
                    re += pr;
                    im += pi;
                    en += static_cast<uint32_t>(static_cast<int32_t>(a.i) * a.i + static_cast<int32_t>(a.q) * a.q +
                                                bi * bi + bq * bq);
#endif
                    if ((gn & 3u) == (kGateEarly & 3u)) {
#ifdef PRALINE
                        if (gn >= kGateEarly && gn < kGateEarly + 256u) {
                            gate_re_[0] += pr;
                            gate_im_[0] += pi;
                        }
                        if (gn >= kGateCentre && gn < kGateCentre + 256u) {
                            gate_re_[1] += pr;
                            gate_im_[1] += pi;
                        }
                        if (gn >= kGateLate && gn < kGateLate + 256u) {
                            gate_re_[2] += pr;
                            gate_im_[2] += pi;
                        }
#else
                        static constexpr uint16_t kGateBase[3] = {kGateEarly, kGateCentre, kGateLate};
                        for (size_t g = 0; g < 3; ++g) {
                            if (gn >= kGateBase[g] && gn < kGateBase[g] + 256u) {
                                gate_re_[g] += pr;
                                gate_im_[g] += pi;
                            }
                        }
#endif
                    }
                }
                sym0_en_ = en;
                sym_freq_[0] = re;
                sym_freq_[1] = im;
            }
        }

        block_power_ = power;
        block_fill_ += n;
        symbol_fill_ = end;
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
         * rather than after it. kPreRollSamples (128) fits strictly inside
         * guard_ (504) and before kWindowStart (312). */
        static_assert(kPreRollSamples <= kWindowStart && kPreRollSamples <= dab::kGuardSamples,
                      "preroll must stay within guard_ before the transform window");
        symbol_fill_ = 0;
        for (size_t n = fine_phase_; n < kPreRollSamples; n++)
            guard_[symbol_fill_++] = preroll_[(preroll_write_ + n) % kPreRollSamples];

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

        begin_symbol();

        Job job{};
        job.kind = JobKind::FrameStart;
        job.index = fic_rotate_;
        push_job(job);
    }
}

namespace {
uint32_t gate_energy(int32_t re, int32_t im) {
    const int64_t mag2 = static_cast<int64_t>(re) * re + static_cast<int64_t>(im) * im;
    return static_cast<uint32_t>(mag2 >> 20);
}
}  // namespace

/* Decides whether the upcoming symbol needs a transform slot and clears its
 * streaming guard-correlation accumulators. */
void DabProcessor::begin_symbol() {
    const size_t fic_first = fic_start_;
    const size_t cw_first_bit = static_cast<size_t>(fic_rotate_) * dab::kFicPuncturedBits;
    const size_t cw_last_bit = cw_first_bit + dab::kFicPuncturedBits - 1;
    const size_t pair_first = cw_first_bit / kSoftBitsPerSymbol;
    const size_t pair_last = cw_last_bit / kSoftBitsPerSymbol;

    const bool fic_this_frame = !msc_on_ || (fic_duty_ == 0);
    sym_want_fic_ = fic_this_frame &&
                    symbol_index_ + 1 >= fic_first + pair_first &&
                    symbol_index_ <= fic_first + pair_last;
    sym_want_fic_last_ = sym_want_fic_ && (symbol_index_ == fic_first + pair_last);
    sym_want_msc_ = msc_on_ && symbol_index_ >= dab::kFicSymbols &&
                    (msc_symbol_wanted(symbol_index_) || msc_symbol_wanted(symbol_index_ + 1));
    sym_want_prs_ = false;
    if (symbol_index_ == 0 && ++prs_frame_ >= kPrsFrameDivider) {
        prs_frame_ = 0;
        sym_want_prs_ = true;
    }

    const bool need_slot = sym_want_fic_ || sym_want_msc_ || sym_want_prs_;
    write_slot_ = need_slot ? find_free_slot() : kNoSlot;

    sym_freq_[0] = 0;
    sym_freq_[1] = 0;
    if (symbol_index_ == 0) {
        sym0_en_ = 0;
        sym0_power_sum_ = 0;
        gate_re_[0] = gate_re_[1] = gate_re_[2] = 0;
        gate_im_[0] = gate_im_[1] = gate_im_[2] = 0;
    }
}

/* From every other sample of symbol 0's useful part: as many doublings as keep
 * the mean power at most kFftBoostPower. */
void DabProcessor::set_fft_boost() {
    const uint32_t mean = sym0_power_sum_ / (dab::kFftSize / 2);
    uint8_t boost = 0;
    while (boost < kFftBoostMax && (mean << (2 * (boost + 1))) <= kFftBoostPower)
        ++boost;
    fft_boost_ = boost;
}

/* The frame's control loop runs here, on the streamed guard correlations; what
 * needs a transform is already in slots_[write_slot_]. */
void DabProcessor::on_symbol_complete() {
    /* Symbol 0 is skipped, as the references do. */
    if (symbol_index_ != 0) {
        freq_acc_re_ += sym_freq_[0] >> 6;
        freq_acc_im_ += sym_freq_[1] >> 6;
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
            const uint32_t early = gate_energy(gate_re_[0], gate_im_[0]);
            const uint32_t centre = gate_energy(gate_re_[1], gate_im_[1]);
            const uint32_t late = gate_energy(gate_re_[2], gate_im_[2]);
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
        guard_quality_ = 0;
        if (sym0_en_ > 0) {
            const float re_f = static_cast<float>(sym_freq_[0]);
            const float im_f = static_cast<float>(sym_freq_[1]);
            const float energy_f = 0.5f * static_cast<float>(sym0_en_);
            const float ratio = __builtin_sqrtf(re_f * re_f + im_f * im_f) / energy_f;
            const uint32_t scaled = static_cast<uint32_t>(ratio * 1000.0f);
            guard_quality_ = static_cast<uint16_t>(scaled > 0xFFFF ? 0xFFFF : scaled);
        }
        float error = (freq_acc_n_ >= kFreqAccMinSymbols)
                          ? dab::frequency_offset_from_sum(freq_acc_re_, freq_acc_im_)
                          : dab::frequency_offset_from_sum(sym_freq_[0], sym_freq_[1]);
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
        job.flags = static_cast<uint8_t>((fft_boost_ & 0x0Fu) | (corrector_primed_ ? kJobSetOffset : 0u));
        job.arg.offset_hz = corrector_offset_;
        push_job(job);
    }

    const bool want_fic = sym_want_fic_;
    const bool want_msc = sym_want_msc_;
    const bool want_prs = sym_want_prs_;
    const bool want_transform = want_fic || want_msc;
    const uint8_t refs = static_cast<uint8_t>((want_transform ? 1 : 0) + (want_prs ? 1 : 0));
    /* Room for this symbol's jobs, else the window is not taken: a slot whose
     * job was dropped would never come back. */
    const bool room = jobs_head_ - jobs_tail_ + 4 <= kJobs;
    uint8_t slot = kNoSlot;
    if (write_slot_ != kNoSlot && refs != 0 && room) {
        slot = write_slot_;
        barrier();
        slot_refs_[slot] = refs;
    }
    write_slot_ = kNoSlot;

    /* The correlation first: the transform writes its demap over the window. */
    if (want_prs && slot != kNoSlot) {
        Job job{};
        job.kind = JobKind::Prs;
        job.slot = slot;
        job.flags = grid_epoch_;
        push_job(job);
    }
    if (want_transform) {
        Job job{};
        job.kind = JobKind::Transform;
        job.slot = slot;
        job.index = static_cast<uint8_t>(symbol_index_);
        if (want_fic)
            job.flags = static_cast<uint8_t>(kJobFic | (sym_want_fic_last_ ? kJobFicLast : 0));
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
    else
        begin_symbol();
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

    /* A re-hunt whose Reset the worker cannot take yet waits a frame. */
    if ((!grid_never_decoded && !grid_prs_dead &&
         (frames_since_hunt_ < kFramesBeforeRehunt || keep_lock)) ||
        !job_room(1)) {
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
    const uint32_t tail = jobs_tail_;
    if (tail != jobs_head_) {
        barrier();
        const Job job = jobs_[tail & (kJobs - 1)];
        barrier();
        jobs_tail_ = tail + 1;
        run_job(job);
        return true;
    }
#ifndef PRALINE
    if (audio_ring_.factor() == 1 && advance_audio_decode())
        return true;
#endif
    if (viterbi_.busy()) {
        advance_viterbi();
    } else if (fic_ready_) {
        start_fic_codeword();
    } else if (msc_pending_) {
        msc_pending_ = false;
        start_msc_codeword();
#ifdef PRALINE
    } else if (sbr_pending_) {
        finish_sbr();
#endif
    } else {
        return advance_audio_decode();
    }

    return true;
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
            if ((job.flags & kJobSetOffset) != 0)
                corrector_.set_offset(job.arg.offset_hz);
            corrector_.set_boost(job.flags & 0x0Fu);
            break;
        case JobKind::Configure: {
            const uint32_t p = job.arg.packed_config;
            PendingConfig cfg{};
            cfg.start_cu = static_cast<uint16_t>(p & 0x3FFu);
            cfg.size_cu = static_cast<uint16_t>((p >> 10) & 0x3FFu);
            cfg.protection_level = static_cast<uint8_t>((p >> 20) & 0x7u);
            cfg.protection_option_b = ((p >> 23) & 1u) != 0;
            cfg.is_dab_plus = ((p >> 24) & 1u) != 0;
            configure_job(cfg);
            break;
        }
        case JobKind::Reset:
            reset_job((job.flags & kJobRehunt) != 0);
            break;
    }
}

void DabProcessor::configure_job(const PendingConfig& config) {
    msc_enabled_ = false;
    msc_schedule_ = dab::MscSchedule{};
    msc_pending_ = false;
    if (viterbi_owner_ == ViterbiOwner::Msc) {
        viterbi_.reset();
        viterbi_owner_ = ViterbiOwner::None;
    }
#ifdef PRALINE
    audio_tier_ = 0;
#endif
    aac_lc_.reset();
    aac_lc_configured_ = false;
    audio_unsupported_ = false;
#ifdef PRALINE
    /* Until the new service's header says otherwise: the status must not
     * carry the last one's SBR. */
    sbr_pending_ = false;
    sbr_active_ = false;
#endif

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
#ifdef PRALINE
    /* The decoder is configured once the first superframe header parses and
     * its stream parameters are known. Classic DAB is Layer II, which this
     * receiver does not decode; tier 1 would feed it to the AAC decoder. */
    audio_tier_ = config.is_dab_plus ? 2 : 0;
#endif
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
    /* Shared trellis: advance_viterbi() gates on busy(), not msc_enabled_. */
    viterbi_.reset();
    viterbi_owner_ = ViterbiOwner::None;
    msc_pending_ = false;
    carriers_mean_mag_ = 0;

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
#ifdef PRALINE
        /* Lands bit-reversed with the radix-2 stage done: two passes fewer. */
        corrector_.apply_fft_input(slots_[job.slot].data(), fft_.data());
#else
        corrector_.apply(slots_[job.slot].data(), fft_.data(), dab::kFftSize);
#endif
        corrector_.advance(dab::kSymbolSamples - kWindowStart - dab::kFftSize);
        /* The window is in fft_ now, so the slot takes the demap, in place: this
         * job is its last reader (symbol 0's correlation is queued first). */
        int8_t* const soft = reinterpret_cast<int8_t*>(slots_[job.slot].data());

#ifdef PRALINE
        dab::fft2048_from_stage2(fft_.data());
#else
        dab::fft2048(fft_.data(), nullptr);
#endif

        /* Fused frequency deinterleave (generated on the fly), optional r4
         * accumulation, DQPSK demap, and in-place reference update. Adding
         * 1536 (= kFftSize - 1024 + kFftSize/4) absorbs the fs/4 front end. */
        const int16_t shift = static_cast<int16_t>(dab::carrier_shift) - dab::kCarrierShiftBias;
        const size_t bin_base = static_cast<size_t>(1536 + shift) & (dab::kFftSize - 1);

        dab::demap_from_fft(fft_.data(), bin_base, carriers_.data(), &carriers_mean_mag_,
                            chained, chained ? soft : nullptr,
                            fic ? &r4_acc_re_ : nullptr,
                            fic ? &r4_acc_im_ : nullptr,
                            fic ? &r4_count_ : nullptr);

        if (chained) {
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
        prs_timing_epoch_ = job.flags;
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

    /* Guard against overwriting fic_soft_ if an earlier FIC were still running. */
    if (viterbi_.busy() && viterbi_owner_ == ViterbiOwner::Fic)
        return;

    /* Both pair boundaries (3072) and codeword boundaries (2304) are multiples
     * of 256 (hence 8), so the slice always packs onto 3-byte boundaries. */
    dab::pack_codes_3bit(&soft[from - pair_first_bit], &fic_soft_[(from - cw_first_bit) / 8 * 3], to - from);
    fic_fill_ += to - from;

    if (fic_fill_ < dab::kFicPuncturedBits)
        return;

    /* Complete: decoded between jobs on the shared Viterbi decoder. */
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

void DabProcessor::start_fic_codeword() {
    fic_ready_ = false;

    if (!depuncture_.init_fic(fic_soft_.data()))
        return;
    if (!viterbi_.begin_stream(dab::kFicMotherBits, decoded_.data(), decoded_.size()))
        return;
    viterbi_owner_ = ViterbiOwner::Fic;
}

void DabProcessor::finish_fic_decode() {
    if (viterbi_.payload_bits() != dab::kFicPayloadBits)
        return;

    /* Energy dispersal runs continuously over the whole 768-bit codeword, not
     * restarted per FIB. Restarting it would leave FIBs 1 and 2 at the wrong
     * PRBS phase and only the first of every three would pass CRC. */
    dab::prbs_descramble(decoded_.data(), dab::kFicPayloadBits / 8);

    for (size_t f = 0; f < 3; f++) {
        const uint8_t* fib = &decoded_[f * dab::kFibBytes];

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
}

void DabProcessor::decode_cif() {
    if (!msc_enabled_ || !msc_schedule_.valid)
        return;

    /* Deinterleaves in place; msc_in_ then holds the deinterleaved CIF.
     * Nothing comes out until the 15-CIF delay lines have filled. */
    const bool deinterleaved = deinterleaver_.push_packed(msc_in_.data());
    if (!deinterleaved)
        return;

    /* If the shared trellis is busy, leave this CIF pending in msc_in_ until
     * the current codeword finishes. */
    if (viterbi_.busy()) {
        msc_pending_ = true;
        return;
    }

    start_msc_codeword();
}

/* Snapshot the deinterleaved CIF in msc_in_ into 3-bit msc_coded_ and start
 * streaming it into the shared trellis. */
bool DabProcessor::start_msc_codeword() {
    dab::pack_nibbles_to_3bit(msc_in_.data(), msc_coded_.data(), msc_schedule_.punctured_bits);
    if (!depuncture_.init_msc(msc_schedule_, msc_coded_.data()))
        return false;
    if (!viterbi_.begin_stream(msc_schedule_.mother_bits, decoded_.data(), decoded_.size()))
        return false;
    viterbi_owner_ = ViterbiOwner::Msc;
    return true;
}

void DabProcessor::finish_msc_decode() {
    if (viterbi_.payload_bits() != msc_schedule_.payload_bits)
        return;

    const size_t payload_bytes = viterbi_.payload_bits() / 8;
    dab::prbs_descramble(decoded_.data(), payload_bytes);
    handle_logical_frame(decoded_.data(), payload_bytes);
}

/* A slice of the active codeword (FIC or MSC); false when idle. */
bool DabProcessor::advance_viterbi() {
    if (!viterbi_.busy())
        return false;

    dab::ViterbiDecoder::Soft slice[kViterbiSlice];
    const size_t n = depuncture_.next(slice, kViterbiSlice);
    if (n == 0) {
        viterbi_.reset();
        viterbi_owner_ = ViterbiOwner::None;
        return true;
    }

    const bool done = viterbi_.advance_chunk(slice, n);
    if (!done)
        return true;

    const ViterbiOwner owner = viterbi_owner_;
    viterbi_owner_ = ViterbiOwner::None;
    if (owner == ViterbiOwner::Fic)
        finish_fic_decode();
    else if (owner == ViterbiOwner::Msc)
        finish_msc_decode();
    return true;
}

void DabProcessor::handle_logical_frame(const uint8_t* data, size_t length) {
#ifdef PRALINE
    if (!msc_is_dab_plus_) {
        /* Classic DAB: the logical frame is one MPEG Layer II frame, 1152
         * samples of 48 kHz audio, with its PAD at the end. */
        decode_audio(data, length);
        emit_pad(data, length);
        return;
    }
#else
    (void)length;
    if (!msc_is_dab_plus_)
        return;
#endif

    static_assert(sizeof(fft_) >= sizeof(dab::ReedSolomon), "fft_ holds RS tables during superframe parse");
    if (!superframe_.push_logical_frame(data, fft_.data()))
        return;

    {
        const auto& h = superframe_.header();
        const uint32_t core_rate = h.core_sample_rate();
        const uint8_t channels = h.aac_channel_mode ? 2 : 1;
#ifdef PRALINE
        const uint32_t first = uint32_t(msc_start_cu_) * 64u / 3072u;
        const uint32_t last = (uint32_t(msc_start_cu_ + msc_size_cu_) * 64u - 1u) / 3072u;
        const bool want_sbr = h.sbr_flag && core_rate == 24000 && last - first + 1u <= 3u;
#endif
        /* The service may change its stream parameters, or the first header
         * may have been a firecode false positive: follow the header. */
        if (aac_lc_configured_ && (core_rate != aac_core_rate_ || channels != aac_channels_
#ifdef PRALINE
                                   || want_sbr != sbr_active_
#endif
                                   )) {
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
            /* The codec stays at 48 kHz: factor 1 for 48 kHz AAC-LC or SBR,
             * 3:2 for 32 kHz AAC-LC, 2 for 24 kHz core, 3 for 16 kHz core. */
            uint8_t factor = h.sbr_flag ? (h.dac_rate ? 2 : 3)
                                        : (h.dac_rate ? 1 : dab::AudioRing::kFactor32k);
#ifdef PRALINE
            sbr_active_ = want_sbr;
            sbr_.reset();
            sbr_pending_ = false;
            if (sbr_active_)
                factor = 1;
#endif
            if (aac_lc_configured_)
                audio_ring_.set_factor(factor);
        }
        audio_unsupported_ = !aac_lc_configured_;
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
#ifdef PRALINE
    const size_t slots = sbr_active_ ? 2 : 1;
#else
    const size_t slots = 1;
#endif
    if (pending_unit_next_ >= pending_unit_count_ || audio_ring_.free_slots() < slots)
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

/* With SBR (Pro) the core goes into the second of two free slots; a later
 * worker step (finish_sbr) reads all of it and writes 1,920 samples at 48 kHz
 * across both. The priming unit runs through SBR too, so its filter state and
 * delta coding follow the stream from the first unit, but is not played. */
bool DabProcessor::decode_audio(const uint8_t* frame, size_t length) {
#ifdef PRALINE
    if (audio_tier_ == 0)
        return false;
#endif

    if (!aac_lc_configured_)
        return false;

    /* Straight into the free slot. No expansion here: the interrupt makes the
     * 48 kHz samples as it hands them to the codec. */
    int16_t* slot = nullptr;
#ifdef PRALINE
    int16_t* first = nullptr;
    if (sbr_active_) {
        if (!audio_ring_.writable_pair(first, slot))
            return false;
    } else
#endif
        slot = audio_ring_.writable();
    if (slot == nullptr)
        return false;
    bool parsed_r = false;
    const size_t nr = aac_lc_.decode(frame, length, slot, &parsed_r);
    if (!parsed_r)
        return false;
#ifdef PRALINE
    emit_aac_pad(frame, length);
    if (first != nullptr) {
        size_t bit, end;
        bool crc, cpe;
        if (aac_lc_.sbr_payload(bit, end, crc, cpe))
            sbr_.parse(frame, length, bit, end, crc, cpe);
        else
            sbr_.skip_frame();
        sbr_first_ = first;
        sbr_slot_ = slot;
        sbr_play_ = nr == dab::AudioRing::kCore;
        sbr_pending_ = true;
        return true;
    }
#endif
    if (nr != dab::AudioRing::kCore)
        return true; /* the first unit only primes the overlap */
    audio_ring_.commit();
    return true;
}

#ifdef PRALINE
void DabProcessor::finish_sbr() {
    sbr_pending_ = false;
    static_assert(sizeof(fft_) >= dab::SbrDecoder::kScratchFloats * sizeof(float), "SBR borrows fft_");
    sbr_.process(sbr_slot_, sbr_first_, sbr_slot_, reinterpret_cast<float*>(fft_.data()));
    if (!sbr_play_)
        return;
    audio_ring_.commit();
    audio_ring_.commit();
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
#endif

void DabProcessor::publish_status(bool locked) {
    uint16_t msc_state = 0;
    if (msc_enabled_)
        msc_state = static_cast<uint16_t>(1u | (msc_is_dab_plus_ ? 2u : 0u) | (audio_unsupported_ ? 4u : 0u) |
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

/* The processor is heap allocated, outside the linker's RAM figure: the M4
 * bank less 31,360 B of statics and stacks (~13.3 KB), the baseband thread's
 * 16 KB ring and the RSSI buffer allocated after it (~18.1 KB). That is 58,752
 * in an 88 KB HackRF One bank and 99,712 in the Pro's 128 KB. */
static_assert(sizeof(DabProcessor) <= PORTAPACK_M4_RAM_SIZE - 31360,
              "DabProcessor no longer fits in the M4 bank alongside statics and stacks");

int main() {
    dab::audio_out::init();

    EventDispatcher event_dispatcher{std::make_unique<DabProcessor>()};
    event_dispatcher.run();
    return 0;
}
