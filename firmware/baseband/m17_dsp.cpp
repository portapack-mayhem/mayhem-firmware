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

#include "m17_dsp.hpp"

#include "simd.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace m17 {

namespace {

// Demodulator tuning & tracking constants (all Q10 unless noted)
constexpr int32_t kMinGainQ10 = 461;                  // 0.45x nominal deviation
constexpr int32_t kMaxGainQ10 = 2048;                 // 2.00x nominal deviation
constexpr int32_t kMaxDcQ10 = 5632;                   // +-5.5 symbols (~4.4 kHz CFO)
constexpr uint8_t kSyncTrackTol = 4u;                 // +-4 samples around 80-sample locked sync gap
constexpr int kPeakHoldSamples = 4;                   // Peak-finder hold window during unlocked acquisition
constexpr uint8_t kMaxFlywheelMisses = 3u;            // Coast up to 3 faded stream syncwords (120 ms)
constexpr uint32_t kIdleTimeoutSamples = 12000u;      // ~250 ms @ 48 kHz
constexpr uint32_t kMaxStreamViterbiCost = 6500000u;  // Pure noise averages ~8.9e6
constexpr uint32_t kMaxPacketViterbiCost = 8800000u;  // Pure noise averages ~12.1e6
constexpr uint8_t kMaxBadStreamFrames = 8u;
constexpr int kInvGainShift = 14;  // Q14 reciprocal shift for per-symbol normalization
constexpr int kCorrNormBits = 21;  // Keep (num << 10) within uint32_t for 32-bit UDIV
constexpr uint64_t kMinSyncEnergyQ20 = 4ULL << 20;
constexpr int16_t kEotThreshQ10 = 881;     // r^2 >= 0.86 (strict for lower variance S2 = 31.5)
constexpr int16_t kLockedThreshQ10 = 737;  // r^2 >= 0.72 while frame-locked
constexpr int16_t kAcqThreshQ10 = 860;     // r^2 >= 0.84 during unlocked acquisition

inline int16_t sat16(int32_t v) {
#if defined(LPC43XX_M4)
    return static_cast<int16_t>(__SSAT(v, 16));
#else
    return (v > INT16_MAX) ? static_cast<int16_t>(INT16_MAX)
                           : ((v < INT16_MIN) ? static_cast<int16_t>(INT16_MIN) : static_cast<int16_t>(v));
#endif
}

// 81-tap symmetric RRC half-table (alpha=0.5, span=8, sps=10) scaled by 1/sqrt(10) for unit RX DC gain in Q15.
// Shared by RX matched filter (>> 15) and TX polyphase shaper (* 10 >> 5 -> Q10).
alignas(4) constexpr int16_t kRrcHalfQ15[41] = {
    -33,
    -30,
    -20,
    -4,
    16,
    35,
    49,
    55,
    50,
    34,
    10,
    -18,
    -44,
    -61,
    -64,
    -49,
    -18,
    26,
    75,
    116,
    139,
    132,
    88,
    5,
    -111,
    -246,
    -378,
    -482,
    -528,
    -491,
    -348,
    -88,
    287,
    763,
    1313,
    1896,
    2467,
    2976,
    3378,
    3636,
    3725};

// Exploit even symmetry of the linear-phase RRC kernel: h[i] == h[80 - i].
constexpr int16_t rrc_q15_at(size_t idx) {
    return kRrcHalfQ15[(idx > RRC_TAPS / 2) ? (RRC_TAPS - 1u - idx) : idx];
}

// Precomputed zero-mean syncword templates in exact Q2/Q1 scaling.
// Subtracting the template mean decouples least-squares gain from dc (CFO),
// making sync correlation invariant to frequency offset and TX deviation.
// Scaling: mean_q2 = 4 * mean(s), s_zm_q2 = 4 * (s - mean(s)), s2_q1 = 2 * S2
// where S2 = sum((s - mean(s))^2).
struct SyncTemplate {
    int8_t mean_q2;
    int8_t s_zm_q2[SYM_PER_SWD];
    uint8_t s2_q1;
};

constexpr SyncTemplate kSyncTemplates[3] = {
    // 0: LSF 0x55F7 -> [+3,+3,+3,+3,-3,-3,+3,-3], mean = +0.75, S2 = 67.5
    // (Stream 0xFF5D is its exact negation, handled by negative dot product)
    {3, {9, 9, 9, 9, -15, -15, 9, -15}, 135},
    // 1: Packet 0x75FF -> [+3,-3,+3,+3,-3,-3,-3,-3], mean = -0.75, S2 = 67.5
    {-3, {15, -9, 15, 15, -9, -9, -9, -9}, 135},
    // 2: EOT 0x555D -> [+3,+3,+3,+3,+3,+3,-3,+3], mean = +2.25, S2 = 31.5
    {9, {3, 3, 3, 3, 3, 3, -21, 3}, 63},
};

// Pure integer Q10 soft-decision 4FSK slicer + derandomizer + QPP deinterleaver
// matching libm17's slice_derandomize_deinterleave() (ideal symbols: {-3, -1, +1, +3} * Q10_ONE).
// M17 Gray dibit map: +1 -> 00, +3 -> 01, -1 -> 10, -3 -> 11.
//   b1 (sign bit):      ramps 0 -> 0xFFFF linearly as x drops from +1 to -1.
//   b0 (magnitude bit): ramps 0 -> 0xFFFF linearly as |x| rises from +1 to +3.
void slice_derandomize_deinterleave_q10(uint16_t out[2 * SYM_PER_PLD], const int16_t inp[SYM_PER_PLD]) {
    auto soft_ramp = [](int32_t v) -> uint16_t {
        if (v <= 0) return 0x0000u;
        if (v >= 2 * Q10_ONE) return UINT16_MAX;
        return static_cast<uint16_t>((v * static_cast<int32_t>(UINT16_MAX)) >> (Q10_SHIFT + 1));
    };

    // QPP (45*k + 92*k^2) mod 368: for even k = 2*i, 92*4*i^2 == 0 (mod 368), so
    // idx(2*i) = 90*i mod 368 and idx(2*i + 1) = (idx(2*i) + 137) mod 368.
    constexpr size_t N = 2 * SYM_PER_PLD;  // 368
    size_t idx0 = 0;
    for (size_t i = 0; i < SYM_PER_PLD; i++) {
        const int32_t x = inp[i];
        uint16_t b0 = soft_ramp(std::abs(x) - Q10_ONE);
        uint16_t b1 = soft_ramp(Q10_ONE - x);

        // Soft-bit PRBS derandomization: XOR with 1 inverts probability (UINT16_MAX - b).
        const uint8_t r = static_cast<uint8_t>(rand_seq[i >> 2] << (2u * (i & 3u)));
        if (r & 0x80u) b1 = static_cast<uint16_t>(UINT16_MAX - b1);
        if (r & 0x40u) b0 = static_cast<uint16_t>(UINT16_MAX - b0);

        size_t idx1 = idx0 + 137u;
        if (idx1 >= N) idx1 -= N;
        out[idx0] = b1;
        out[idx1] = b0;
        idx0 += 90u;
        if (idx0 >= N) idx0 -= N;
    }
}

}  // namespace

/* RrcTxFilter ***********************************************************/

void RrcTxFilter::reset() {
    memset(static_cast<void*>(this), 0, sizeof(*this));
}

// Polyphase 10x upsampling (4.8 ksym/s -> 48 kHz) over the 9-symbol circular history.
// Avoids zero-stuffing multiplies: phase 0 spans 9 taps (0, 10, ..., 80); phases 1..9 span 8 taps.
void RrcTxFilter::push_symbol(int8_t sym, int16_t out_q10[RRC_SPS]) {
    sym_hist_[pos_] = sym;

    for (size_t p = 0; p < RRC_SPS; p++) {
        int32_t acc = 0;
        const size_t k_max = (p == 0) ? RRC_POLY_LEN : (RRC_POLY_LEN - 1u);
        size_t idx = pos_;
        for (size_t k = 0; k < k_max; k++) {
            acc += static_cast<int32_t>(sym_hist_[idx]) * rrc_q15_at(p + k * RRC_SPS);
            idx = (idx == 0) ? (RRC_POLY_LEN - 1u) : (idx - 1u);
        }
        // kRrcHalfQ15 is scaled by 2^15 / sqrt(10); TX gain is sqrt(10), so Q10 = acc * 10 * 2^10 / 2^15 = acc * 10 / 32
        out_q10[p] = static_cast<int16_t>((acc * 10 + 16) >> 5);
    }

    if (++pos_ >= RRC_POLY_LEN) pos_ = 0;
}

/* M17Demodulator ********************************************************/

void M17Demodulator::reset() {
    const Callbacks cb = cb_;
    memset(static_cast<void*>(this), 0, sizeof(*this));
    cb_ = cb;
}

// 81-tap symmetric RRC matched filter on 48 kHz FM-demodulated Q10 samples.
// Double-buffered delay line eliminates wrap checks; symmetric taps halve loads (40 dual-MAC SIMD ops on M4, 41 folded MACs on scalar).
int16_t M17Demodulator::run_rrc(int16_t x_q10) {
    const size_t p = rrc_pos_ + RRC_TAPS;
    rrc_buf_[rrc_pos_] = x_q10;
    rrc_buf_[p] = x_q10;

    constexpr size_t half = RRC_TAPS / 2;  // 40
    static_assert((half % 2u) == 0u, "SIMD RRC loop requires even half-tap count");
    int32_t acc = static_cast<int32_t>(rrc_buf_[p - half]) * kRrcHalfQ15[half];
#if defined(LPC43XX_M4)
    // Process 2 symmetric tap pairs (4 taps) per iteration via 1-cycle SMLAD/SMLADX with
    // full 32-bit accumulation (zero 16-bit pre-add overflow risk, bit-exact to scalar loop).
    // pa decrements from rrc_buf_ + p + 1 (one-past-end, dereferenced only after pa -= 2),
    // so *pa holds {rrc_buf_[p - i - 1] (lo), rrc_buf_[p - i] (hi)}, matched by crossed SMLADX.
    const int16_t* pa = rrc_buf_ + p + 1u;
    const int16_t* pb = &rrc_buf_[p - (RRC_TAPS - 1u)];
    const int16_t* ph = kRrcHalfQ15;
    const int16_t* const ph_end = kRrcHalfQ15 + half;
    while (ph < ph_end) {
        pa -= 2;
        const vec2_s16 h = load_vec2(ph);
        acc = smlad(load_vec2(pb), h, acc);
        acc = smladx(load_vec2(pa), h, acc);
        ph += 2;
        pb += 2;
    }
#else
    const int16_t* pa = &rrc_buf_[p];
    const int16_t* pb = &rrc_buf_[p - (RRC_TAPS - 1u)];
    for (size_t i = 0; i < half; i++) {
        acc += (static_cast<int32_t>(pa[-static_cast<ptrdiff_t>(i)]) + pb[i]) * kRrcHalfQ15[i];
    }
#endif

    if (++rrc_pos_ >= RRC_TAPS) rrc_pos_ = 0;
    // Rounded Q25 -> Q10 shift (16384 = 2^14; divides out Q15 tap scale)
    return sat16((acc + 16384) >> 15);
}

// Least-squares syncword correlator over 8 symbol-spaced RRC outputs (71-sample span).
// Fits x[k] ~= gain * s[k] + dc and scores each template by squared Pearson correlation r^2.
M17Demodulator::SyncCandidate M17Demodulator::correlate_sync() const {
    // Extract 8 symbol-spaced samples (oldest -> newest) and compute Q10 window mean
    int32_t x[SYM_PER_SWD];
    int32_t sum_x = 0;
    const int16_t* sp = &sync_buf_[sync_pos_ + RRC_SPS - 1u];
    for (size_t k = 0; k < SYM_PER_SWD; k++, sp += RRC_SPS) {
        x[k] = *sp;
        sum_x += *sp;
    }
    const int32_t mean_x = (sum_x + 4) >> 3;

    // Remove mean and accumulate Q20 AC energy sum((x - mean_x)^2)
    uint64_t x2_q20 = 0;
    for (size_t k = 0; k < SYM_PER_SWD; k++) {
        const int32_t d = x[k] - mean_x;
        x[k] = d;
        x2_q20 += static_cast<uint64_t>(static_cast<int64_t>(d) * d);
    }
    // Reject flat/silent windows (energy < 4.0 symbols^2) before correlating
    if (x2_q20 < kMinSyncEnergyQ20) return {};

    SyncCandidate best{};
    // Only test EOT (index 2) while actively receiving a stream or packet
    const size_t num_templates = (link_state_ != LinkState::Idle) ? 3u : 2u;
    const bool locked = (rx_phase_ == RxPhase::TrackSync);
    for (size_t t = 0; t < num_templates; t++) {
        const auto& tmpl = kSyncTemplates[t];
        // dot_q12 = sum(d_q10 * s_zm_q2) = 2^12 * dot(d, s_zm)
        int32_t dot_q12 = 0;
        for (size_t k = 0; k < SYM_PER_SWD; k++) dot_q12 += x[k] * static_cast<int32_t>(tmpl.s_zm_q2[k]);

        // Stream 0xFF5D == -LSF 0x55F7: reuse the LSF dot product when negative
        SyncKind kind = (t == 0u) ? SyncKind::Lsf : ((t == 1u) ? SyncKind::Packet : SyncKind::Eot);
        int32_t mean_q2 = tmpl.mean_q2;
        if (t == 0u && dot_q12 < 0) {
            dot_q12 = -dot_q12;
            mean_q2 = -mean_q2;
            kind = SyncKind::Stream;
        }
        if (dot_q12 <= 0) continue;

        // Least-squares gain: den_g = 2 * s2_q1 = 4 * S2 -> gain_q10 = 2^10 * dot / S2
        const int32_t den_g = static_cast<int32_t>(tmpl.s2_q1) * 2;
        const int32_t gain_q10 = (dot_q12 + (den_g >> 1)) / den_g;
        if (gain_q10 < kMinGainQ10 || gain_q10 > kMaxGainQ10) continue;

        // Least-squares DC (CFO) offset: dc_q10 = mean_x - gain * mean(s)
        const int32_t dc_q10 = mean_x - ((gain_q10 * mean_q2 + 2) >> 2);
        if (dc_q10 < -kMaxDcQ10 || dc_q10 > kMaxDcQ10) continue;

        // Squared Pearson r^2 = dot^2 / (S2 * sum(d^2)) in Q24:
        //   num = dot_q12^2 = 2^24 * dot^2
        //   den = (s2_q1 * x2_q20) << 3 = (2 * S2) * (2^20 * sum(d^2)) * 8 = 2^24 * S2 * sum(d^2)
        // Shift both into kCorrNormBits (21) so (num << 10) fits in uint32_t for a single 32-bit UDIV.
        uint64_t num = static_cast<uint64_t>(static_cast<int64_t>(dot_q12) * dot_q12);
        uint64_t den = (static_cast<uint64_t>(tmpl.s2_q1) * x2_q20) << 3;
        const uint32_t den_hi = static_cast<uint32_t>(den >> 32);
        const int sh = (den_hi != 0u) ? ((64 - kCorrNormBits) - __builtin_clz(den_hi))
                                      : ((32 - kCorrNormBits) - __builtin_clz(static_cast<uint32_t>(den)));
        if (sh > 0) {
            num >>= sh;
            den >>= sh;
        }
        const uint32_t den32 = static_cast<uint32_t>(den);
        const int16_t score_q10 = static_cast<int16_t>(((static_cast<uint32_t>(num) << 10) + (den32 >> 1)) / den32);
        const int16_t thresh_q10 = (kind == SyncKind::Eot) ? kEotThreshQ10 : (locked ? kLockedThreshQ10 : kAcqThreshQ10);
        if (score_q10 >= thresh_q10 && score_q10 > best.score) {
            best = {kind, score_q10, static_cast<int16_t>(dc_q10), static_cast<int16_t>(gain_q10)};
        }
    }
    return best;
}

__attribute__((noinline)) void M17Demodulator::start_collecting(const SyncCandidate& cand, size_t delay, bool smooth) {
    rx_phase_ = RxPhase::Collect;
    active_kind_ = cand.kind;
    int16_t dc_q10 = cand.dc;
    int16_t gain_q10 = cand.gain;
    if (smooth) {
        // IIR-smooth syncword DC/gain (0.75 * old + 0.25 * new) to suppress 8-symbol noise jitter
        dc_q10 = static_cast<int16_t>((3 * static_cast<int32_t>(active_dc_) + dc_q10 + 2) >> 2);
        gain_q10 = static_cast<int16_t>((3 * static_cast<int32_t>(active_gain_) + gain_q10 + 2) >> 2);
    }
    active_dc_ = dc_q10;
    active_gain_ = gain_q10;
    // Precompute Q14 reciprocal (round(2^(Q10+Q14) / gain_q10)) so per-symbol normalization avoids division
    active_inv_gain_q14_ = ((1 << (Q10_SHIFT + kInvGainShift)) + (gain_q10 >> 1)) / gain_q10;
    dc_err_acc_ = 0;
    gain_err_acc_ = 0;
    sym_count_ = 0;
    sym_delay_ = delay;
}

// Decimate 48 kHz RRC output to 4.8 ksym/s, normalize to ideal {-3, -1, +1, +3} * Q10_ONE,
// and accumulate decision-directed tracking residuals across the 184 payload symbols.
void M17Demodulator::collect_symbol(int16_t y) {
    if (++sym_delay_ < RRC_SPS) return;
    sym_delay_ = 0;
    // Q10 = (y_q10 - dc_q10) * inv_gain_q14 >> kInvGainShift (rounded)
    const int16_t sym_q10 = sat16(
        ((static_cast<int32_t>(y) - active_dc_) * active_inv_gain_q14_ + (1 << (kInvGainShift - 1))) >> kInvGainShift);
    pld_symbs_[sym_count_++] = sym_q10;

    // Decision-directed DC & gain error residuals (applied in handle_frame() only if CRC/Viterbi passes):
    // slice to nearest ideal level, gate out noise outliers beyond +-0.5 * gain, and update gain
    // from outer +-3 symbols only where gain sensitivity is 3x higher than inner +-1 symbols.
    const int32_t dec_q10 = (sym_q10 >= 0) ? ((sym_q10 >= 2 * Q10_ONE) ? 3 * Q10_ONE : Q10_ONE)
                                           : ((sym_q10 <= -2 * Q10_ONE) ? -3 * Q10_ONE : -Q10_ONE);
    const int32_t exp_y = active_dc_ + ((static_cast<int32_t>(active_gain_) * dec_q10 + (Q10_ONE >> 1)) >> Q10_SHIFT);
    const int32_t err_y = static_cast<int32_t>(y) - exp_y;
    const int32_t half_step = active_gain_ >> 1;
    if (err_y > -half_step && err_y < half_step) {
        dc_err_acc_ += err_y;
        if (dec_q10 == 3 * Q10_ONE)
            gain_err_acc_ += err_y;
        else if (dec_q10 == -3 * Q10_ONE)
            gain_err_acc_ -= err_y;
    }

    if (sym_count_ >= SYM_PER_PLD) {
        rx_phase_ = RxPhase::Acquire;
        handle_frame();
        if (link_state_ != LinkState::Idle || lich_mask_ != 0u) {
            rx_phase_ = RxPhase::TrackSync;
            gap_samples_ = 0;
            pending_ = {};
        }
    }
}

void M17Demodulator::commit_pending_sync(size_t delay, bool smooth) {
    if (pending_.kind == SyncKind::Eot) {
        emit_eot();
    } else {
        missed_syncs_ = 0;
        start_collecting(pending_, delay, smooth);
    }
    pending_ = {};
}

void M17Demodulator::track_locked_sync() {
    // Inter-frame syncword peaks at SYNC_WIN (80 samples) after payload end; +-kSyncTrackTol absorbs clock drift
    if (++gap_samples_ < SYNC_WIN - kSyncTrackTol) return;

    const SyncCandidate hit = correlate_sync();
    if (hit.kind != SyncKind::None && hit.score > pending_.score) {
        pending_ = hit;
        track_best_gap_ = gap_samples_;
    }

    if (gap_samples_ >= SYNC_WIN + kSyncTrackTol) {
        rx_phase_ = RxPhase::Acquire;
        if (pending_.kind != SyncKind::None) {
            // Realign symbol phase by (gap_samples_ - track_best_gap_) elapsed since correlation peak
            commit_pending_sync(static_cast<size_t>(gap_samples_ - track_best_gap_),
                                pending_.kind != SyncKind::Lsf);
            return;
        }
        if (link_state_ == LinkState::Stream && missed_syncs_ < kMaxFlywheelMisses) {
            // Flywheel coasting: survive faded stream syncwords at nominal timing (delay == kSyncTrackTol)
            missed_syncs_++;
            start_collecting({SyncKind::Stream, 0, active_dc_, active_gain_}, kSyncTrackTol, false);
        } else if (link_state_ == LinkState::Idle) {
            // Abandon stale partial late-entry LICH if signal dropped before completing all 6 chunks
            lich_mask_ = 0;
            lich_cur_mask_ = 0;
        }
        pending_ = {};
    }
}

// Unlocked acquisition: hold for kPeakHoldSamples after each new maximum to find the true
// center of the RRC correlation lobe, then pass that hold latency as initial symbol delay.
void M17Demodulator::acquire_sync() {
    const SyncCandidate hit = correlate_sync();
    if (hit.kind != SyncKind::None && hit.score > pending_.score) {
        pending_ = hit;
        pending_countdown_ = kPeakHoldSamples;
    } else if (pending_.kind != SyncKind::None && --pending_countdown_ <= 0) {
        commit_pending_sync(static_cast<size_t>(kPeakHoldSamples), false);
    }
}

// Per-sample 48 kHz demodulator pipeline:
// RRC matched filter -> double-buffered sync window -> idle timeout watchdog -> 3-state dispatch.
void M17Demodulator::process_sample(int16_t fm_q10) {
    const int16_t y = run_rrc(fm_q10);
    sync_buf_[sync_pos_] = y;
    sync_buf_[sync_pos_ + SYNC_WIN] = y;
    if (++sync_pos_ >= SYNC_WIN) sync_pos_ = 0;

    if (link_state_ != LinkState::Idle || lich_mask_ != 0u) {
        if (++idle_samples_ > kIdleTimeoutSamples) {
            emit_eot();
        }
    }

    if (rx_phase_ == RxPhase::Collect) {
        collect_symbol(y);
    } else if (rx_phase_ == RxPhase::TrackSync) {
        track_locked_sync();
    } else {
        acquire_sync();
    }
}

// Reassemble the 30-byte LSF from 6 consecutive 5-byte LICH chunks (superframe).
// lich_mask_ tracks all received slots; lich_cur_mask_ tracks only slots since chunk 0.
void M17Demodulator::handle_lich_chunk(const uint8_t lich[LICH_CHUNK_BYTES], uint8_t lich_cnt) {
    if (lich_cnt >= LICH_CHUNKS) return;
    if (lich_cnt == 0u) lich_cur_mask_ = 0;
    const uint8_t bit = static_cast<uint8_t>(1u << lich_cnt);
    memcpy(&lich_lsf_[lich_cnt * LICH_CHUNK_BYTES], lich, LICH_CHUNK_BYTES);
    lich_mask_ |= bit;
    lich_cur_mask_ |= bit;
    idle_samples_ = 0;

    if (lich_mask_ == LICH_FULL_MASK) {
        if (CRC_M17(lich_lsf_, LSF_BYTES) != 0u) {
            // Rotating META changes the LSF per superframe: drop prior-superframe chunks on CRC mismatch.
            // If all 6 chunks were already from this superframe (single bad Golay decode), keeping
            // lich_mask_ full lets the next overwritten chunk repair static LSFs and resets at chunk 0.
            lich_mask_ = lich_cur_mask_;
            return;
        }
        lich_mask_ = 0;
        lich_cur_mask_ = 0;
        const bool changed = !lsf_valid_ || (memcmp(lsf_, lich_lsf_, LSF_BYTES) != 0);
        memcpy(lsf_, lich_lsf_, LSF_BYTES);
        lsf_valid_ = true;
        link_state_ = LinkState::Stream;
        bad_frames_ = 0;
        if (changed && cb_.on_lsf) cb_.on_lsf(cb_.ctx, lsf_, true);
    }
}

// Decode 368 soft bits with puncture_pattern_1 (output byte 0 is Viterbi flush padding).
bool M17Demodulator::decode_lsf_frame(const uint16_t soft_bits[2 * SYM_PER_PLD]) {
    uint8_t lsf_b[LSF_BYTES + 1];
    viterbi_decode_punctured_ctx(
        &vctx_, lsf_b, soft_bits, puncture_pattern_1, 2 * SYM_PER_PLD, sizeof(puncture_pattern_1));
    const uint8_t* bytes = &lsf_b[1];
    if (CRC_M17(bytes, LSF_BYTES) != 0u) return false;

    memcpy(lsf_, bytes, LSF_BYTES);
    lsf_valid_ = true;
    lich_mask_ = 0;
    lich_cur_mask_ = 0;
    idle_samples_ = 0;
    bad_frames_ = 0;
    pkt_len_ = 0;
    pkt_expected_fn_ = 0;
    link_state_ = lsf_is_stream(lsf_) ? LinkState::Stream : LinkState::Packet;
    if (cb_.on_lsf) cb_.on_lsf(cb_.ctx, lsf_, false);
    return true;
}

// First 96 soft bits carry a Golay(24,12)-coded LICH chunk; remaining 272 carry
// the punctured convolutional stream payload (16-bit FN + 16-byte Codec 2 audio).
bool M17Demodulator::decode_stream_frame(const uint16_t soft_bits[2 * SYM_PER_PLD]) {
    uint8_t lich_raw[LICH_CHUNK_BYTES + 1u];
    if (decode_LICH(lich_raw, soft_bits) == 0) {
        handle_lich_chunk(lich_raw, static_cast<uint8_t>(lich_raw[LICH_CHUNK_BYTES] >> 5));
    }
    if (link_state_ != LinkState::Stream) return false;

    uint8_t tmp_frame[1u + 2u + STREAM_C2_BYTES];
    const uint32_t e = viterbi_decode_punctured_ctx(
        &vctx_, tmp_frame, &soft_bits[LICH_SOFT_BITS], puncture_pattern_2,
        2 * SYM_PER_PLD - LICH_SOFT_BITS, sizeof(puncture_pattern_2));
    if (e > kMaxStreamViterbiCost) {
        if (++bad_frames_ >= kMaxBadStreamFrames) emit_eot();
        return false;
    }

    bad_frames_ = 0;
    idle_samples_ = 0;
    const uint16_t fn = static_cast<uint16_t>((static_cast<uint16_t>(tmp_frame[1]) << 8) | tmp_frame[2]);
    if (cb_.on_stream) cb_.on_stream(cb_.ctx, fn, &tmp_frame[3]);
    if (fn & FN_EOS) emit_eot();
    return true;
}

// Decode 25-byte packet chunk + 1-byte trailer (bit 7 = EOF, bits 6..2 = FN or final byte count)
// using puncture_pattern_3; allow idle entry on FN 0 or single-frame EOF packets.
void M17Demodulator::decode_packet_frame(const uint16_t soft_bits[2 * SYM_PER_PLD]) {
    uint8_t tmp_pkt[1u + PACKET_CHUNK_BYTES + 1u];
    const uint32_t e = viterbi_decode_punctured_ctx(
        &vctx_, tmp_pkt, soft_bits, puncture_pattern_3, 2 * SYM_PER_PLD, sizeof(puncture_pattern_3));
    const uint8_t* chunk = &tmp_pkt[1];
    const uint8_t trailer = tmp_pkt[1u + PACKET_CHUNK_BYTES];
    const uint8_t fn = static_cast<uint8_t>((trailer >> PACKET_TRAILER_FN_SHIFT) & PACKET_TRAILER_FN_MASK);
    const bool eof = (trailer & PACKET_TRAILER_EOF) != 0u;

    const bool was_idle = (link_state_ == LinkState::Idle);
    if (link_state_ != LinkState::Packet) {
        // Without a preceding LSF, only enter Packet mode from Idle on FN 0 or a single-frame EOF
        // that passes the Viterbi cost gate (avoid false packet triggers mid-stream).
        if (!was_idle || (!eof && fn != 0u) || e > kMaxPacketViterbiCost) return;
        pkt_len_ = 0;
        pkt_expected_fn_ = 0;
        if (!eof) link_state_ = LinkState::Packet;
    }

    idle_samples_ = 0;
    if (!eof) {
        if (fn != pkt_expected_fn_) {
            emit_eot();
            return;
        }
        const size_t copy_n = std::min(PACKET_CHUNK_BYTES, MAX_PACKET_PAYLOAD - pkt_len_);
        memcpy(&pkt_buf_[pkt_len_], chunk, copy_n);
        pkt_len_ += copy_n;
        pkt_expected_fn_++;
        return;
    }

    // On EOF, transmitters differ on fn == 0: it may mean 0 trailing bytes (all payload was in prior
    // full chunks) or a full 25-byte final chunk. Check 0 trailing bytes first, then fall back to 25.
    size_t last_n = std::min<size_t>(fn, PACKET_CHUNK_BYTES);
    bool ok = (last_n == 0u) && (pkt_len_ >= PACKET_MIN_BYTES) &&
              (CRC_M17(pkt_buf_, static_cast<uint16_t>(pkt_len_)) == 0u);
    if (!ok) {
        if (last_n == 0u) last_n = PACKET_CHUNK_BYTES;
        last_n = std::min(last_n, MAX_PACKET_PAYLOAD - pkt_len_);
        memcpy(&pkt_buf_[pkt_len_], chunk, last_n);
        pkt_len_ += last_n;
        ok = (pkt_len_ >= PACKET_MIN_BYTES) && (CRC_M17(pkt_buf_, static_cast<uint16_t>(pkt_len_)) == 0u);
        if (!ok && pkt_len_ > PACKET_MIN_BYTES && pkt_buf_[0] == PROTO_SMS) {
            // Handle transmitters that zero-pad the final packet frame past NUL+CRC16
            for (size_t z = 1u; z + CRC_BYTES < pkt_len_; z++) {
                if (pkt_buf_[z] == 0u) {
                    const size_t cand_len = z + 1u + CRC_BYTES;
                    if (CRC_M17(pkt_buf_, static_cast<uint16_t>(cand_len)) == 0u) {
                        pkt_len_ = cand_len;
                        ok = true;
                    }
                    break;
                }
            }
        }
    }
    if ((ok || lsf_valid_) && cb_.on_packet) cb_.on_packet(cb_.ctx, pkt_buf_, pkt_len_, ok);
    if (!was_idle || ok) {
        emit_eot();
    } else {
        pkt_len_ = 0;
        pkt_expected_fn_ = 0;
    }
}

void M17Demodulator::handle_frame() {
    uint16_t soft_bits[2 * SYM_PER_PLD];
    slice_derandomize_deinterleave_q10(soft_bits, pld_symbs_);

    bool track_ok = false;
    if (active_kind_ == SyncKind::Lsf) {
        track_ok = decode_lsf_frame(soft_bits);
    } else if (active_kind_ == SyncKind::Stream) {
        track_ok = decode_stream_frame(soft_bits);
    } else if (active_kind_ == SyncKind::Packet) {
        decode_packet_frame(soft_bits);
    }

    if (track_ok) {
        // Apply heavily damped decision-directed DC/gain loop update only on validated frames
        // (1/512 over 184 symbols for DC, 1/1024 over ~92 outer +-3 symbols for gain)
        const int32_t new_dc = active_dc_ + (dc_err_acc_ >> 9);
        if (new_dc >= -kMaxDcQ10 && new_dc <= kMaxDcQ10) active_dc_ = static_cast<int16_t>(new_dc);
        const int32_t new_gain = active_gain_ + (gain_err_acc_ >> 10);
        if (new_gain >= kMinGainQ10 && new_gain <= kMaxGainQ10) active_gain_ = static_cast<int16_t>(new_gain);
    }
}

void M17Demodulator::emit_eot() {
    const bool was_active = (link_state_ != LinkState::Idle);
    link_state_ = LinkState::Idle;
    rx_phase_ = RxPhase::Acquire;
    lsf_valid_ = false;
    lich_mask_ = 0;
    lich_cur_mask_ = 0;
    pkt_len_ = 0;
    pkt_expected_fn_ = 0;
    bad_frames_ = 0;
    idle_samples_ = 0;
    pending_ = {};
    missed_syncs_ = 0;
    if (was_active && cb_.on_eot) cb_.on_eot(cb_.ctx);
}

}  // namespace m17
