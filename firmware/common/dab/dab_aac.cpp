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

/* nano.specs' <cmath> does not define M_PI in a strict C++ mode. */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* -Os will not inline a leaf returning a Cplx; cmul() and pre_rotation() run
 * ~1,900 times a unit. */
#if defined(__GNUC__) || defined(__clang__)
#define DAB_AAC_INLINE inline __attribute__((always_inline))
#else
#define DAB_AAC_INLINE inline
#endif

#include "dab_aac.hpp"
#include "dab_aac_tables.hpp"
#include <cmath>
#include <cstring>
#include <new>

namespace dab {

namespace {

/* Syntactic element ids. */
constexpr uint8_t kIdSce = 0, kIdCpe = 1, kIdDse = 4, kIdFil = 6, kIdEnd = 7;

constexpr uint8_t kOnlyLong = 0, kLongStart = 1, kEightShort = 2, kLongStop = 3;

constexpr uint8_t kZeroHcb = 0, kNoiseHcb = 13, kIntensityHcb2 = 14; /* 15: INTENSITY_HCB */

/* Errors, reported through last_error() (unused on HackRF One firmware). */
enum : uint8_t {
    kErrNone = 0,
    kErrOverrun = 1,
    kErrElement = 2,
    kErrWindow = 3,
    kErrMaxSfb = 4,
    kErrSection = 5,
    kErrHuffman = 6,
    kErrPredictor = 7,
    kErrGainControl = 8,
    kErrScaleFactor = 9,
};

#ifdef PRALINE
#define DAB_AAC_SET_ERR(e) (error_ = (e))
#else
#define DAB_AAC_SET_ERR(e) ((void)0)
#endif

/* Band edges in units of 4 lines (every edge is a multiple of 4): half the
 * flash of uint16_t. Read through Ics::swb().
 *
 * 960-sample frames at 24 kHz: the 1024 table truncated to 46 bands, the last
 * running to 960. */
constexpr uint8_t kSwbLong24[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19,
    21, 23, 25, 27, 29, 31, 34, 37, 40, 43, 47, 51, 55, 60, 65, 71,
    77, 84, 91, 99, 108, 117, 127, 138, 150, 163, 176, 192, 208, 224, 240};
constexpr uint8_t kNumSwbLong24 = 46;

/* The 128-sample table with its last band clipped to 120. */
constexpr uint8_t kSwbShort24[] = {0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16, 19, 23, 27, 30};
constexpr uint8_t kNumSwbShort24 = 15;

/* 960-sample frames at 16 kHz (DAB+ at 32 kHz with SBR): the 1024 table
 * truncated to 42 bands, the last ending at 960, as FAAD2 has it. */
constexpr uint8_t kSwbLong16[] = {
    0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 31, 34,
    37, 40, 43, 46, 49, 53, 57, 61, 65, 70, 75, 80, 86, 92, 99, 106,
    114, 123, 133, 143, 154, 166, 179, 193, 208, 224, 240};
constexpr uint8_t kNumSwbLong16 = 42;

/* The 128-sample table with its last band clipped to 120. */
constexpr uint8_t kSwbShort16[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 15, 18, 22, 27, 30};
constexpr uint8_t kNumSwbShort16 = 15;

static_assert(sizeof(kSwbLong16) / sizeof(kSwbLong16[0]) == kNumSwbLong16 + 1 &&
                  sizeof(kSwbShort16) / sizeof(kSwbShort16[0]) == kNumSwbShort16 + 1 &&
                  sizeof(kSwbLong24) / sizeof(kSwbLong24[0]) == kNumSwbLong24 + 1 &&
                  sizeof(kSwbShort24) / sizeof(kSwbShort24[0]) == kNumSwbShort24 + 1,
              "band tables must end at the frame length");

/* TNS bands, long and short: 46/14 at 24 kHz, 42/14 at 16 kHz. */
#ifdef PRALINE
constexpr uint8_t kTnsMaxBandsLong24 = 46;
constexpr uint8_t kTnsMaxBandsLong16 = 42;
constexpr uint8_t kTnsMaxBandsShort = 14;
#endif
constexpr uint8_t kTnsMaxOrderLong = 12;
constexpr uint8_t kTnsMaxOrderShort = 7;

#ifdef PRALINE
/* TNS reflection coefficients in Q15 (halves table size vs float). */
constexpr int16_t kTnsCoefQ15[4][16] = {
    {0, 14217, 25619, 31946, -32270, -28378, -21063, -11207,
     -14217, -25619, -31946, -31946, -32270, -28378, -21063, -11207},
    {0, 6813, 13328, 19261, 24351, 28378, 31164, 32588,
     -32628, -31517, -29333, -26149, -22076, -17250, -11837, -6021},
    {0, 14217, -21063, -11207, 31946, 25619, -21063, -11207,
     -14217, -25619, -21063, -11207, -25619, -14217, -21063, -11207},
    {0, 6813, 13328, 19261, -22076, -17250, -11837, -6021,
     32588, 31164, 28378, 24351, -22076, -17250, -11837, -6021},
};
#endif

struct BookInfo {
    uint8_t values; /* 4 = quad, 2 = pair */
    uint8_t radix;
    int8_t bias;         /* signed books shift each value down by this */
    uint8_t unsigned_cb; /* magnitudes in the codeword, signs appended */
};

/* Indexed by codebook - 1. */
constexpr BookInfo kBooks[11] = {
    {4, 3, 1, 0},
    {4, 3, 1, 0},
    {4, 3, 0, 1},
    {4, 3, 0, 1},
    {2, 9, 4, 0},
    {2, 9, 4, 0},
    {2, 8, 0, 1},
    {2, 8, 0, 1},
    {2, 13, 0, 1},
    {2, 13, 0, 1},
    {2, 17, 0, 1},
};

struct Codebook {
    const uint8_t* counts; /* counts[0] stores maxlen; counts[1..maxlen] are codeword counts */
    const uint8_t* symbols;
};

#define BOOK(n) {aac::kHcb##n##_counts, aac::kHcb##n##_symbols}
constexpr Codebook kCodebooks[11] = {
    BOOK(1),
    BOOK(2),
    BOOK(3),
    BOOK(4),
    BOOK(5),
    BOOK(6),
    BOOK(7),
    BOOK(8),
    BOOK(9),
    BOOK(10),
    BOOK(11),
};
constexpr Codebook kScaleFactorBook = BOOK(Sf);
#undef BOOK

/* No cbrtf in the nano libc: a bit-twiddled estimate and two Newton steps,
 * exact enough for 16-bit output. */
inline float fast_cbrt(float x) {
    union {
        float f;
        uint32_t i;
    } u{x};
    /* u.i / 3 as an exact multiply-and-shift ((x * 0xAAAAAAAB) >> 33 == x / 3
     * for every uint32): umull is 1 cycle, the udiv -Os prefers 2-12. */
    u.i = uint32_t((uint64_t(u.i) * 0xAAAAAAABull) >> 33) + 709921077u;
    float y = u.f;
    y = y - (y - x / (y * y)) * (1.0f / 3.0f);
    y = y - (y - x / (y * y)) * (1.0f / 3.0f);
    return y;
}

/* |q|^(4/3) via fast_cbrt: avoids a 1 KB lookup table at ~0.1% CPU cost. */
inline float pow43(int32_t q) {
#ifdef PRALINE
    /* |q| <= 15 for 99% of the non-zero coefficients (6.137): a table, not
     * a cube root with two divides each. */
    static constexpr float kSmall[16] = {0.0f, 1.0f, 2.51984215f, 4.32674885f,
                                         6.34960413f, 8.54988003f, 10.9027233f, 13.3905182f,
                                         16.0f, 18.7207546f, 21.5443478f, 24.4637814f,
                                         27.4731426f, 30.5673504f, 33.741993f, 36.9931793f};
    const uint32_t a = q < 0 ? uint32_t(0u - uint32_t(q)) : uint32_t(q);
    const float r = a < 16 ? kSmall[a] : float(a) * fast_cbrt(float(a));
#else
    if (q == 0) return 0.0f;
    /* Rather than -q: well defined for INT32_MIN. */
    const uint32_t a = q < 0 ? uint32_t(0u - uint32_t(q)) : uint32_t(q);
    const float af = float(a);
    const float r = af * fast_cbrt(af);
#endif
    return q < 0 ? -r : r;
}

/* 2^(e/4) from the float exponent field: newlib's exp2f is powf, ~2.4 KB. The
 * exponent is clamped: apply_pulses can reach a scalefactor from the unbounded
 * noise path, and an out-of-range shift builds a NaN or an infinity. */
inline float exp2_quarter(int32_t e) {
    static constexpr float kQuarterStep[4] = {
        1.000000000e+00f, 1.189207077e+00f, 1.414213538e+00f, 1.681792855e+00f};
    int32_t q = e >> 2; /* arithmetic shift: floor division, negatives included */
    const int32_t r = e & 3;
    if (q > 100)
        q = 100;
    else if (q < -100)
        q = -100;
    union {
        uint32_t i;
        float f;
    } p{uint32_t(127 + q) << 23};
    return p.f * kQuarterStep[r];
}

#ifdef PRALINE
/* x^(3/4) as sqrt(x) * sqrt(sqrt(x)): two hardware square roots instead of
 * powf, and x^3 is never formed so nothing overflows. */
inline float pow34(float x) {
    const float r = std::sqrt(x);
    return r * std::sqrt(r);
}
#endif

}  // namespace

/* Bit by bit on purpose: the average call reads ~1 bit, and -Os outlines a
 * shift-and-mask window behind a trampoline. decode_symbol() inlines its own. */
uint32_t AacLcDecoder::BitReader::read(uint8_t n) {
    uint32_t v = 0;
    for (uint8_t i = 0; i < n; i++) {
        const size_t b = bit + i;
        const uint32_t x = (b < bytes * 8) ? ((data[b >> 3] >> (7 - (b & 7))) & 1u) : 0u;
        v = (v << 1) | x;
    }
    bit += n;
    return v;
}

namespace {

#ifdef PRALINE
/* br.read(1) without the call: a sign bit per non-zero coefficient. */
DAB_AAC_INLINE uint32_t read_bit(AacLcDecoder::BitReader& br) {
    const size_t b = br.bit++;
    return b < br.bytes * 8 ? (br.data[b >> 3] >> (7 - (b & 7))) & 1u : 0u;
}
#endif

/* Canonical Huffman: walk lengths with a running codeword and the first symbol
 * index of the current length. The bit fetch is inlined: -Os will not inline
 * br.read(1), ~40 cycles a bit. `bit` ends where read(1) would leave it. */
int32_t decode_symbol(AacLcDecoder::BitReader& br, const Codebook& cb) {
    const uint8_t* const data = br.data;
    const size_t nbits = br.bytes * 8;
    size_t pos = br.bit;
    int32_t code = 0, first = 0, index = 0;
    const uint8_t maxlen = cb.counts[0];
    for (uint8_t len = 1; len <= maxlen; len++) {
        const uint32_t x = (pos < nbits) ? ((data[pos >> 3] >> (7 - (pos & 7))) & 1u) : 0u;
        pos++;
        code |= int32_t(x);
        const int32_t count = cb.counts[len];
        if (code - first < count) {
            br.bit = pos;
            const int32_t slot = index + code - first;
            int32_t sym = cb.symbols[slot];
            if (cb.symbols == aac::kHcb11_symbols && ((aac::kHcb11_hi[slot >> 3] >> (slot & 7)) & 1u))
                sym |= 256;
            return sym;
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    br.bit = pos;
    return -1;
}

}  // namespace

void AacLcDecoder::reset() {
    std::memset(overlap_, 0, sizeof(overlap_));
    overlap_scale_ = 0.0f;
    primed_ = false;
    prev_window_shape_ = 0;
    error_ = kErrNone;
}

bool AacLcDecoder::configure(uint32_t sample_rate, uint8_t channels, float* scratch, size_t scratch_floats) {
    if ((sample_rate != 24000 && sample_rate != 16000) || channels < 1 || channels > 2)
        return false;
    rate16_ = sample_rate == 16000;
    if (scratch == nullptr || scratch_floats < kScratchFloats)
        return false;
    scratch_ = scratch;
    configured_ = true;
    reset();
    return true;
}

bool AacLcDecoder::decode_ics_info(BitReader& br, Ics& ics) {
    br.skip(1);  // ics_reserved_bit
    ics.window_sequence = uint8_t(br.read(2));
    ics.window_shape = uint8_t(br.read(1));

    if (ics.window_sequence == kEightShort) {
        ics.max_sfb = uint8_t(br.read(4));
        const uint8_t grouping = uint8_t(br.read(7));

        ics.num_windows = 8;
        ics.num_window_groups = 1;
        ics.window_group_length[0] = 1;
        for (int i = 0; i < 7; i++) {
            if ((grouping >> (6 - i)) & 1) {
                ics.window_group_length[ics.num_window_groups - 1]++;
            } else {
                ics.window_group_length[ics.num_window_groups] = 1;
                ics.num_window_groups++;
            }
        }
        ics.num_swb = rate16_ ? kNumSwbShort16 : kNumSwbShort24;
        ics.swb_offset = rate16_ ? kSwbShort16 : kSwbShort24;
    } else {
        ics.max_sfb = uint8_t(br.read(6));
        if (br.read(1) != 0) {  // predictor_data_present: main profile only
            DAB_AAC_SET_ERR(kErrPredictor);
            return false;
        }
        ics.num_windows = 1;
        ics.num_window_groups = 1;
        ics.window_group_length[0] = 1;
        ics.num_swb = rate16_ ? kNumSwbLong16 : kNumSwbLong24;
        ics.swb_offset = rate16_ ? kSwbLong16 : kSwbLong24;
    }

    static_assert(kAacMaxWindowGroups * kNumSwbShort24 <= kAacMaxSfbFlat &&
                      kNumSwbLong24 <= kAacMaxSfbFlat,
                  "flat sfb table too small for 24 kHz frames");

    if (ics.max_sfb > ics.num_swb) {
        DAB_AAC_SET_ERR(kErrMaxSfb);
        return false;
    }
    return true;
}

bool AacLcDecoder::decode_section_data(BitReader& br, Ics& ics) {
    const uint8_t bits = (ics.window_sequence == kEightShort) ? 3 : 5;
    const uint32_t esc = (1u << bits) - 1;

    std::memset(ics.sfb_cb, 0, sizeof(ics.sfb_cb));
    for (uint8_t g = 0; g < ics.num_window_groups; g++) {
        uint8_t k = 0;
        while (k < ics.max_sfb) {
            const uint8_t cb = uint8_t(br.read(4));
            uint32_t len = 0, incr = br.read(bits);
            while (incr == esc) {
                len += esc;
                incr = br.read(bits);
            }
            len += incr;
            if (k + len > ics.max_sfb || br.overrun()) {
                DAB_AAC_SET_ERR(kErrSection);
                return false;
            }
            for (uint32_t i = 0; i < len; i++)
                ics.sfb_cb[ics.band_index(g, uint8_t(k + i))] = cb;
            k = uint8_t(k + len);
        }
    }
    return true;
}

bool AacLcDecoder::decode_scale_factors(BitReader& br, Ics& ics, uint8_t global_gain) {
    int32_t sf = global_gain;
    int32_t noise = int32_t(global_gain) - 90;
    int32_t position = 0; /* intensity, a pair's second channel only */
    bool noise_started = false;

    for (uint8_t g = 0; g < ics.num_window_groups; g++) {
        for (uint8_t sfb = 0; sfb < ics.max_sfb; sfb++) {
            const size_t bi = ics.band_index(g, sfb);
            const uint8_t cb = ics.sfb_cb[bi];
            if (cb == kZeroHcb) {
                ics.scale_factor[bi] = 0;
                continue;
            }
            /* Perceptual noise substitution: the first band carries a 9-bit
             * absolute level, later ones a Huffman-coded delta. */
            if (cb == kNoiseHcb && !noise_started) {
                noise += int32_t(br.read(9));
                noise_started = true;
                ics.scale_factor[bi] = int16_t(noise);
                continue;
            }
            const int32_t d = decode_symbol(br, kScaleFactorBook);
            if (d < 0) {
                DAB_AAC_SET_ERR(kErrHuffman);
                return false;
            }
            if (cb >= kNoiseHcb) {
                int32_t& acc = (cb == kNoiseHcb) ? noise : position;
                acc += d - 60;
                ics.scale_factor[bi] = int16_t(acc);
                continue;
            }
            sf += d - 60;
            if (sf < 0 || sf > 255) {
                DAB_AAC_SET_ERR(kErrScaleFactor);
                return false;
            }
            ics.scale_factor[bi] = int16_t(sf);
        }
    }
    return true;
}

bool AacLcDecoder::decode_pulse_data(BitReader& br, const Ics& ics) {
    const uint8_t count = uint8_t(br.read(2) + 1);
    const uint8_t start_sfb = uint8_t(br.read(6));
    if (start_sfb > ics.num_swb) {
        DAB_AAC_SET_ERR(kErrSection);
        return false;
    }
#ifdef PRALINE
    pulse_count_ = count;
    pulse_start_sfb_ = start_sfb;
    for (uint8_t i = 0; i < count; i++) {
        pulse_offset_[i] = uint16_t(br.read(5));
        pulse_amp_[i] = uint8_t(br.read(4));
    }
#else
    br.bit += size_t(count) * 9;
#endif
    return true;
}

#ifdef PRALINE
bool AacLcDecoder::decode_tns_data(BitReader& br, Ics& ics) {
    const bool is_short = ics.window_sequence == kEightShort;
    const uint8_t n_filt_bits = is_short ? 1 : 2;
    const uint8_t length_bits = is_short ? 4 : 6;
    const uint8_t order_bits = is_short ? 3 : 5;
    const uint8_t max_order = is_short ? kTnsMaxOrderShort : kTnsMaxOrderLong;
    static_assert(kTnsMaxOrderLong <= kAacMaxTnsOrder && kTnsMaxOrderShort <= kAacMaxTnsOrder,
                  "TnsFilter coef array too small");

    for (uint8_t w = 0; w < ics.num_windows; w++) {
        const uint8_t n_filt = uint8_t(br.read(n_filt_bits));
        ics.tns_n_filt[w] = n_filt;
        if (n_filt == 0)
            continue;
        const uint8_t coef_res = uint8_t(br.read(1));
        const uint8_t max_f = is_short ? 1 : 3;
        for (uint8_t f = 0; f < n_filt && f < max_f; f++) {
            const uint8_t length = uint8_t(br.read(length_bits));
            const uint8_t order = uint8_t(br.read(order_bits));
            TnsFilter& tf = ics.tns_filt[is_short ? w : f];
            tf.length = length;
            tf.order = order;
            if (order > max_order) {
                error_ = kErrSection;
                return false;
            }
            if (order == 0)
                continue;
            const uint8_t dir = uint8_t(br.read(1));
            const uint8_t comp = uint8_t(br.read(1));
            const uint8_t coef_bits = uint8_t(coef_res + 3 - comp);
            tf.flags = uint8_t((dir & 1u) | ((comp & 1u) << 1) | ((coef_res & 1u) << 2));
            for (uint8_t i = 0; i < order; i++)
                tf.coef[i] = int8_t(br.read(coef_bits));
        }
    }
    return true;
}
#else
bool AacLcDecoder::decode_tns_data(BitReader& br, Ics& ics) {
    const bool is_short = ics.window_sequence == kEightShort;
    for (uint8_t w = 0; w < ics.num_windows; w++) {
        const uint8_t n_filt = uint8_t(br.read(is_short ? 1 : 2));
        if (n_filt == 0)
            continue;
        const uint8_t coef_res = uint8_t(br.read(1));
        const uint8_t max_f = is_short ? 1 : 3;
        for (uint8_t f = 0; f < n_filt && f < max_f; f++) {
            br.skip(is_short ? 4 : 6);
            const uint8_t order = uint8_t(br.read(is_short ? 3 : 5));
            if (order > (is_short ? kTnsMaxOrderShort : kTnsMaxOrderLong)) {
                DAB_AAC_SET_ERR(kErrSection);
                return false;
            }
            if (order != 0) {
                br.skip(1);
                br.bit += size_t(order) * (coef_res + 3u - br.read(1));
            }
        }
    }
    return true;
}
#endif

bool AacLcDecoder::decode_spectral_data(BitReader& br, const Ics& ics, float* spec) {
    std::memset(spec, 0, kAacFrameLength * sizeof(float));

    const uint16_t window_len = (ics.window_sequence == kEightShort) ? uint16_t(kAacShortLength)
                                                                     : uint16_t(kAacFrameLength);
    uint8_t window_base = 0; /* first window of the current group */

    for (uint8_t g = 0; g < ics.num_window_groups; g++) {
        const uint8_t group_windows = ics.window_group_length[g];
        for (uint8_t sfb = 0; sfb < ics.max_sfb; sfb++) {
            const size_t bi = ics.band_index(g, sfb);
            const uint8_t cb = ics.sfb_cb[bi];
            if (cb == kZeroHcb || cb >= kNoiseHcb)
                continue;
            if (cb > 11) {
                DAB_AAC_SET_ERR(kErrSection);
                return false;
            }
            const BookInfo& info = kBooks[cb - 1];
            const Codebook& book = kCodebooks[cb - 1];
#ifdef PRALINE
            /* x / radix as (x * recip) >> 16: exact for every symbol (<= 288). */
            const uint32_t recip = (65536u + info.radix - 1) / info.radix;
#endif
            const uint16_t lo = ics.swb(sfb);
            const uint16_t hi = ics.swb(sfb + 1);
            /* Dequantise here: keeping quantised values would cost 1.9 KB RAM. */
            const float gain = exp2_quarter(int32_t(ics.scale_factor[bi]) - 100);

            for (uint8_t w = 0; w < group_windows; w++) {
                float* out = &spec[size_t(window_base + w) * window_len];
                for (uint16_t k = lo; k < hi; k += info.values) {
                    const int32_t sym = decode_symbol(br, book);
                    if (sym < 0 || br.overrun()) {
                        error_ = kErrHuffman;
                        return false;
                    }
                    /* The symbol is the tuple in the book's radix, most
                     * significant value first. */
                    int32_t v[4];
#ifdef PRALINE
                    uint32_t rest = uint32_t(sym);
                    for (int i = info.values - 1; i >= 0; i--) {
                        const uint32_t q = (rest * recip) >> 16;
                        v[i] = int32_t(rest - q * info.radix);
                        rest = q;
                    }
#else
                    int32_t rest = sym;
                    for (int i = info.values - 1; i >= 0; i--) {
                        v[i] = rest % info.radix;
                        rest /= info.radix;
                    }
#endif
                    /* An unsigned book sends every non-zero value's sign bit
                     * first, then codebook 11's escapes; per value loses sync. */
                    if (info.unsigned_cb) {
                        uint8_t neg = 0;
                        for (uint8_t i = 0; i < info.values; i++)
#ifdef PRALINE
                            if (v[i] != 0 && read_bit(br))
#else
                            if (v[i] != 0 && br.read(1))
#endif
                                neg |= uint8_t(1u << i);
                        if (cb == 11) {
                            for (uint8_t i = 0; i < info.values; i++) {
                                if (v[i] != 16)
                                    continue;
                                /* Ones terminated by a zero give the exponent,
                                 * then that many plus four value bits. */
                                uint8_t n = 0;
                                while (br.read(1) == 1 && n < 16)
                                    n++;
                                v[i] = int32_t((1u << (n + 4)) | br.read(uint8_t(n + 4)));
                                if (v[i] > 8191)
                                    v[i] = 8191;
                            }
                        }
                        for (uint8_t i = 0; i < info.values; i++)
                            if (neg & (1u << i))
                                v[i] = -v[i];
                    } else {
                        for (uint8_t i = 0; i < info.values; i++)
                            v[i] -= info.bias;
                    }
                    for (uint8_t i = 0; i < info.values; i++)
                        if (k + i < hi)
                            out[k + i] = pow43(v[i]) * gain;
                }
            }
        }
        window_base = uint8_t(window_base + group_windows);
    }
    return !br.overrun();
}

#ifdef PRALINE
/* Pulses adjust the quantised magnitude of at most four coefficients: undoing
 * and redoing the power law is cheaper than keeping every quantised value. */
void AacLcDecoder::apply_pulses(const Ics& ics, float* spec) {
    if (!pulse_present_ || ics.window_sequence == kEightShort)
        return;
    uint16_t k = ics.swb(pulse_start_sfb_);
    uint8_t sfb = pulse_start_sfb_;
    for (uint8_t i = 0; i < pulse_count_; i++) {
        k = uint16_t(k + pulse_offset_[i]);
        if (k >= kAacFrameLength)
            break;
        while (sfb + 1 < ics.max_sfb && ics.swb(sfb + 1) <= k)
            sfb++;
        const float gain = exp2_quarter(int32_t(ics.scale_factor[ics.band_index(0, sfb)]) - 100);
        if (gain <= 0.0f)
            continue;
        const float scaled = spec[k] / gain;
        const float mag = scaled < 0 ? -scaled : scaled;
        int32_t q = int32_t(pow34(mag) + 0.5f);
        if (scaled < 0)
            q = -q;
        q = (q > 0) ? q + pulse_amp_[i] : q - pulse_amp_[i];
        spec[k] = pow43(q) * gain;
    }
}

void AacLcDecoder::apply_tns(const Ics& ics, float* spec) {
    const bool is_short = ics.window_sequence == kEightShort;
    const uint16_t window_len = is_short ? uint16_t(kAacShortLength) : uint16_t(kAacFrameLength);
    const uint8_t max_band = is_short ? kTnsMaxBandsShort : (rate16_ ? kTnsMaxBandsLong16 : kTnsMaxBandsLong24);
    const uint8_t max_order = is_short ? kTnsMaxOrderShort : kTnsMaxOrderLong;
    const uint8_t max_f = is_short ? 1 : 3;

    for (uint8_t w = 0; w < ics.num_windows; w++) {
        uint16_t bottom = ics.num_swb;
        for (uint8_t f = 0; f < ics.tns_n_filt[w] && f < max_f; f++) {
            const TnsFilter& tf = ics.tns_filt[is_short ? w : f];
            const uint16_t top = bottom;
            bottom = (top > tf.length) ? uint16_t(top - tf.length) : 0;
            uint8_t order = tf.order;
            if (order == 0)
                continue;
            if (order > max_order)
                order = max_order;

            /* Reflection coefficients to LPC, by the usual step-up. */
            float lpc[kTnsMaxOrderLong + 1];
            const int16_t* tbl = kTnsCoefQ15[2 * ((tf.flags >> 1) & 1u) + ((tf.flags >> 2) & 1u)];
            lpc[0] = 1.0f;
            for (uint8_t m = 1; m <= order; m++) {
                float b[kTnsMaxOrderLong + 1];
                lpc[m] = float(tbl[uint8_t(tf.coef[m - 1]) & 0x0F]) * (1.0f / 32768.0f);
                for (uint8_t i = 1; i < m; i++)
                    b[i] = lpc[i] + lpc[m] * lpc[m - i];
                for (uint8_t i = 1; i < m; i++)
                    lpc[i] = b[i];
            }

            uint16_t start = bottom < max_band ? bottom : max_band;
            start = start < ics.max_sfb ? start : ics.max_sfb;
            start = ics.swb(start);
            uint16_t end = top < max_band ? top : max_band;
            end = end < ics.max_sfb ? end : ics.max_sfb;
            end = ics.swb(end);
            if (end <= start)
                continue;

            const uint16_t size = uint16_t(end - start);
            int step = 1;
            uint16_t at = start;
            if (tf.flags & 1u) {
                step = -1;
                at = uint16_t(end - 1);
            }

            /* All-pole synthesis over the band. */
            float state[kTnsMaxOrderLong] = {0.0f};
            float* s = &spec[size_t(w) * window_len];
            for (uint16_t i = 0; i < size; i++) {
                float y = s[at];
                for (uint8_t j = 0; j < order; j++)
                    y -= state[j] * lpc[j + 1];
                for (uint8_t j = uint8_t(order - 1); j > 0; j--)
                    state[j] = state[j - 1];
                state[0] = y;
                s[at] = y;
                at = uint16_t(int(at) + step);
            }
        }
    }
}
#endif

/* `ls` (channel 0) and `rs` (channel 1) of a common-window pair to (L+R)/2,
 * in FAAD2's order: M/S (not where the right band is intensity or the left is
 * noise), intensity, then each channel's own TNS. `ms` is at the M/S mask. */
void AacLcDecoder::mix_pair(const Ics& r, float* ls, float* rs, BitReader ms, uint8_t ms_mask_present) {
    const Ics& l = ics_;
    const unsigned window_len = (l.window_sequence == kEightShort) ? kAacShortLength : kAacFrameLength;
    unsigned window_base = 0;
    for (unsigned g = 0; g < l.num_window_groups; g++) {
        for (unsigned sfb = 0; sfb < l.max_sfb; sfb++) {
            const bool ms_bit = ms_mask_present == 1 && ms.read(1);
            const size_t bi = r.band_index(uint8_t(g), uint8_t(sfb));
            const uint8_t cb = r.sfb_cb[bi];
            const bool intensity = cb >= kIntensityHcb2;
            float scale = 0.0f;
            if (intensity) {
                scale = exp2_quarter(-int32_t(r.scale_factor[bi]));
                if ((cb == kIntensityHcb2) != ms_bit)
                    scale = -scale;
            } else if (!(ms_bit || ms_mask_present == 2) || l.sfb_cb[bi] == kNoiseHcb) {
                continue;
            }
            for (unsigned w = window_base; w < window_base + l.window_group_length[g]; w++) {
                float* a = &ls[w * window_len];
                float* b = &rs[w * window_len];
                for (unsigned k = l.swb(sfb); k < l.swb(sfb + 1); k++) {
                    const float m = a[k], s = b[k];
                    if (intensity) {
                        b[k] = m * scale;
                    } else {
                        a[k] = m + s;
                        b[k] = m - s;
                    }
                }
            }
        }
        window_base += l.window_group_length[g];
    }
#ifdef PRALINE
    /* With tns_present 0 every tns_n_filt is 0 and this is a no-op. */
    apply_tns(l, ls);
    apply_tns(r, rs);
#endif
    for (size_t k = 0; k < kAacFrameLength; k++)
        ls[k] = 0.5f * (ls[k] + rs[k]);
}

namespace {

/* Complex FFT for n = 15 * 2^m (480 long, 60 short): a fifteen-point DFT and a
 * radix-2 FFT. Unnormalised, +i direction, as the IMDCT expects. */
constexpr size_t kFftMax = 480;
constexpr size_t kRadix1 = 15;

struct Cplx {
    float re, im;
};

/* exp(+2*pi*i*m/480), first quadrant only: the rest by symmetry, smaller sizes
 * by stride. In flash, as RAM is scarcer (dab_aac_tables.hpp). */
constexpr size_t kQuadrant = kFftMax / 4;

constexpr float kQ15 = 1.0f / 32768.0f;

DAB_AAC_INLINE constexpr float cos_quadrant(size_t m) {
#ifdef PRALINE
    return float(aac::kCosQuadrantQ15[m]) * kQ15;
#else
    const size_t k = m >> 1;
    const int32_t v = (m & 1u) ? ((int32_t(aac::kCosQuadrantQ15[k]) + int32_t(aac::kCosQuadrantQ15[k + 1])) >> 1)
                               : int32_t(aac::kCosQuadrantQ15[k]);
    return float(v) * kQ15;
#endif
}

#ifdef PRALINE
DAB_AAC_INLINE
#endif
constexpr Cplx twiddle_quadrant(size_t m) {
    return {cos_quadrant(m), cos_quadrant(kQuadrant - m)};
}

/* exp(+2*pi*i*m/480) for m < 480, by symmetry from the Q15 cosine quadrant. */
#ifdef PRALINE
DAB_AAC_INLINE constexpr Cplx w480(size_t m) {
    if (m <= kQuadrant)
        return twiddle_quadrant(m);
    if (m <= 2 * kQuadrant) {
        const Cplx q = twiddle_quadrant(2 * kQuadrant - m);
        return {-q.re, q.im};
    }
    if (m <= 3 * kQuadrant) {
        const Cplx q = twiddle_quadrant(m - 2 * kQuadrant);
        return {-q.re, -q.im};
    }
    const Cplx q = twiddle_quadrant(kFftMax - m);
    return {q.re, -q.im};
}
#else
constexpr Cplx w480(size_t m) {
    const bool flip_re = m > kQuadrant && m <= 3 * kQuadrant;
    const bool flip_im = m > 2 * kQuadrant;
    const size_t qm = (m <= kQuadrant)       ? m
                      : (m <= 2 * kQuadrant) ? (2 * kQuadrant - m)
                      : (m <= 3 * kQuadrant) ? (m - 2 * kQuadrant)
                                             : (kFftMax - m);
    const Cplx q = twiddle_quadrant(qm);
    return {flip_re ? -q.re : q.re, flip_im ? -q.im : q.im};
}
#endif

constexpr Cplx w15(size_t m) {
    return w480((m % kRadix1) * (kFftMax / kRadix1));
}

#ifdef PRALINE
/* The radix-3 outputs' twiddles W15^b and W15^2b, and the power-of-two rows'
 * W32^k: w480()'s own values, loaded instead of rebuilt from the quadrant on
 * every butterfly. */
constexpr Cplx kW15[9] = {w15(0), w15(1), w15(2), w15(3), w15(4), w15(5), w15(6), w15(7), w15(8)};
constexpr Cplx kW32[16] = {w480(0), w480(15), w480(30), w480(45), w480(60), w480(75),
                           w480(90), w480(105), w480(120), w480(135), w480(150), w480(165),
                           w480(180), w480(195), w480(210), w480(225)};
static_assert(kAacFrameLength / 2 / kRadix1 <= 32, "the rows outgrew kW32");
static_assert((kAacShortLength / 2 / kRadix1) % 4 == 0, "the fused first pass takes rows of four");
#endif

DAB_AAC_INLINE Cplx cmul(const Cplx& a, const Cplx& b) {
    return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
}

#ifndef PRALINE
/* exp(2*pi*i*(k + 1/8)/n), n = 1920 or 240, without cosf/sinf (~3 KB). In 1/480
 * units the angle is a quadrant index plus one of five remainders, (k >> 2) +
 * (k & 3 + 1/8)/4 or 2k + 1/4, so one complex multiply does it (~2 ulp).
 * `is_short`, not n, so a third transform size cannot take the wrong branch. */
constexpr Cplx kRotLong[4] = {
    /* exp(2*pi*i*(r + 1/8)/1920) */
    {9.999999404e-01f, 4.090615257e-04f},
    {9.999932051e-01f, 3.681545611e-03f},
    {9.999758005e-01f, 6.953990087e-03f},
    {9.999477267e-01f, 1.022636052e-02f},
};
constexpr Cplx kRotShort = {9.999946356e-01f, 3.272486618e-03f}; /* exp(2*pi*i/1920) */
#endif

static_assert(2 * kAacFrameLength == 4 * kFftMax,
              "the long transform's angles must be quarters of the twiddle grid");
static_assert(4 * kAacShortLength == kFftMax,
              "the short transform's angles must be doubles of the twiddle grid");
static_assert((kAacFrameLength / 2 - 1) / 4 <= kQuadrant, "long index leaves the quadrant");
static_assert(2 * (kAacShortLength / 2 - 1) <= kQuadrant, "short index leaves the quadrant");
static_assert((kAacFrameLength / 2) % 2 == 0 && (kAacShortLength / 2) % 2 == 0,
              "n4 must be even, or the paired in-place pre-rotation meets itself");

#ifdef PRALINE
/* The same angles, exp(2*pi*i*(k + 1/8)/n), walked by a complex multiply a
 * step: k = 0, the step, and k = n/4 - 1, long (n = 1920) then short. The
 * float walk drifts < 4.4e-6 over 480 steps, under the Q15 quadrant's 1.5e-5. */
constexpr Cplx kRot[2][3] = {
    {{9.9999994040e-01f, 4.0906152572e-04f}, {9.9999463558e-01f, 3.2724866178e-03f}, {2.8634269256e-03f, 9.9999588728e-01f}},
    {{9.9999463558e-01f, 3.2724866178e-03f}, {9.9965733290e-01f, 2.6176948100e-02f}, {2.2905442864e-02f, 9.9973762035e-01f}},
};
#else
Cplx pre_rotation(size_t k, bool is_short) {
    if (is_short)
        return cmul(twiddle_quadrant(2 * k), kRotShort);
    return cmul(twiddle_quadrant(k >> 2), kRotLong[k & 3]);
}
#endif

void fft_pow2(Cplx* x, size_t n) {
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            const Cplx t = x[i];
            x[i] = x[j];
            x[j] = t;
        }
    }
#ifdef PRALINE
    /* The first two stages in one pass: their twiddles are 1 and +i. */
    for (size_t a = 0; a < n; a += 4) {
        const Cplx x0 = x[a], x1 = x[a + 1], x2 = x[a + 2], x3 = x[a + 3];
        const float s0r = x0.re + x1.re, s0i = x0.im + x1.im, d0r = x0.re - x1.re, d0i = x0.im - x1.im;
        const float s1r = x2.re + x3.re, s1i = x2.im + x3.im, d1r = x2.re - x3.re, d1i = x2.im - x3.im;
        x[a] = {s0r + s1r, s0i + s1i};
        x[a + 2] = {s0r - s1r, s0i - s1i};
        x[a + 1] = {d0r - d1i, d0i + d1r};
        x[a + 3] = {d0r + d1i, d0i - d1r};
    }
    /* Then twiddle-outer: each loads once, from kW32. */
    for (size_t len = 8; len <= n; len <<= 1) {
        const size_t half = len / 2;
        for (size_t k = 0; k < half; k++) {
            const Cplx w = kW32[k * (32 / len)];
            for (size_t i = k; i < n; i += len) {
                const Cplx u = x[i];
                const Cplx v = cmul(x[i + half], w);
                x[i] = {u.re + v.re, u.im + v.im};
                x[i + half] = {u.re - v.re, u.im - v.im};
            }
        }
    }
#else
    for (size_t len = 2; len <= n; len <<= 1) {
        const size_t half = len / 2;
        /* twiddle(k*(n/len), n) is w480(k * kFftMax/len) whatever n is, and
         * k < len/2 keeps the index below kFftMax: no modulo needed. */
        const size_t wstep = kFftMax / len;
        for (size_t i = 0; i < n; i += len) {
            size_t wi = 0;
            for (size_t k = 0; k < half; k++) {
                const Cplx w = w480(wi);
                wi += wstep;
                const Cplx u = x[i + k];
                const Cplx v = cmul(x[i + k + half], w);
                x[i + k] = {u.re + v.re, u.im + v.im};
                x[i + k + half] = {u.re - v.re, u.im - v.im};
            }
        }
    }
#endif
}

/* The IMDCT's fifteen-point DFT as 3 x 5 Cooley-Tukey, j = 5*a + b,
 * k = k1 + 3*k2: ~100 real multiplies against the direct sum's 900.
 * W3 = kW15[5], W5 = kW15[3], W5^2 = kW15[6]. Not bit-identical to the direct
 * sum (summation order) but no less accurate: worst error 6.9e-7 of the
 * vector's rms. */
#ifdef PRALINE
void dft15_ct(const Cplx* in, size_t in_stride, Cplx* out) {
    constexpr float c3 = w15(5).re, s3 = w15(5).im; /* exp(2*pi*i/3) */
    constexpr float c1 = w15(3).re, s1 = w15(3).im; /* exp(2*pi*i/5) */
    constexpr float c2 = w15(6).re, s2 = w15(6).im; /* exp(4*pi*i/5) */

    /* Five radix-3 DFTs, twiddled on the way out. */
    Cplx a[5][3];
    for (size_t b = 0; b < 5; b++) {
        const Cplx t0 = in[in_stride * b];
        const Cplx t1 = in[in_stride * (b + 5)];
        const Cplx t2 = in[in_stride * (b + 10)];
        const float sr = t1.re + t2.re, si = t1.im + t2.im;
        const float dr = t1.re - t2.re, di = t1.im - t2.im;
        const float br = t0.re + c3 * sr, bi = t0.im + c3 * si;
        a[b][0] = {t0.re + sr, t0.im + si};
        a[b][1] = {br - s3 * di, bi + s3 * dr};
        a[b][2] = {br + s3 * di, bi - s3 * dr};
        if (b != 0) {
            a[b][1] = cmul(a[b][1], kW15[b]);
            a[b][2] = cmul(a[b][2], kW15[2 * b]);
        }
    }

    /* Three radix-5 DFTs, which land the output directly at k = k1 + 3*k2. */
    for (size_t k1 = 0; k1 < 3; k1++) {
        const Cplx y0 = a[0][k1], y1 = a[1][k1], y2 = a[2][k1];
        const Cplx y3 = a[3][k1], y4 = a[4][k1];
        const float u1r = y1.re + y4.re, u1i = y1.im + y4.im;
        const float u2r = y2.re + y3.re, u2i = y2.im + y3.im;
        const float v1r = y1.re - y4.re, v1i = y1.im - y4.im;
        const float v2r = y2.re - y3.re, v2i = y2.im - y3.im;
        out[k1] = {y0.re + u1r + u2r, y0.im + u1i + u2i};
        const float p1r = y0.re + c1 * u1r + c2 * u2r;
        const float p1i = y0.im + c1 * u1i + c2 * u2i;
        const float q1r = s1 * v1r + s2 * v2r, q1i = s1 * v1i + s2 * v2i;
        out[k1 + 3] = {p1r - q1i, p1i + q1r};
        out[k1 + 12] = {p1r + q1i, p1i - q1r};
        const float p2r = y0.re + c2 * u1r + c1 * u2r;
        const float p2i = y0.im + c2 * u1i + c1 * u2i;
        const float q2r = s2 * v1r - s1 * v2r, q2i = s2 * v1i - s1 * v2i;
        out[k1 + 6] = {p2r - q2i, p2i + q2r};
        out[k1 + 9] = {p2r + q2i, p2i - q2r};
    }
}
#else
/* 3 x 5 Cooley-Tukey with a compact radix-5 loop: 56 twiddled multiplies per
 * column vs 210 for direct 15-pt (~3.8x faster) and ~300 B smaller than full
 * unrolled radix-5. */
__attribute__((noinline)) void dft15_ct(const Cplx* in, size_t in_stride, Cplx* out) {
    constexpr float c3 = w15(5).re, s3 = w15(5).im;

    Cplx a[5][3];
    for (size_t b = 0; b < 5; b++) {
        const Cplx t0 = in[in_stride * b];
        const Cplx t1 = in[in_stride * (b + 5)];
        const Cplx t2 = in[in_stride * (b + 10)];
        const float sr = t1.re + t2.re, si = t1.im + t2.im;
        const float dr = t1.re - t2.re, di = t1.im - t2.im;
        const float br = t0.re + c3 * sr, bi = t0.im + c3 * si;
        a[b][0] = {t0.re + sr, t0.im + si};
        a[b][1] = cmul({br - s3 * di, bi + s3 * dr}, w480(b * 32));
        a[b][2] = cmul({br + s3 * di, bi - s3 * dr}, w480(2 * b * 32));
    }

    for (size_t k1 = 0; k1 < 3; k1++) {
        for (size_t k2 = 0; k2 < 5; k2++) {
            Cplx sum = a[0][k1];
            const size_t step = k2 * (kFftMax / 5);
            size_t idx = step;
            for (size_t b = 1; b < 5; b++) {
                const Cplx p = cmul(a[b][k1], w480(idx));
                sum.re += p.re;
                sum.im += p.im;
                idx += step;
                if (idx >= kFftMax)
                    idx -= kFftMax;
            }
            out[k1 + 3 * k2] = sum;
        }
    }
}
#endif

void fft15x2(Cplx* x, size_t n, Cplx* scratch) {
    const size_t n2 = n / kRadix1;

    /* twiddle((c*k) % n, n) is w480((c*k*stride) % kFftMax) since
     * stride * n == kFftMax, so the index walks by c*stride. */
    const size_t stride = kFftMax / n;
    /* One fifteen-point DFT per column, twiddled on the way out. */
    for (size_t c = 0; c < n2; c++) {
        Cplx col[kRadix1];
        dft15_ct(&x[c], n2, col);
        /* c*stride < 32 cannot leave the table; the wrap guards a third size. */
        const size_t out_step = c * stride;
        size_t out_idx = 0;
        for (size_t k = 0; k < kRadix1; k++) {
            scratch[k * n2 + c] = cmul(col[k], w480(out_idx));
            out_idx += out_step;
            if (out_idx >= kFftMax)
                out_idx -= kFftMax;
        }
    }

    /* Power-of-two FFT per row, landing the output at X[k1 + 15*k2]. */
    for (size_t k1 = 0; k1 < kRadix1; k1++) {
        fft_pow2(&scratch[k1 * n2], n2);
        for (size_t k2 = 0; k2 < n2; k2++)
            x[k1 + kRadix1 * k2] = scratch[k1 * n2 + k2];
    }
}

/* N/4-point-FFT IMDCT core, `half` coefficients transformed in place in `z`.
 * `scratch` holds half/2 Cplx (half floats) for fft15x2 and must not overlap `z`.
 * Samples are read directly via imdct_first_half / imdct_second_half so no
 * 2*half time array is needed. */
void imdct_core(Cplx* z, size_t half, Cplx* scratch, bool is_short) {
    const size_t n4 = half / 2;
#ifdef PRALINE
    const Cplx* const rot = kRot[is_short ? 1 : 0];
    const Cplx step = rot[1], back{step.re, -step.im};
    Cplx wk = rot[0], wj = rot[2];
#endif

    for (size_t k = 0; k < n4 / 2; k++) {
        const size_t j = n4 - 1 - k;
        /* All four read before either word is written back. */
        const float a_re = z[k].re, a_im = z[k].im;
        const float b_re = z[j].re, b_im = z[j].im;

#ifndef PRALINE
        const Cplx wk = pre_rotation(k, is_short);
        const Cplx wj = pre_rotation(j, is_short);
#endif
        const float ck = wk.re, sk = wk.im;
        const float cj = wj.re, sj = wj.im;

        /* iteration k: x1 = in[2k] = a_re, x2 = in[n2-1-2k] = in[2j+1] = b_im
         * iteration j: x1 = in[2j] = b_re, x2 = in[n2-1-2j] = in[2k+1] = a_im */
        z[k].re = b_im * ck - a_re * sk;
        z[k].im = a_re * ck + b_im * sk;
        z[j].re = a_im * cj - b_re * sj;
        z[j].im = b_re * cj + a_im * sj;
#ifdef PRALINE
        wk = cmul(wk, step);
        wj = cmul(wj, back);
#endif
    }

    fft15x2(z, n4, scratch);

#ifdef PRALINE
    Cplx w = rot[0];
#endif
    for (size_t k = 0; k < n4; k++) {
#ifdef PRALINE
        const Cplx v = w;
        w = cmul(w, step);
        const float c = v.re, s = v.im;
#else
        const Cplx w = pre_rotation(k, is_short);
        const float c = w.re, s = w.im;
#endif
        const float re = z[k].re, im = z[k].im;
        z[k].im = im * c + re * s;
        z[k].re = re * c - im * s;
    }
}

#ifdef PRALINE
DAB_AAC_INLINE
#endif
float imdct_first_half(const Cplx* z, size_t half, size_t i) {
    const size_t n4 = half >> 1;
    const size_t n8 = half >> 2;
    if (i < n4) {
        const size_t m = i >> 1;
        return (i & 1u) ? -z[n8 - 1 - m].re : z[n8 + m].im;
    }
    const size_t j = i - n4;
    const size_t m = j >> 1;
    return (j & 1u) ? -z[n4 - 1 - m].im : z[m].re;
}

#ifdef PRALINE
DAB_AAC_INLINE
#endif
float imdct_second_half(const Cplx* z, size_t half, size_t i) {
    const size_t n4 = half >> 1;
    const size_t n8 = half >> 2;
    if (i < n4) {
        const size_t m = i >> 1;
        return (i & 1u) ? -z[n8 - 1 - m].im : z[n8 + m].re;
    }
    const size_t j = i - n4;
    const size_t m = j >> 1;
    return (j & 1u) ? z[n4 - 1 - m].re : -z[m].im;
}

#if defined(PRALINE) && defined(__arm__) && defined(__ARM_FP)
/* VCVT truncates, saturates to int32 and turns NaN (a CRC-valid but hostile
 * unit can drive TNS past float range) into 0; SSAT finishes the clamp. */
DAB_AAC_INLINE int16_t float_to_pcm16(float v) {
    float t;
    __asm("vcvt.s32.f32 %0, %1" : "=t"(t) : "t"(v));
    int32_t i;
    __asm("vmov %0, %1" : "=r"(i) : "t"(t));
    __asm("ssat %0, #16, %1" : "=r"(i) : "r"(i));
    return int16_t(i);
}
#else
inline int16_t float_to_pcm16(float v) {
    if (v > 32767.0f)
        v = 32767.0f;
    else if (v < -32768.0f)
        v = -32768.0f;
    else if (v != v)
        v = 0.0f; /* a CRC-valid but hostile unit can drive TNS past float range */
    return int16_t(v);
}
#endif

#ifdef PRALINE
/* A rising window half in Q15 units, one sample a step. Sine interpolates
 * kCosQuadrantQ15 (-88 dB, <1.4 LSB), KBD stride-16 (long, -70 dB) and stride-2
 * (short, -67 dB) knots, all linearly: a step adds the slope, a knot reloads
 * it. With `flats` (the long side of a start/stop frame): 420 zeros, the short
 * window, then ones. */
class Rise {
   public:
    Rise(uint8_t shape, bool is_short, bool flats)
        : p_(shape ? (is_short ? aac::kKbdShortKnots : aac::kKbdLongKnots) : &aac::kCosQuadrantQ15[kQuadrant]),
          step_(shape ? 1 : -1),
          span_(uint8_t(shape ? (is_short ? 2 : 16) : (is_short ? 1 : 8))),
          off_(shape ? 0.0f : 0.5f),
          inv_(1.0f / float(span_)),
          knots_(uint16_t((is_short ? kAacShortLength : kAacFrameLength) / span_)),
          zeros_(flats) {}

    DAB_AAC_INLINE float next() {
        if (left_ == 0)
            reload();
        left_--;
        const float v = v_;
        v_ += d_;
        return v;
    }

   private:
    void reload() {
        if (zeros_) {
            zeros_ = false;
            left_ = (kAacFrameLength - kAacShortLength) / 2;
            return;
        }
        if (knots_) {
            knots_--;
            const int32_t a = p_[0];
            p_ += step_;
            d_ = float(p_[0] - a) * inv_;
            v_ = float(a) + d_ * off_;
            left_ = span_;
            return;
        }
        v_ = 32767.0f;
        d_ = 0.0f;
        left_ = 0xFFFF;
    }

    const int16_t* p_;
    int8_t step_;
    uint8_t span_;
    float off_, inv_;
    uint16_t knots_;
    bool zeros_;
    uint16_t left_{0};
    float v_{0.0f}, d_{0.0f};
};
#else
/* Rising-half window in Q15 units (0..32768): Sine linearly interpolated from
 * kCosQuadrantQ15, KBD from stride-32 / stride-4 knots. */
float window_val(uint8_t shape, bool is_short, size_t i) {
    if (!shape) {
        const size_t idx = is_short ? (i >> 1) : (i >> 4);
        const int32_t a = aac::kCosQuadrantQ15[60 - idx];
        const int32_t b = aac::kCosQuadrantQ15[59 - idx];
        const float frac = is_short ? (float(i & 1u) + 0.5f) * 0.5f
                                    : (float(i & 15u) + 0.5f) * 0.0625f;
        return float(a) + float(b - a) * frac;
    }
    const size_t idx = is_short ? (i >> 2) : (i >> 5);
    const int16_t* tbl = is_short ? aac::kKbdShortKnots : aac::kKbdLongKnots;
    const float frac = is_short ? float(i & 3u) * 0.25f : float(i & 31u) * 0.03125f;
    return float(tbl[idx]) + float(tbl[idx + 1] - tbl[idx]) * frac;
}
#endif

}  // namespace

void AacLcDecoder::store_overlap(const float* src, size_t count) {
    float max_abs = 0.0f;
    for (size_t i = 0; i < count; i++) {
        const float v = src[i];
        const float a = (v < 0.0f) ? -v : v;
        if (a > max_abs)
            max_abs = a;
    }
    if (max_abs <= 0.0f || !(max_abs < 1.0e30f)) {
        overlap_scale_ = 0.0f;
        std::memset(overlap_, 0, sizeof(overlap_));
        return;
    }
    overlap_scale_ = max_abs * (1.0f / 32767.0f);
    const float inv = 32767.0f / max_abs;
    for (size_t i = 0; i < count; i++) {
        const float q = src[i] * inv;
        overlap_[i] = float_to_pcm16(q >= 0.0f ? q + 0.5f : q - 0.5f);
    }
    for (size_t i = count; i < kAacFrameLength; i++)
        overlap_[i] = 0;
}

void AacLcDecoder::filterbank(const Ics& ics, int16_t* pcm) {
    const bool is_short = ics.window_sequence == kEightShort;
    const size_t half = kAacFrameLength;

    /* The IMDCT's 2/N uses each transform's own N (1920 long, 240 short); one
     * factor for the frame leaves short blocks eight times too small, a hole
     * wherever the encoder switches. */
    const float norm_long = kQ15 * 2.0f / float(2 * kAacFrameLength);
    const float norm_short = kQ15 * 2.0f / float(2 * kAacShortLength);

    const uint8_t prev_shape = prev_window_shape_;
    const uint8_t cur_shape = ics.window_shape;
    const size_t flat = (kAacFrameLength - kAacShortLength) / 2;
    const float ov_scale = overlap_scale_;

    if (!is_short) {
        Cplx* const z = reinterpret_cast<Cplx*>(scratch_);
        float* const next_ov = scratch_ + kAacFrameLength;
        imdct_core(z, half, reinterpret_cast<Cplx*>(next_ov), false);

#ifdef PRALINE
        /* z into pcm, then into next_ov (which reuses scratch_+960); the
         * falling window is the rising one walked from the end. */
        const bool stop = ics.window_sequence == kLongStop, start = ics.window_sequence == kLongStart;
        Rise w1(prev_shape, stop, stop);
        for (size_t i = 0; i < half; i++)
            pcm[i] = float_to_pcm16(float(overlap_[i]) * ov_scale + imdct_first_half(z, half, i) * w1.next() * norm_long);
        Rise w2(cur_shape, start, start);
        for (size_t i = half; i-- > 0;)
            next_ov[i] = imdct_second_half(z, half, i) * w2.next() * norm_long;
#else
        /* Stream directly from z into pcm and next_ov (which reuses scratch_+960). */
        for (size_t i = 0; i < half; i++) {
            float w1;
            if (ics.window_sequence == kLongStop) {
                if (i < flat)
                    w1 = 0.0f;
                else if (i < flat + kAacShortLength)
                    w1 = window_val(prev_shape, true, i - flat);
                else
                    w1 = 32767.0f;
            } else {
                w1 = window_val(prev_shape, false, i);
            }
            const float t1 = imdct_first_half(z, half, i) * w1 * norm_long;
            pcm[i] = float_to_pcm16(float(overlap_[i]) * ov_scale + t1);

            float w2;
            if (ics.window_sequence == kLongStart) {
                if (i < flat)
                    w2 = 32767.0f;
                else if (i < flat + kAacShortLength)
                    w2 = window_val(cur_shape, true, kAacShortLength - 1 - (i - flat));
                else
                    w2 = 0.0f;
            } else {
                w2 = window_val(cur_shape, false, half - 1 - i);
            }
            next_ov[i] = imdct_second_half(z, half, i) * w2 * norm_long;
        }
#endif
        store_overlap(next_ov, half);
    } else {
        /* Eight 120 -> 240 transforms land in time[420..1499] = 1,080 floats,
         * which fits in scratch_[960..2039]. Window 0 borrows acc[240..359] as
         * its 120-float FFT scratch; windows 1..7 borrow the consumed scratch_[0..119]. */
        constexpr size_t kShortSpan = 9 * kAacShortLength; /* 1080 floats */
        static_assert(kAacFrameLength + kShortSpan <= kScratchFloats,
                      "short-window accumulator outgrew scratch");
        float* const acc = scratch_ + kAacFrameLength;
        std::memset(acc, 0, 2 * kAacShortLength * sizeof(float));

        for (size_t w = 0; w < 8; w++) {
            Cplx* const z = reinterpret_cast<Cplx*>(&scratch_[w * kAacShortLength]);
            Cplx* const tmp = (w == 0)
                                  ? reinterpret_cast<Cplx*>(acc + 2 * kAacShortLength)
                                  : reinterpret_cast<Cplx*>(scratch_);
            imdct_core(z, kAacShortLength, tmp, true);
            if (w == 0)
                std::memset(acc + 2 * kAacShortLength, 0, (kShortSpan - 2 * kAacShortLength) * sizeof(float));

            const uint8_t r_shape = (w == 0) ? prev_shape : cur_shape;
            const size_t base = w * kAacShortLength;
#ifdef PRALINE
            Rise r(r_shape, true, false);
            for (size_t i = 0; i < kAacShortLength; i++)
                acc[base + i] += imdct_first_half(z, kAacShortLength, i) * r.next() * norm_short;
            Rise f(cur_shape, true, false);
            for (size_t i = kAacShortLength; i-- > 0;)
                acc[base + kAacShortLength + i] += imdct_second_half(z, kAacShortLength, i) * f.next() * norm_short;
#else
            for (size_t i = 0; i < kAacShortLength; i++) {
                acc[base + i] += imdct_first_half(z, kAacShortLength, i) * window_val(r_shape, true, i) * norm_short;
                acc[base + kAacShortLength + i] +=
                    imdct_second_half(z, kAacShortLength, i) * window_val(cur_shape, true, kAacShortLength - 1 - i) * norm_short;
            }
#endif
        }

        for (size_t i = 0; i < flat; i++)
            pcm[i] = float_to_pcm16(float(overlap_[i]) * ov_scale);
        for (size_t i = flat; i < half; i++)
            pcm[i] = float_to_pcm16(float(overlap_[i]) * ov_scale + acc[i - flat]);

        const size_t ov_count = kShortSpan - (half - flat);
        store_overlap(acc + (half - flat), ov_count);
    }

    prev_window_shape_ = ics.window_shape;
}

/* ics_info is read here unless a CPE's common window supplied it. */
bool AacLcDecoder::decode_channel_stream(BitReader& br, Ics& ics, bool read_info, float* spec) {
    const uint8_t global_gain = uint8_t(br.read(8));
    if (read_info && !decode_ics_info(br, ics))
        return false;
    if (!decode_section_data(br, ics))
        return false;
    if (!decode_scale_factors(br, ics, global_gain))
        return false;
#ifdef PRALINE
    pulse_present_ = uint8_t(br.read(1));
    if (pulse_present_ && !decode_pulse_data(br, ics))
        return false;
    ics.tns_present = uint8_t(br.read(1));
    std::memset(ics.tns_n_filt, 0, sizeof(ics.tns_n_filt));
#else
    if (br.read(1) && !decode_pulse_data(br, ics))
        return false;
    ics.tns_present = uint8_t(br.read(1));
#endif
    if (ics.tns_present && !decode_tns_data(br, ics))
        return false;
    if (br.read(1) != 0) {  // gain_control_data_present
        DAB_AAC_SET_ERR(kErrGainControl);
        return false;
    }
    if (!decode_spectral_data(br, ics, spec))
        return false;
#ifdef PRALINE
    apply_pulses(ics, spec);
#endif
    return true;
}

size_t AacLcDecoder::decode(const uint8_t* au, size_t length, int16_t* pcm, bool* ok) {
    if (ok != nullptr)
        *ok = false;
#ifdef PRALINE
    dse_bytes_ = 0;
    sbr_end_ = 0;
#endif
    DAB_AAC_SET_ERR(kErrNone);
    if (!configured_ || au == nullptr || length == 0 || pcm == nullptr)
        return 0;

    BitReader br{au, length, 0};
    Ics& ics = ics_;
    ics = Ics{};
    float* const spec = scratch_;
    bool got_channel = false;
#ifdef PRALINE
    bool mixed = false;
    /* Past a channel pair only the fill element carrying SBR is read; anything
     * else ends the walk with the pair's audio kept, as before. */
    bool after_pair = false;
#endif

    for (;;) {
        const uint8_t id = uint8_t(br.read(3));
        if (br.overrun()) {
            DAB_AAC_SET_ERR(kErrOverrun);
            return 0;
        }
        if (id == kIdEnd)
            break;
#ifdef PRALINE
        if (after_pair && id != kIdFil)
            break;
#endif

        if (id == kIdSce) {
            if (got_channel) {
                DAB_AAC_SET_ERR(kErrElement);
                return 0;
            }
            br.skip(4);  // element_instance_tag
#ifdef PRALINE
            sbr_cpe_ = false;
#endif
            if (!decode_channel_stream(br, ics, true, spec))
                return 0;
            got_channel = true;
            continue;
        }

        if (id == kIdCpe) {
            /* Mixed to (L+R)/2. Without a common window (no M/S, rare) the
             * first channel plays, as it does if the second does not parse. */
            if (got_channel) {
                DAB_AAC_SET_ERR(kErrElement);
                return 0;
            }
            br.skip(4);  // element_instance_tag
#ifdef PRALINE
            sbr_cpe_ = true;
#endif
            const bool common_window = br.read(1) != 0;
            uint8_t ms_mask_present = 0;
            BitReader ms = br;
            if (common_window) {
                if (!decode_ics_info(br, ics))
                    return 0;
                ms_mask_present = uint8_t(br.read(2));
                if (ms_mask_present == 3) {
                    DAB_AAC_SET_ERR(kErrElement);
                    return 0;
                }
                ms = br;
                if (ms_mask_present == 1)
                    br.bit += size_t(ics.num_window_groups) * ics.max_sfb;
            }
            if (!decode_channel_stream(br, ics, !common_window, spec))
                return 0;
            got_channel = true;
            if (common_window) {
                /* In scratch_: left spectrum [0..959], right spectrum
                 * [960..1919], right Ics in the 512 B tail [1920..2047]. */
                static_assert(sizeof(Ics) <= (kScratchFloats - 2 * kAacFrameLength) * sizeof(float),
                              "Ics outgrew scratch tail");
                float* const rs = scratch_ + kAacFrameLength;
                Ics& r = *new (scratch_ + 2 * kAacFrameLength) Ics(ics);
                if (decode_channel_stream(br, r, false, rs)) {
                    mix_pair(r, spec, rs, ms, ms_mask_present);
#ifdef PRALINE
                    mixed = true;
                    after_pair = true;
                    continue;
#endif
                } else {
                    DAB_AAC_SET_ERR(kErrNone);
                }
            }
            break;
        }

        if (id == kIdFil) {
            uint32_t count = br.read(4);
            if (count == 15)
                count += br.read(8) - 1;
#ifdef PRALINE
            /* The first SBR payload (extension type 13, or 14 with CRC). */
            if (count > 0 && sbr_end_ == 0) {
                BitReader peek = br;
                const uint32_t type = peek.read(4);
                if (type == 13 || type == 14) {
                    sbr_bit_ = br.bit + 4;
                    sbr_end_ = br.bit + size_t(count) * 8;
                    sbr_crc_ = type == 14;
                }
            }
#endif
            br.bit += size_t(count) * 8;
            if (br.overrun()) {
#ifdef PRALINE
                if (after_pair) {
                    sbr_end_ = 0;
                    break;
                }
#endif
                DAB_AAC_SET_ERR(kErrOverrun);
                return 0;
            }
            continue;
        }

        if (id == kIdDse) {
            br.skip(4);  // element_instance_tag
            const uint32_t align = br.read(1);
            uint32_t count = br.read(8);
            if (count == 255)
                count += br.read(8);
            if (align)
                br.bit = (br.bit + 7) & ~size_t(7);
#ifdef PRALINE
            dse_bit_ = br.bit;
            dse_bytes_ = static_cast<uint16_t>(count);
#endif
            br.bit += size_t(count) * 8;
            if (br.overrun()) {
                error_ = kErrOverrun;
                return 0;
            }
            continue;
        }

        /* CCE, LFE and PCE do not occur in DAB+; skipping one blind would
         * desynchronise the rest of the unit. */
        error_ = kErrElement;
        return 0;
    }

    if (!got_channel) {
        error_ = kErrElement;
        return 0;
    }

    last_window_sequence_ = ics.window_sequence;
    last_window_shape_ = ics.window_shape;
    last_had_tns_ = ics.tns_present != 0;

#ifdef PRALINE
    if (!mixed)
        apply_tns(ics, spec);
#endif
    filterbank(ics, pcm);

    if (ok != nullptr)
        *ok = true;
    if (!primed_) {
        primed_ = true;
        return 0;
    }
    return kAacFrameLength;
}

} /* namespace dab */
