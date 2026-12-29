/*
 * Copyright (C) 2026 radon
 *
 * This file is part of PortaPack.
 * GPL-3.0-or-later
 */

#include "proc_satellite_tx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"
#include "sine_table_int8.hpp"

#include <cstdint>

using namespace satellite_tx;

namespace {

constexpr int8_t fsk2_points[2][2] = {{-1, 0}, {1, 0}};
constexpr int8_t bpsk_points[2][2] = {{-120, 0}, {120, 0}};
constexpr int8_t qpsk_points[4][2] = {{-85, -85}, {-85, 85}, {85, -85}, {85, 85}};
constexpr int8_t cw_points[2][2] = {{0, 0}, {120, 0}};

// Constellation points {I, Q}, outer ring 120. The symbol bits form the
// index, first bit = MSB.

// 8 points at k x 45 degrees, for DQPSK
constexpr int8_t ang8[8][2] = {
    {120, 0},
    {85, 85},
    {0, 120},
    {-85, 85},
    {-120, 0},
    {-85, -85},
    {0, -120},
    {85, -85}};

// 8PSK, DVB-S2
constexpr int8_t psk8[8][2] = {
    {85, 85},
    {120, 0},
    {-120, 0},
    {-85, -85},
    {0, 120},
    {85, -85},
    {-85, 85},
    {0, -120}};

// 16APSK, DVB-S2, gamma = 2.57
constexpr int8_t apsk16[16][2] = {
    {85, 85},
    {85, -85},
    {-85, 85},
    {-85, -85},
    {116, 31},
    {116, -31},
    {-116, 31},
    {-116, -31},
    {31, 116},
    {31, -116},
    {-31, 116},
    {-31, -116},
    {33, 33},
    {33, -33},
    {-33, 33},
    {-33, -33}};

// 16QAM, bits 0-1 on I, bits 2-3 on Q
constexpr int8_t qam16[16][2] = {
    {-120, -120},
    {-120, -40},
    {-120, 120},
    {-120, 40},
    {-40, -120},
    {-40, -40},
    {-40, 120},
    {-40, 40},
    {120, -120},
    {120, -40},
    {120, 120},
    {120, 40},
    {40, -120},
    {40, -40},
    {40, 120},
    {40, 40}};

// Gaussian frequency pulse, BT = 0.5: one bit wide rectangle through a
// Gaussian filter, 3 bit periods x 64 points, 1.0 = 16384.
// Index j + 64 * k: k = 0 next bit, k = 1 current bit, k = 2 previous bit.
constexpr int16_t gauss_bt05[192] = {
    1, 2, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16,
    20, 24, 29, 35, 42, 50, 60, 71, 85, 100, 118, 139,
    163, 190, 221, 257, 298, 344, 395, 453, 518, 591, 672, 761,
    860, 968, 1087, 1217, 1359, 1513, 1679, 1858, 2050, 2256, 2475, 2709,
    2955, 3216, 3490, 3777, 4077, 4390, 4714, 5048, 5393, 5747, 6109, 6478,
    6852, 7232, 7614, 7999, 8384, 8768, 9150, 9529, 9902, 10270, 10631, 10984,
    11327, 11659, 11981, 12291, 12587, 12870, 13139, 13394, 13633, 13859, 14068, 14263,
    14441, 14605, 14753, 14886, 15004, 15107, 15195, 15267, 15325, 15368, 15398, 15413,
    15413, 15398, 15368, 15325, 15267, 15195, 15107, 15004, 14886, 14753, 14605, 14441,
    14263, 14068, 13859, 13633, 13394, 13139, 12870, 12587, 12291, 11981, 11659, 11327,
    10984, 10631, 10270, 9902, 9529, 9150, 8768, 8384, 7999, 7614, 7232, 6852,
    6478, 6109, 5747, 5393, 5048, 4714, 4390, 4077, 3777, 3490, 3216, 2955,
    2709, 2475, 2256, 2050, 1858, 1679, 1513, 1359, 1217, 1087, 968, 860,
    761, 672, 591, 518, 453, 395, 344, 298, 257, 221, 190, 163,
    139, 118, 100, 85, 71, 60, 50, 42, 35, 29, 24, 20,
    16, 13, 11, 9, 7, 6, 5, 4, 3, 2, 2, 1};

// Root raised cosine pulse, alpha = 0.35, 6 symbols, 64 phases per symbol.
// Index 6 * p + k: phase p/64 of the symbol, k = how many symbols back.
// Rows 0..32 only: phase 64 - p is row p read backwards.
// Worst-case sum of |tap| per row <= 16384.
constexpr uint32_t rrc_phases = 64;
constexpr uint32_t rrc_span = 6;
constexpr uint32_t rrc_rows = 33;
constexpr int16_t rrc035[198] = {
    -271, 609, -903, 11678, -903, 609,
    -274, 578, -764, 11672, -1033, 637,
    -276, 544, -618, 11654, -1155, 661,
    -277, 506, -464, 11624, -1268, 683,
    -276, 466, -301, 11582, -1373, 701,
    -274, 422, -131, 11529, -1470, 716,
    -271, 376, 47, 11463, -1559, 728,
    -266, 326, 233, 11386, -1639, 738,
    -260, 274, 426, 11297, -1711, 744,
    -252, 219, 626, 11197, -1776, 747,
    -243, 161, 833, 11087, -1832, 747,
    -232, 100, 1046, 10965, -1880, 745,
    -220, 38, 1266, 10832, -1921, 740,
    -207, -28, 1493, 10690, -1954, 733,
    -192, -95, 1725, 10537, -1980, 723,
    -175, -164, 1962, 10374, -1999, 711,
    -157, -235, 2205, 10202, -2011, 697,
    -138, -308, 2453, 10021, -2015, 680,
    -118, -382, 2705, 9831, -2014, 662,
    -96, -458, 2961, 9632, -2006, 641,
    -73, -534, 3221, 9426, -1991, 619,
    -49, -611, 3485, 9212, -1971, 596,
    -23, -689, 3751, 8991, -1946, 571,
    3, -767, 4020, 8763, -1915, 545,
    30, -845, 4291, 8528, -1878, 517,
    59, -923, 4564, 8288, -1837, 489,
    88, -1001, 4837, 8042, -1792, 460,
    117, -1078, 5112, 7791, -1742, 430,
    148, -1153, 5386, 7536, -1689, 399,
    179, -1228, 5661, 7276, -1631, 368,
    210, -1301, 5935, 7013, -1571, 336,
    241, -1372, 6207, 6747, -1507, 305,
    273, -1441, 6478, 6478, -1441, 273};

// Doppler over a LEO pass: u / sqrt(u^2 + tau^2) for u = 0..1 in 32 steps,
// 1.0 = 32767, 95 % at the end.
constexpr uint32_t pass_segments = 32;
constexpr int16_t pass_curve[33] = {
    0, 3101, 6121, 8988, 11648, 14068, 16236, 18154, 19837, 21304, 22578,
    23683, 24641, 25474, 26198, 26829, 27381, 27865, 28291, 28668, 29001, 29298,
    29562, 29799, 30012, 30203, 30376, 30532, 30674, 30804, 30922, 31030, 31129};

// Small beats fast outside the sample loops: once per burst, per buffer, per
// symbol or per bit. Only the run_* loops keep -O3.
#define small_code __attribute__((optimize("Os")))

// floor(num * 2^32 / den) for num < den. Long division by hand: a 64-bit
// divide would pull 700 bytes of libgcc into the image for four calls.
uint32_t fraction32(uint32_t num, uint32_t den) {
    uint32_t q = 0;
    for (int i = 0; i < 32; i++) {
        const bool carry = num & 0x80000000u;
        num <<= 1;
        q <<= 1;
        if (carry || num >= den) {
            num -= den;
            q |= 1;
        }
    }
    return q;
}

// acc / 4, ties to even. Plain truncation errs the same way on every 4th
// sample and puts spurs at 570 kHz and 1.14 MHz; this rounding has no bias
// in any of the four positions.
inline int8_t quarter(int32_t acc) {
    return (int8_t)((acc + 1 + ((acc >> 2) & 1)) >> 2);
}

// DQPSK phase step in quarter turns, by dibit 00 01 10 11
constexpr uint8_t dqpsk_quadrant[4] = {0, 1, 3, 2};

// Glide from level p to level c along half a cosine; pos runs 0..127 over
// the first half of the symbol.
inline int32_t blend(int32_t p, int32_t c, uint32_t pos) {
    const int32_t cosine = sine_table_i8[(pos + 64) & 0xFF];  // 127 .. -127
    return ((p + c) * 128 + (p - c) * cosine) >> 8;
}

inline int8_t sine(uint32_t phase) {
    return sine_table_i8[phase >> 24];
}

inline int8_t cosine(uint32_t phase) {
    return sine_table_i8[(phase + 0x40000000u) >> 24];
}

inline int32_t clip(int32_t v) {
    return v > 127 ? 127 : (v < -127 ? -127 : v);
}

inline int32_t fir(const int16_t* h, const int8_t* s) {
    return (h[0] * s[0] + h[1] * s[1] + h[2] * s[2] + h[3] * s[3] + h[4] * s[4] + h[5] * s[5]) >> 14;
}

// One RRC output at phase p/64. The table keeps rows 0..32; the pulse is
// symmetric, so phase 64 - p is row p with the taps the other way round.
// Kept out of line: inlined three times it costs more flash than the call
// costs time.
__attribute__((noinline)) int32_t rrc_fir(const int16_t* table, uint32_t p, const int8_t* s) {
    if (p <= rrc_phases / 2) return fir(table + p * rrc_span, s);
    const int16_t* h = table + (rrc_phases - p) * rrc_span;
    return (h[5] * s[0] + h[4] * s[1] + h[3] * s[2] + h[2] * s[3] + h[1] * s[4] + h[0] * s[5]) >> 14;
}

// The stored half of the pass runs from the middle out; the first half is
// the same curve mirrored: approaching (+) before receding (-). k = 0..64.
inline int32_t pass_level(uint32_t k) {
    const int32_t j = (int32_t)k - (int32_t)pass_segments;
    return j < 0 ? pass_curve[-j] : -pass_curve[j];
}

// +-max_doppler_offset_hz as doppler_freq holds it: phase step x 2^24
constexpr int64_t doppler_limit = (int64_t)((((uint64_t)max_doppler_offset_hz << 32) / SATELLITE_TX_SAMPLERATE) << 24);

inline int parity(uint32_t v) {
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1;
}

}  // namespace

int SatelliteTxProcessor::source_bit() {
    if (bit_index >= stream_length_bits) {
        // Next pass. Coder, NRZ-M and PRBS state run on, so a PRBS or a
        // coded stream stays continuous across passes.
        // continuous: the same frame again, until stop or the cap
        if (!continuous) {
            if (repeats_left == 0) return -1;
            repeats_left--;
        }
        bit_index = repeat_from;
    }
    const uint32_t index = bit_index++;

    if (progress_notice != 0 && ++progress_count >= progress_notice) {
        progress_count = 0;
        txprogress_message.progress++;
        txprogress_message.done = false;
        push_progress();
    }

    if (prbs_top) {
        const uint32_t bit = ((prbs_state >> (prbs_top - 1)) ^ (prbs_state >> (prbs_tap - 1))) & 1;
        prbs_state = (prbs_state << 1) | bit;
        return bit;
    }
    return (shared_memory.bb_data.data[index >> 3] >> (7 - (index & 7))) & 1;
}

// NRZ-M goes in front of the encoder, as in CCSDS 131.0-B: the receiver
// undoes it after Viterbi.
// CCSDS r=1/2 K=7: G1 = 171, G2 = 133 (octal) inverted, G1 goes out first.
// The register keeps the newest bit at the bottom, hence the reversed masks.
small_code int SatelliteTxProcessor::coded_bit() {
    if (conv_second >= 0) {
        const int bit = conv_second;
        conv_second = -1;
        return bit;
    }
    int bit = source_bit();
    if (bit >= 0 && nrzm) {
        nrzm_level ^= bit;
        bit = nrzm_level;
    }
    if (!conv) return bit;
    if (bit < 0) {
        // After the stream: 8 zeros bring the encoder back to state 0, then
        // idle 01010101 lets a streaming decoder trace back past the last
        // data bit.
        if (conv_tail_left == 0) return -1;
        const uint32_t k = conv_tail_bits - conv_tail_left--;
        bit = k < 8 ? 0 : (int)(k & 1);
    }
    conv_register = (uint8_t)(((conv_register << 1) | bit) & 0x7F);
    conv_second = (int8_t)(parity(conv_register & 0x6D) ^ 1);
    return parity(conv_register & 0x4F);
}

// Once per channel bit, and only with errors on.
__attribute__((noinline)) int SatelliteTxProcessor::error_bit() {
    error_rand ^= error_rand << 13;
    error_rand ^= error_rand >> 17;
    error_rand ^= error_rand << 5;
    bool flip;
    if (error_mode == ErrorMode::Ber) {
        flip = error_rand < error_threshold;
    } else {
        if (error_seen >= error_span) return 0;  // Bits and Burst: first pass only
        const uint32_t seen = error_seen++;
        if (error_mode == ErrorMode::Burst) {
            flip = seen - error_start < error_count;
        } else {
            // selection sampling: error_left more flips among the bits still to come
            flip = (uint64_t)error_rand * (error_span - seen) < ((uint64_t)error_left << 32);
            error_left -= flip;
        }
    }
    error_flips += flip;
    return flip;
}

// Out of line: fetch() would take a copy for every bit of a symbol.
small_code __attribute__((noinline)) int SatelliteTxProcessor::line_bit() {
    if (manchester_second >= 0) {
        const int bit = manchester_second;
        manchester_second = -1;
        return bit;
    }
    int bit = coded_bit();
    if (bit < 0) return bit;
    if (error_mode != ErrorMode::Off && bit_index > protect_bits) bit ^= error_bit();
    bit ^= invert;
    if (manchester) manchester_second = (int8_t)(bit ^ 1);  // bi-phase-L: 1 = 10, 0 = 01
    return bit;
}

// false once the stream is used up; a stream that ends inside a symbol is
// padded with 0 bits. Out of line: two callers, once per symbol.
__attribute__((noinline)) bool SatelliteTxProcessor::fetch(Symbol& symbol) {
    const int first = line_bit();
    if (first < 0) {
        symbol = {0, 0};
        return false;
    }
    uint32_t value = first;
    for (uint8_t k = 1; k < bits_per_symbol; k++) value = (value << 1) | (line_bit() > 0);

    if (dqpsk) {
        dqpsk_phase = (dqpsk_phase + 2 * dqpsk_quadrant[value]) & 7;
        symbol = {ang8[dqpsk_phase][0], ang8[dqpsk_phase][1]};
    } else {
        symbol = {points[value][0], points[value][1]};
    }
    return true;
}

// false after the last symbol (and the RRC tail). Runs once per symbol, so
// the call costs nothing; inlined into every sample loop it cost over a
// kilobyte of flash.
small_code __attribute__((noinline)) bool SatelliteTxProcessor::next_symbol() {
    prev = cur;
    if (next_valid) {
        cur = next;
        next_valid = fetch(next);  // the Gaussian pulse looks one symbol ahead
    } else if (tail_left) {
        tail_left--;
        cur = {0, 0};
    } else {
        return false;
    }

    if (path == Path::Rrc) {
        for (uint32_t k = history_size - 1; k > 0; k--) {
            hist_i[k] = hist_i[k - 1];
            hist_q[k] = hist_q[k - 1];
        }
        hist_i[0] = cur.i;
        hist_q[0] = cur.q;
    } else if (path == Path::SmoothOffset) {
        q_next = cur.q;
        q_switched = false;  // Q changes at the middle of the symbol
    }
    return true;
}

// One copy of the queue code for the places that report.
small_code __attribute__((noinline)) bool SatelliteTxProcessor::push_progress() {
    return shared_memory.application_queue.push(txprogress_message);
}

// Out of line for the same reason as next_symbol(): every loop calls it.
__attribute__((noinline)) void SatelliteTxProcessor::finish() {
    active = false;
    doppler = false;
    pass_rate = 0;
    txprogress_message.done = true;
    if (error_mode != ErrorMode::Off) txprogress_message.progress = error_flips;
    // The queue only try-locks. If "done" is lost the app would sit in TX,
    // so keep offering it on the next buffers.
    done_pending = !push_progress();
}

// Moves the symbol clock on by one sample; false when the burst has ended.
#define ADVANCE_OR_STOP()                               \
    symbol_clock += symbol_step;                        \
    if (symbol_clock < symbol_step && !next_symbol()) { \
        finish();                                       \
        return i + 1;                                   \
    }

// The phase loops take Doppler as one more step on the phase they keep.
size_t SatelliteTxProcessor::run_fsk(const buffer_c8_t& buffer, size_t i) {
    const uint32_t shift = doppler_step;
    for (; i < buffer.count; i++) {
        phase += (uint32_t)(cur.i * deviation_step) + shift;
        buffer.p[i] = {cosine(phase), sine(phase)};
        ADVANCE_OR_STOP();
    }
    return i;
}

size_t SatelliteTxProcessor::run_gauss(const buffer_c8_t& buffer, size_t i) {
    const uint32_t shift = doppler_step;
    for (; i < buffer.count; i++) {
        const uint32_t j = symbol_clock >> 26;  // 0..63 in the symbol
        const int32_t f = next.i * gauss[j] + cur.i * gauss[j + 64] + prev.i * gauss[j + 128];
        phase += (uint32_t)(int32_t)(((int64_t)deviation_step * f) >> 14) + shift;
        buffer.p[i] = {cosine(phase), sine(phase)};
        ADVANCE_OR_STOP();
    }
    return i;
}

size_t SatelliteTxProcessor::run_afsk(const buffer_c8_t& buffer, size_t i) {
    const uint32_t shift = doppler_step;
    for (; i < buffer.count; i++) {
        audio_phase += (cur.i > 0) ? mark_step : space_step;
        phase += (uint32_t)(int32_t)(((int64_t)deviation_step * sine(audio_phase)) >> 7) + shift;
        buffer.p[i] = {cosine(phase), sine(phase)};
        ADVANCE_OR_STOP();
    }
    return i;
}

size_t SatelliteTxProcessor::run_smooth(const buffer_c8_t& buffer, size_t i) {
    for (; i < buffer.count; i++) {
        const uint32_t position = symbol_clock >> 24;  // 0..255 in the symbol
        if (position < 128)
            buffer.p[i] = {(int8_t)blend(prev.i, cur.i, position), (int8_t)blend(prev.q, cur.q, position)};
        else
            buffer.p[i] = {cur.i, cur.q};
        ADVANCE_OR_STOP();
    }
    return i;
}

size_t SatelliteTxProcessor::run_smooth_offset(const buffer_c8_t& buffer, size_t i) {
    for (; i < buffer.count; i++) {
        const uint32_t position = symbol_clock >> 24;
        const int32_t re = (position < 128) ? blend(prev.i, cur.i, position) : cur.i;
        if (position >= 128 && !q_switched) {
            q_prev = q_level;
            q_level = q_next;
            q_switched = true;
        }
        const int32_t im = (position >= 128) ? blend(q_prev, q_level, position - 128) : q_level;
        buffer.p[i] = {(int8_t)re, (int8_t)im};
        ADVANCE_OR_STOP();
    }
    return i;
}

// The filter runs on every 4th sample, the 3 samples in between step along a
// straight line towards the next filter output (one inner sample of delay).
// The busiest loop, so its state sits in locals: a byte store to the buffer
// may alias any member, and the compiler would reload them all each sample.
size_t SatelliteTxProcessor::run_rrc(const buffer_c8_t& buffer, size_t i) {
    int32_t ai = acc_i, aq = acc_q, si = step_i, sq = step_q;
    uint32_t sub = sub_sample, clock = symbol_clock;
    const uint32_t step = symbol_step;
    const int16_t* const table = rrc;
    const bool offset = offset_q;
    complex8_t* const out = buffer.p;
    const size_t count = buffer.count;
    bool more = true;
    while (more && i < count) {
        if (sub == 0) {
            const uint32_t p = clock >> 26;  // 0..63 in the symbol
            const int32_t re = clip(rrc_fir(table, p, hist_i));
            int32_t im;
            if (offset)  // half a symbol later: other half of the phases, one symbol back if needed
                im = clip(rrc_fir(table, p ^ 32, p < 32 ? hist_q + 1 : hist_q));
            else
                im = clip(rrc_fir(table, p, hist_q));
            si = re - (ai >> 2);
            sq = im - (aq >> 2);
        }
        ai += si;
        aq += sq;
        out[i++] = {quarter(ai), quarter(aq)};
        sub = (sub + 1) & 3;
        clock += step;
        if (clock < step) {
            more = next_symbol();
            if (!more) finish();
        }
    }
    acc_i = ai;
    acc_q = aq;
    step_i = si;
    step_q = sq;
    sub_sample = (uint8_t)sub;
    symbol_clock = clock;
    return i;
}

// PM: the phase member is the carrier, which only Doppler moves.
size_t SatelliteTxProcessor::run_pm(const buffer_c8_t& buffer, size_t i) {
    const uint32_t shift = doppler_step;
    for (; i < buffer.count; i++) {
        const uint32_t position = symbol_clock >> 24;
        const int32_t d = (position < 128) ? blend(prev.i, cur.i, position) : cur.i;
        phase += shift;
        const uint32_t ph = phase + (uint32_t)(d * pm_step);
        buffer.p[i] = {cosine(ph), sine(ph)};
        ADVANCE_OR_STOP();
    }
    return i;
}

#undef ADVANCE_OR_STOP

// One frequency step for the whole buffer, the one in its middle: with a
// drift the phase still adds up to the exact sweep at every buffer edge.
// The phase itself never jumps, only its step changes.
small_code void SatelliteTxProcessor::doppler_buffer(size_t count) {
    const int32_t half = (int32_t)(count / 2);  // buffers have an even length
    if (pass_rate) {
        // where the middle of this buffer is in the pass; after the end the
        // offset stays where the pass left it
        uint64_t at = (uint64_t)(samples_sent + half) * pass_rate;
        if (at >> 52) at = (1ull << 52) - 1;
        const uint32_t k = (uint32_t)(at >> 46);  // segment, 0..63
        const int32_t frac = (int32_t)((at >> 30) & 0xFFFF);
        const int32_t a = pass_level(k);
        const int32_t level = a + (((pass_level(k + 1) - a) * frac) >> 16);
        doppler_step = (uint32_t)(int32_t)(((int64_t)pass_peak * level) >> 15);
    } else if (doppler) {
        const int64_t step = (int64_t)doppler_rate * half;
        doppler_freq += step;
        // a drift stops at the range limit: a long or continuous TX would
        // otherwise walk out of the band the app checked
        if (doppler_freq > doppler_limit) doppler_freq = doppler_limit;
        if (doppler_freq < -doppler_limit) doppler_freq = -doppler_limit;
        doppler_step = (uint32_t)(doppler_freq >> 24);
        doppler_freq += step;
    }
}

small_code void SatelliteTxProcessor::execute(const buffer_c8_t& buffer) {
    size_t i = 0;
    if (done_pending) done_pending = !push_progress();
    if (continuous && active) {
        // the cap holds even if the app never says stop
        if (samples_sent >= max_continuous_s * SATELLITE_TX_SAMPLERATE) finish();
        doppler_buffer(buffer.count);
        samples_sent += buffer.count;
    } else {
        doppler_buffer(buffer.count);
    }
    while (active && i < buffer.count) {
        switch (path) {
            case Path::Fsk:
                i = run_fsk(buffer, i);
                break;
            case Path::Gauss:
                i = run_gauss(buffer, i);
                break;
            case Path::Afsk:
                i = run_afsk(buffer, i);
                break;
            case Path::Smooth:
                i = run_smooth(buffer, i);
                break;
            case Path::SmoothOffset:
                i = run_smooth_offset(buffer, i);
                break;
            case Path::Rrc:
                i = run_rrc(buffer, i);
                break;
            case Path::Pm:
                i = run_pm(buffer, i);
                break;
        }
    }
    for (; i < buffer.count; i++) buffer.p[i] = {0, 0};
}

// The app checks all of this too; this is the last line before the radio.
small_code bool SatelliteTxProcessor::accept(const SatelliteTxConfigureMessage& message) const {
    const bool cont = message.mode == (uint8_t)TxMode::Continuous;
    if (message.stream_length_bits == 0 || message.mod >= (uint8_t)Mod::COUNT || message.mode > (uint8_t)TxMode::Continuous ||
        message.shape >= (uint8_t)Shape::COUNT || message.error_mode >= (uint8_t)ErrorMode::COUNT ||
        message.error_count > max_error_count || message.doppler_offset_hz < -max_doppler_offset_hz ||
        message.doppler_offset_hz > max_doppler_offset_hz || message.doppler_drift_hz_s < -max_doppler_drift_hz_s ||
        message.doppler_drift_hz_s > max_doppler_drift_hz_s)
        return false;

    const Mod m = static_cast<Mod>(message.mod);
    const Shape shape = static_cast<Shape>(message.shape);
    const uint8_t flags = message.flags;
    const uint8_t prbs = flags & flag::prbs_mask;
    if ((prbs & (prbs - 1)) || (flags & flag::reserved)) return false;  // one PRBS at most
    if (prbs && message.stream_length_bits > max_prbs_bits) return false;
    if (message.symbol_rate > max_fsk_rate) return false;

    const bool manchester_on = flags & flag::manchester;
    const uint32_t rate = message.symbol_rate * (manchester_on ? 2 : 1);
    const bool one_bit = m == Mod::FSK || m == Mod::BPSK || m == Mod::PM;
    if (shape == Shape::GaussBT03 || shape == Shape::RRC020 || shape == Shape::RRC050) return false;  // removed for space
    const bool gauss_shape = shape == Shape::GaussBT05;
    const bool rrc_shape = shape == Shape::RRC035;

    // The app's 60 s cap again. Manchester doubles bits and rate alike, so it
    // drops out; Conv doubles the bits and adds its tail, RRC adds its own.
    constexpr uint8_t bits_per_symbol_of[] = {1, 1, 1, 2, 2, 3, 4, 4, 1, 1};
    static_assert(sizeof(bits_per_symbol_of) == (size_t)Mod::COUNT, "one entry per modulation");
    const uint32_t bps = bits_per_symbol_of[message.mod];
    const uint32_t stream = (prbs || message.stream_length_bits < max_buffer_bits) ? message.stream_length_bits : max_buffer_bits;
    if (message.repeat_from_bits >= stream) return false;
    const uint32_t more = message.repeat ? message.repeat - 1 : 0;
    const uint64_t source = stream + (uint64_t)(stream - message.repeat_from_bits) * more;
    const uint64_t bits = ((flags & flag::conv) ? 2 * (source + conv_tail_bits) : source) +
                          (rrc_shape ? rrc_tail_symbols * bps : 0);
    if (!cont && bits > (uint64_t)max_airtime_s * message.symbol_rate * bps) return false;
    // a pass only in continuous TX; a drift stops at the range limit
    if (message.pass_s && (!cont || (uint16_t)(message.pass_s - min_pass_s) > max_pass_s - min_pass_s)) return false;

    if (manchester_on && !one_bit) return false;
    if ((flags & flag::diff) && !one_bit && m != Mod::QPSK) return false;
    if (message.subcarrier_ratio != 0) return false;  // PCM/PSK/PM was removed for space
    // Doppler only where the loop keeps a phase
    const bool turned = (message.doppler_offset_hz | message.doppler_drift_hz_s) != 0;
    if (turned && !((doppler_mods >> message.mod) & 1)) return false;
    // the symbol fetch on top of the RRC and Gauss loops must fit the M4
    const uint32_t fetch = rate * (symbol_cycles + bit_cycles * bps);

    switch (m) {
        case Mod::FSK:
            return !rrc_shape && rate >= min_data_rate && rate <= max_fsk_rate &&
                   message.deviation >= 1 && message.deviation <= max_fsk_deviation &&
                   (!gauss_shape || fetch <= gauss_fetch_cycles_s);
        case Mod::AFSK:
            return shape == Shape::Plain && (flags & ~flag::prbs_mask) == 0 && message.symbol_rate == afsk_rate &&
                   message.deviation >= 1 && message.deviation <= max_afsk_deviation;
        case Mod::CW:
            return shape == Shape::Plain && flags == 0 && rate >= min_cw_rate && rate <= max_cw_rate;
        case Mod::PM:
            if (shape != Shape::Plain || rate < min_data_rate || rate > max_linear_rate) return false;
            if (message.deviation < min_pm_index || message.deviation > max_pm_index) return false;
            return true;
        default:
            return !gauss_shape && rate >= min_data_rate && rate <= max_linear_rate && (!rrc_shape || fetch <= rrc_fetch_cycles_s);
    }
}

small_code void SatelliteTxProcessor::configure(const SatelliteTxConfigureMessage& message) {
    active = false;  // a refused or zero-length message stops the transmission
    doppler = false;
    pass_rate = 0;
    continuous = false;
    doppler_step = 0;
    done_pending = false;
    if (!accept(message)) return;

    mod = static_cast<Mod>(message.mod);
    const Shape shape = static_cast<Shape>(message.shape);
    const uint8_t flags = message.flags;

    bits_per_symbol = 1;
    offset_q = false;
    switch (mod) {
        case Mod::FSK:
            points = fsk2_points;
            path = (shape == Shape::Plain) ? Path::Fsk : Path::Gauss;
            break;
        case Mod::AFSK:
            points = fsk2_points;
            path = Path::Afsk;
            break;
        case Mod::CW:
            points = cw_points;
            path = Path::Smooth;
            break;
        case Mod::PM:
            points = bpsk_points;
            path = Path::Pm;
            break;
        default:
            switch (mod) {
                case Mod::BPSK:
                    points = bpsk_points;
                    break;
                case Mod::PSK8:
                    points = psk8;
                    bits_per_symbol = 3;
                    break;
                case Mod::APSK16:
                    points = apsk16;
                    bits_per_symbol = 4;
                    break;
                case Mod::QAM16:
                    points = qam16;
                    bits_per_symbol = 4;
                    break;
                default:  // QPSK, OQPSK
                    points = qpsk_points;
                    bits_per_symbol = 2;
                    break;
            }
            if (shape == Shape::Plain) {
                path = (mod == Mod::OQPSK) ? Path::SmoothOffset : Path::Smooth;
            } else {
                path = Path::Rrc;
                offset_q = mod == Mod::OQPSK;
                rrc = rrc035;
            }
            break;
    }
    gauss = gauss_bt05;

    const uint8_t prbs = flags & flag::prbs_mask;
    prbs_top = (prbs == flag::prbs9) ? 9 : (prbs == flag::prbs15) ? 15
                                       : (prbs == flag::prbs23)   ? 23
                                                                  : 0;
    prbs_tap = (prbs == flag::prbs9) ? 5 : (prbs == flag::prbs15) ? 14
                                       : (prbs == flag::prbs23)   ? 18
                                                                  : 0;
    prbs_state = (1u << prbs_top) - 1;  // all ones
    stream_length_bits = message.stream_length_bits;
    if (!prbs_top && stream_length_bits > max_buffer_bits) stream_length_bits = max_buffer_bits;

    conv = flags & flag::conv;
    manchester = flags & flag::manchester;
    nrzm = (flags & flag::diff) && bits_per_symbol == 1;
    dqpsk = (flags & flag::diff) && mod == Mod::QPSK;
    conv_register = 0;
    conv_second = -1;
    conv_tail_left = conv ? conv_tail_bits : 0;
    manchester_second = -1;
    nrzm_level = 0;

    invert = flags & flag::invert;
    error_mode = static_cast<ErrorMode>(message.error_mode);
    protect_bits = message.protect_bits;
    error_threshold = message.error_threshold;
    error_rand = message.error_seed | 1;
    error_span = stream_length_bits > protect_bits ? (stream_length_bits - protect_bits) * (conv ? 2 : 1) : 0;
    error_count = error_span < message.error_count ? (uint8_t)error_span : message.error_count;
    error_left = error_count;
    error_seen = 0;
    error_flips = 0;
    error_start = (uint32_t)(((uint64_t)error_rand * (error_span - error_count + 1)) >> 32);
    dqpsk_phase = 1;  // QPSK's diagonal points

    bit_index = 0;
    repeat_from = message.repeat_from_bits;
    repeats_left = message.repeat > 1 ? message.repeat - 1 : 0;
    progress_notice = message.progress_notice;
    progress_count = 0;
    txprogress_message.progress = 0;
    txprogress_message.done = false;

    const uint32_t rate = message.symbol_rate * (manchester ? 2 : 1);
    symbol_step = fraction32(rate, SATELLITE_TX_SAMPLERATE);
    symbol_clock = 0;

    deviation_step = (int32_t)fraction32(message.deviation, SATELLITE_TX_SAMPLERATE);
    // PM: radians = index * d, d = +-120
    pm_step = (int32_t)fraction32(message.deviation, 753982u);
    phase = 0;
    audio_phase = 0;
    mark_step = (uint32_t)((1200ULL << 32) / SATELLITE_TX_SAMPLERATE);
    space_step = (uint32_t)((2200ULL << 32) / SATELLITE_TX_SAMPLERATE);

    // Doppler starts from the offset on every TX; repeats carry on the drift.
    // Rate: drift x 2^56 / fs^2 per sample, 2^64 / fs^2 = 3548542.6. A
    // negative offset is fs + offset: the same step, 2^32 higher.
    const int32_t offset = message.doppler_offset_hz;
    const int32_t per_sample = (int32_t)(((int64_t)message.doppler_drift_hz_s * 3548543) >> 8);
    doppler_rate = per_sample;
    const int32_t start = (int32_t)fraction32(offset < 0 ? offset + SATELLITE_TX_SAMPLERATE : offset, SATELLITE_TX_SAMPLERATE);
    doppler_freq = (int64_t)start * (1 << 24);  // x 2^24, not << on a negative
    doppler = (offset | message.doppler_drift_hz_s) != 0;
    // 2^52 / samples in the pass, by the same long division
    pass_rate = message.pass_s ? fraction32(1u << 20, message.pass_s * SATELLITE_TX_SAMPLERATE) : 0;
    pass_peak = start;
    continuous = message.mode == (uint8_t)TxMode::Continuous;
    samples_sent = 0;

    for (uint32_t k = 0; k < history_size; k++) hist_i[k] = hist_q[k] = 0;
    sub_sample = 0;
    acc_i = acc_q = step_i = step_q = 0;
    tail_left = (path == Path::Rrc) ? rrc_tail_symbols : 0;

    cur = {0, 0};
    next_valid = fetch(next);
    next_symbol();
    // First symbol starts at full level, there is nothing to glide from.
    // CW starts from key-up.
    prev = (mod == Mod::CW) ? Symbol{0, 0} : cur;
    q_prev = q_level = q_next;
    q_switched = true;

    active = true;
    // A TXProgress of 0 from the first buffer tells the app the setup was
    // taken; without it the app stops the radio after a second.
    done_pending = true;
}

void SatelliteTxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::SatelliteTxConfigure)
        configure(*reinterpret_cast<const SatelliteTxConfigureMessage*>(message));
}

small_code int main() {
    EventDispatcher event_dispatcher{std::make_unique<SatelliteTxProcessor>()};
    event_dispatcher.run();
    return 0;
}
