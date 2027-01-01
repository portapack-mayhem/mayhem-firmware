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

/* The packed path is what the device runs; DAB_FFT_SIMD_PORTABLE builds it
 * from dab_simd.hpp's plain-C twins so a host can check it. */
#if defined(__ARM_FEATURE_SIMD32) || defined(DAB_FFT_SIMD_PORTABLE)
#define DAB_FFT_PACKED 1
#endif
#if defined(DAB_FFT_SIMD_PORTABLE)
#define DAB_SIMD_PORTABLE 1
#endif

/* The demapper's packed path is what the device runs; DAB_DEMAP_SIMD_PORTABLE
 * builds it from dab_simd.hpp's plain-C twins so a host can check it. */
#if defined(__ARM_FEATURE_SIMD32) || defined(DAB_DEMAP_SIMD_PORTABLE)
#define DAB_DEMAP_PACKED 1
#endif
#if defined(DAB_DEMAP_SIMD_PORTABLE)
#define DAB_SIMD_PORTABLE 1
#endif

#include "dab_ofdm.hpp"
#include "dab_simd.hpp"
#include "dab_fft_twiddles.hpp"
#include "sine_table_int8.hpp"
#include <cmath>

namespace dab {

/* ---- FFT ---- */

/* Radix-4 transform (out_shift = 4): one twiddle-free radix-2 pass and five
 * radix-4 passes, 6 trips through the array instead of radix-2's 11 and 7680
 * complex multiplies instead of 11264. */

namespace {

constexpr size_t kStages = 11;
static_assert(1u << kStages == kFftSize, "stage count must match the transform size");

/* Load-bearing: with plain inline, -Os leaves cmul() a call (3 bl/butterfly). */
#define DAB_FFT_INLINE inline __attribute__((always_inline))

/* Q15 cos(2*pi*idx/2048) for idx in [0..512], branchless via trailing sentinel. */
DAB_FFT_INLINE int16_t fft_cos_q15(size_t idx) {
#ifdef PRALINE
    const size_t k = idx >> 2;
    const int32_t r = static_cast<int32_t>(idx & 3u);
    const int32_t a = kFftCos[k];
    const int32_t b = kFftCos[k + 1];
    return static_cast<int16_t>(a + (((b - a) * r + 2) >> 2));
#else
    const size_t k = idx >> 3;
    const int32_t r = static_cast<int32_t>(idx & 7u);
    const int32_t a = kFftCos[k];
    const int32_t b = kFftCos[k + 1];
    return static_cast<int16_t>(a + (((b - a) * r + 4) >> 3));
#endif
}

#if defined(DAB_FFT_PACKED)
DAB_FFT_INLINE uint32_t fft_load(const FftComplex* p) {
    uint32_t v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}

DAB_FFT_INLINE void fft_store(FftComplex* p, uint32_t v) {
    __builtin_memcpy(static_cast<void*>(p), &v, sizeof(v));
}

/* (x*w) >> 15, truncating on the pack: SMUSD, SMUADX, ASR, and PKHBT's own
 * shifter for the imaginary half. */
DAB_FFT_INLINE uint32_t cmul(uint32_t x, uint32_t w) {
    const int32_t tr = dsp_smusd(x, w) >> 15;
    return dsp_pack_lsl1(static_cast<uint32_t>(tr),
                         static_cast<uint32_t>(dsp_smuadx(x, w)));
}

/* Quadrant-0 W^idx = exp(-j*2*pi*idx/2048) for idx in [0..512] packed as (im<<16)|re.
 * radix4_pass only ever has i1 < 512, so w1 uses this branchless lookup and
 * w2 = w1^2, w3 = w1*w2 take 4 instructions each (zero bl calls in FFT). */
DAB_FFT_INLINE uint32_t twiddle_q0(size_t idx) {
    const int16_t re = fft_cos_q15(idx);
    const int16_t im = static_cast<int16_t>(-fft_cos_q15(kFftSize / 4 - idx));
    return static_cast<uint32_t>(static_cast<uint16_t>(re)) |
           (static_cast<uint32_t>(static_cast<uint16_t>(im)) << 16);
}

#ifdef PRALINE
/* W^idx = exp(-j*2*pi*idx/2048) packed as (im<<16)|re from kFftCos[130]. */
static uint32_t twiddle_value(size_t idx) {
    const size_t q = idx & (kFftSize / 4 - 1);
    const int16_t c = fft_cos_q15(q);
    const int16_t s = static_cast<int16_t>(-fft_cos_q15(kFftSize / 4 - q));
    int16_t re, im;
    switch ((idx >> (kStages - 2)) & 3u) {
        case 1:
            re = s;
            im = static_cast<int16_t>(-c);
            break;
        case 2:
            re = static_cast<int16_t>(-c);
            im = static_cast<int16_t>(-s);
            break;
        case 3:
            re = static_cast<int16_t>(-s);
            im = c;
            break;
        default:
            re = c;
            im = s;
            break;
    }
    return static_cast<uint32_t>(static_cast<uint16_t>(re)) |
           (static_cast<uint32_t>(static_cast<uint16_t>(im)) << 16);
}

/* Precomputed W^idx, packed. The radix-4 passes ask for ~1000 twiddles a
 * transform; computing them on the fly (two interpolations and a quadrant
 * branch each) is about a third of the FFT. The table trades 8 KB of RAM,
 * built once, for a single load. Pro only; the HackRF One keeps the on-the-fly
 * path (no room, and it caps at two-symbol subchannels anyway). */
alignas(4) static uint32_t g_twiddle[kFftSize];
static bool g_twiddle_ready = false;
static void ensure_twiddle_table() {
    if (g_twiddle_ready)
        return;
    for (size_t i = 0; i < kFftSize; i++)
        g_twiddle[i] = twiddle_value(i);
    g_twiddle_ready = true;
}

DAB_FFT_INLINE uint32_t twiddle(size_t idx) {
    return g_twiddle[idx & (kFftSize - 1)];
}
#endif
#else
/* W^idx = exp(-j*2*pi*idx/2048) from quarter-wave kFftCos[130]. */
DAB_FFT_INLINE FftComplex twiddle(size_t idx) {
    const size_t q = idx & (kFftSize / 4 - 1);
    const int16_t c = fft_cos_q15(q);
    const int16_t s = static_cast<int16_t>(-fft_cos_q15(kFftSize / 4 - q));
    switch ((idx / (kFftSize / 4)) & 3) {
        case 1:
            return FftComplex{s, static_cast<int16_t>(-c)};
        case 2:
            return FftComplex{static_cast<int16_t>(-c), static_cast<int16_t>(-s)};
        case 3:
            return FftComplex{static_cast<int16_t>(-s), c};
        default:
            return FftComplex{c, s};
    }
}
#endif

/* DIT stages s and s+1, kM == 1 << s. A group is j, j+m, j+2m, j+3m of a 4m
 * block; j+2m takes W^k, j+m W^2k, j+3m W^3k. kHalve halves the first sub-stage,
 * where 3, 5, 7 and 9 land. noinline for its own register frame; kM a constant
 * because as an argument GCC spills the strides. */
template <size_t kM, bool kHalve>
__attribute__((noinline)) void radix4_pass(FftComplex* data) {
    constexpr size_t kGroup = 4 * kM;
    constexpr size_t kStep = kFftSize / kGroup;

    for (size_t j = 0; j < kM; j++) {
        const size_t i1 = j * kStep;

#if defined(DAB_FFT_PACKED)
#ifdef PRALINE
        const uint32_t w1 = twiddle(i1);
        const uint32_t w2 = twiddle(2 * i1);
        const uint32_t w3 = twiddle(3 * i1);
#else
        /* kM == 2 only ever evaluates j = 0 (W^0) and j = 1 (W^256, W^512, W^768). */
        static constexpr uint32_t kW2[2][3] = {
            {0x00007FFFu, 0x00007FFFu, 0x00007FFFu},
            {0xA57E5A82u, 0x80010000u, 0xA57EA57Eu},
        };
        const uint32_t w1 = (kM == 2) ? kW2[j][0] : twiddle_q0(i1);
        const uint32_t w2 = (kM == 2) ? kW2[j][1] : cmul(w1, w1);
        const uint32_t w3 = (kM == 2) ? kW2[j][2] : cmul(w1, w2);
#endif

        FftComplex* p = data + j;
        size_t n = kStep;
        do {
            const uint32_t a = fft_load(p);
            const uint32_t tc = cmul(fft_load(p + kM), w2);
            const uint32_t tb = cmul(fft_load(p + 2 * kM), w1);
            const uint32_t td = cmul(fft_load(p + 3 * kM), w3);

            const uint32_t s0 = kHalve ? dsp_shadd16(a, tc) : dsp_qadd16(a, tc);
            const uint32_t s1 = kHalve ? dsp_shsub16(a, tc) : dsp_qsub16(a, tc);
            const uint32_t s2 = kHalve ? dsp_shadd16(tb, td) : dsp_qadd16(tb, td);
            const uint32_t s3 = kHalve ? dsp_shsub16(tb, td) : dsp_qsub16(tb, td);

            fft_store(p, dsp_qadd16(s0, s2));
            fft_store(p + kM, dsp_qsax(s1, s3));
            fft_store(p + 2 * kM, dsp_qsub16(s0, s2));
            fft_store(p + 3 * kM, dsp_qasx(s1, s3));

            p += kGroup;
        } while (--n);
#else
        const FftComplex w1 = twiddle(i1);
        const FftComplex w2 = twiddle(2 * i1);
        const FftComplex w3 = twiddle(3 * i1);

        FftComplex* p = data + j;
        size_t n = kStep;
        do {
            FftComplex* const p0 = p;
            FftComplex* const p1 = p + kM;
            FftComplex* const p2 = p + 2 * kM;
            FftComplex* const p3 = p + 3 * kM;

            const int32_t ar = p0->re;
            const int32_t ai = p0->im;

            const int32_t tcr = (int32_t(p1->re) * w2.re - int32_t(p1->im) * w2.im) >> 15;
            const int32_t tci = (int32_t(p1->re) * w2.im + int32_t(p1->im) * w2.re) >> 15;
            const int32_t tbr = (int32_t(p2->re) * w1.re - int32_t(p2->im) * w1.im) >> 15;
            const int32_t tbi = (int32_t(p2->re) * w1.im + int32_t(p2->im) * w1.re) >> 15;
            const int32_t tdr = (int32_t(p3->re) * w3.re - int32_t(p3->im) * w3.im) >> 15;
            const int32_t tdi = (int32_t(p3->re) * w3.im + int32_t(p3->im) * w3.re) >> 15;

            const int32_t s0r = kHalve ? (ar + tcr) >> 1 : ar + tcr;
            const int32_t s0i = kHalve ? (ai + tci) >> 1 : ai + tci;
            const int32_t s1r = kHalve ? (ar - tcr) >> 1 : ar - tcr;
            const int32_t s1i = kHalve ? (ai - tci) >> 1 : ai - tci;
            const int32_t s2r = kHalve ? (tbr + tdr) >> 1 : tbr + tdr;
            const int32_t s2i = kHalve ? (tbi + tdi) >> 1 : tbi + tdi;
            const int32_t s3r = kHalve ? (tbr - tdr) >> 1 : tbr - tdr;
            const int32_t s3i = kHalve ? (tbi - tdi) >> 1 : tbi - tdi;

            p0->re = saturate16(s0r + s2r);
            p0->im = saturate16(s0i + s2i);
            p1->re = saturate16(s1r + s3i);
            p1->im = saturate16(s1i - s3r);
            p2->re = saturate16(s0r - s2r);
            p2->im = saturate16(s0i - s2i);
            p3->re = saturate16(s1r - s3i);
            p3->im = saturate16(s1i + s3r);

            p += kGroup;
        } while (--n);
#endif
    }
}
#ifndef PRALINE
/* Halving DIT radix-4 pass (stages 3..10, m = 8, 32, 128, 512) shared across
 * passes to stay compact on HackRF One. Walks a single pointer by +/-m so the
 * inner butterfly loop holds all live values in registers with zero spills. */
__attribute__((noinline)) void radix4_pass_halve(FftComplex* data, size_t m) {
    const size_t group = 4 * m;
    const size_t step = kFftSize / group;

    for (size_t j = 0; j < m; j++) {
        const size_t i1 = j * step;

#if defined(DAB_FFT_PACKED)
        const uint32_t w1 = twiddle_q0(i1);
        const uint32_t w2 = cmul(w1, w1);
        const uint32_t w3 = cmul(w1, w2);

        FftComplex* p = data + j;
        FftComplex* const end = p + kFftSize;
        do {
            FftComplex* q = p;
            const uint32_t a = fft_load(q);
            q += m;
            const uint32_t tc = cmul(fft_load(q), w2);
            q += m;
            const uint32_t tb = cmul(fft_load(q), w1);
            q += m;
            const uint32_t td = cmul(fft_load(q), w3);

            const uint32_t s0 = dsp_shadd16(a, tc);
            const uint32_t s1 = dsp_shsub16(a, tc);
            const uint32_t s2 = dsp_shadd16(tb, td);
            const uint32_t s3 = dsp_shsub16(tb, td);

            fft_store(q, dsp_qasx(s1, s3));
            q -= m;
            fft_store(q, dsp_qsub16(s0, s2));
            q -= m;
            fft_store(q, dsp_qsax(s1, s3));
            fft_store(p, dsp_qadd16(s0, s2));

            p += group;
        } while (p != end);
#else
        const FftComplex w1 = twiddle(i1);
        const FftComplex w2 = twiddle(2 * i1);
        const FftComplex w3 = twiddle(3 * i1);

        FftComplex* p = data + j;
        size_t n = step;
        do {
            FftComplex* const p0 = p;
            FftComplex* const p1 = p + m;
            FftComplex* const p2 = p + 2 * m;
            FftComplex* const p3 = p + 3 * m;

            const int32_t ar = p0->re;
            const int32_t ai = p0->im;

            const int32_t tcr = (int32_t(p1->re) * w2.re - int32_t(p1->im) * w2.im) >> 15;
            const int32_t tci = (int32_t(p1->re) * w2.im + int32_t(p1->im) * w2.re) >> 15;
            const int32_t tbr = (int32_t(p2->re) * w1.re - int32_t(p2->im) * w1.im) >> 15;
            const int32_t tbi = (int32_t(p2->re) * w1.im + int32_t(p2->im) * w1.re) >> 15;
            const int32_t tdr = (int32_t(p3->re) * w3.re - int32_t(p3->im) * w3.im) >> 15;
            const int32_t tdi = (int32_t(p3->re) * w3.im + int32_t(p3->im) * w3.re) >> 15;

            const int32_t s0r = (ar + tcr) >> 1;
            const int32_t s0i = (ai + tci) >> 1;
            const int32_t s1r = (ar - tcr) >> 1;
            const int32_t s1i = (ai - tci) >> 1;
            const int32_t s2r = (tbr + tdr) >> 1;
            const int32_t s2i = (tbi + tdi) >> 1;
            const int32_t s3r = (tbr - tdr) >> 1;
            const int32_t s3i = (tbi - tdi) >> 1;

            p0->re = saturate16(s0r + s2r);
            p0->im = saturate16(s0i + s2i);
            p1->re = saturate16(s1r + s3i);
            p1->im = saturate16(s1i - s3r);
            p2->re = saturate16(s0r - s2r);
            p2->im = saturate16(s0i - s2i);
            p3->re = saturate16(s1r - s3i);
            p3->im = saturate16(s1i + s3r);

            p += group;
        } while (--n);
#endif
    }
}
#endif

}  // namespace

size_t fft_bit_reverse_index(size_t index) {
    return reverse_bits32(static_cast<uint32_t>(index)) >> (32 - kStages);
}

/* Permutation, radix-2 stage or one radix-4 pass: consistent between steps. */
static void fft2048_step(FftComplex* data, uint8_t step) {
    switch (step) {
        case 0:
            for (size_t i = 1; i < kFftSize - 1; i++) {
                const size_t j = reverse_bits32(static_cast<uint32_t>(i)) >> (32 - kStages);
                if (i < j) {
#if defined(DAB_FFT_PACKED)
                    const uint32_t t = fft_load(data + i);
                    fft_store(data + i, fft_load(data + j));
                    fft_store(data + j, t);
#else
                    const FftComplex t = data[i];
                    data[i] = data[j];
                    data[j] = t;
#endif
                }
            }
            break;
        case 1:
            /* The unpaired stage goes first, where every twiddle is W^0. */
            for (size_t i = 0; i < kFftSize; i += 2) {
#if defined(DAB_FFT_PACKED)
                const uint32_t a = fft_load(data + i);
                const uint32_t b = fft_load(data + i + 1);
                fft_store(data + i, dsp_qadd16(a, b));
                fft_store(data + i + 1, dsp_qsub16(a, b));
#else
                const int32_t ar = data[i].re, ai = data[i].im;
                const int32_t br = data[i + 1].re, bi = data[i + 1].im;
                data[i].re = saturate16(ar + br);
                data[i].im = saturate16(ai + bi);
                data[i + 1].re = saturate16(ar - br);
                data[i + 1].im = saturate16(ai - bi);
#endif
            }
            break;
        case 2:
            radix4_pass<2, false>(data);
            break; /* stages 1, 2                */
#ifdef PRALINE
        case 3:
            radix4_pass<8, true>(data);
            break; /* stages 3, 4 -- halve at 3  */
        case 4:
            radix4_pass<32, true>(data);
            break; /* stages 5, 6 -- halve at 5  */
        case 5:
            radix4_pass<128, true>(data);
            break; /* stages 7, 8 -- halve at 7  */
        case 6:
            radix4_pass<512, true>(data);
            break; /* stages 9, 10 -- halve at 9 */
#else
        case 3:
        case 4:
        case 5:
        case 6:
            radix4_pass_halve(data, size_t(8) << (2 * (step - 3)));
            break;
#endif
        default:
            break;
    }
}

void fft2048_begin(FftProgress& progress, FftComplex* data) {
#if defined(DAB_FFT_PACKED) && defined(PRALINE)
    ensure_twiddle_table();
#endif
    progress.data = data;
    progress.step = (data == nullptr) ? kFftSteps : 0;
}

bool fft2048_advance(FftProgress& progress, uint8_t budget) {
    while (progress.step < kFftSteps && budget > 0) {
        fft2048_step(progress.data, progress.step);
        ++progress.step;
        --budget;
    }
    if (progress.step >= kFftSteps)
        progress.shift = 4;
    return progress.step >= kFftSteps;
}

/* Steps from `first` on; the twiddle table (Pro) is built once. */
static void fft2048_run(FftComplex* data, uint8_t first) {
#if defined(DAB_FFT_PACKED) && defined(PRALINE)
    ensure_twiddle_table();
#endif
    for (uint8_t step = first; step < kFftSteps; ++step)
        fft2048_step(data, step);
}

bool fft2048(FftComplex* data, uint8_t* out_shift) {
    if (data == nullptr)
        return false;

    /* The same steps fft2048_advance() takes, in one go. */
    fft2048_run(data, 0);

    if (out_shift != nullptr)
        *out_shift = 4;

    return true;
}

void fft2048_from_stage2(FftComplex* data) {
    fft2048_run(data, 2);
}

/* ---- Phase reference symbol ---- */

namespace {

/* EN 300 401 table 44, mode I: 48 blocks of 32 carriers,
 * phi_k = pi/2 * (h[i][k - k_min] + n). As printed, so a transcription error
 * can be caught by reading; k_max = k_min + 31 is not stored. */
struct PhaseRow {
    int16_t k_min;
    int8_t i;
    int8_t n;
};

constexpr PhaseRow kTable44[48] = {
    {-768, 0, 1},
    {-736, 1, 2},
    {-704, 2, 0},
    {-672, 3, 1},
    {-640, 0, 3},
    {-608, 1, 2},
    {-576, 2, 2},
    {-544, 3, 3},
    {-512, 0, 2},
    {-480, 1, 1},
    {-448, 2, 2},
    {-416, 3, 3},
    {-384, 0, 1},
    {-352, 1, 2},
    {-320, 2, 3},
    {-288, 3, 3},
    {-256, 0, 2},
    {-224, 1, 2},
    {-192, 2, 2},
    {-160, 3, 1},
    {-128, 0, 1},
    {-96, 1, 3},
    {-64, 2, 1},
    {-32, 3, 2},
    {1, 0, 3},
    {33, 3, 1},
    {65, 2, 1},
    {97, 1, 1},
    {129, 0, 2},
    {161, 3, 2},
    {193, 2, 1},
    {225, 1, 0},
    {257, 0, 2},
    {289, 3, 2},
    {321, 2, 3},
    {353, 1, 3},
    {385, 0, 0},
    {417, 3, 2},
    {449, 2, 1},
    {481, 1, 3},
    {513, 0, 3},
    {545, 3, 3},
    {577, 2, 3},
    {609, 1, 0},
    {641, 0, 3},
    {673, 3, 0},
    {705, 2, 1},
    {737, 1, 1},
};

/* EN 300 401 table 43, unfolded as printed. */
constexpr int8_t kH[4][32] = {
    {0, 2, 0, 0, 0, 0, 1, 1, 2, 0, 0, 0, 2, 2, 1, 1,
     0, 2, 0, 0, 0, 0, 1, 1, 2, 0, 0, 0, 2, 2, 1, 1},
    {0, 3, 2, 3, 0, 1, 3, 0, 2, 1, 2, 3, 2, 3, 3, 0,
     0, 3, 2, 3, 0, 1, 3, 0, 2, 1, 2, 3, 2, 3, 3, 0},
    {0, 0, 0, 2, 0, 2, 1, 3, 2, 2, 0, 2, 2, 0, 1, 3,
     0, 0, 0, 2, 0, 2, 1, 3, 2, 2, 0, 2, 2, 0, 1, 3},
    {0, 1, 2, 1, 0, 3, 3, 2, 2, 3, 2, 1, 2, 1, 3, 2,
     0, 1, 2, 1, 0, 3, 3, 2, 2, 3, 2, 1, 2, 1, 3, 2},
};

constexpr size_t kRows = 48;
constexpr size_t kBlockCarriers = 32;
constexpr size_t kPackedBytes = kCarriers / 4;

/* The bins the standard leaves empty: DC, and everything above the top
 * carrier up to the bottom one, which wraps to the negative half. */
constexpr size_t kFirstEmptyBin = kCarriers / 2 + 1;
constexpr size_t kLastEmptyBin = kFftSize - kCarriers / 2 - 1;

/* Compact PRS phase tables (EN 300 401 tables 43 & 44): row r = pos >> 5 holds
 * (i << 2) | n in 48 bytes, and kH[i][0..15] (periodic mod 16) packs into four
 * uint32_t words (16 bytes), saving 320 B over the 384-byte unpacked table. */
constexpr uint8_t kPrsRows[kRows] = {
    (0 << 2) | 1,
    (1 << 2) | 2,
    (2 << 2) | 0,
    (3 << 2) | 1,
    (0 << 2) | 3,
    (1 << 2) | 2,
    (2 << 2) | 2,
    (3 << 2) | 3,
    (0 << 2) | 2,
    (1 << 2) | 1,
    (2 << 2) | 2,
    (3 << 2) | 3,
    (0 << 2) | 1,
    (1 << 2) | 2,
    (2 << 2) | 3,
    (3 << 2) | 3,
    (0 << 2) | 2,
    (1 << 2) | 2,
    (2 << 2) | 2,
    (3 << 2) | 1,
    (0 << 2) | 1,
    (1 << 2) | 3,
    (2 << 2) | 1,
    (3 << 2) | 2,
    (0 << 2) | 3,
    (3 << 2) | 1,
    (2 << 2) | 1,
    (1 << 2) | 1,
    (0 << 2) | 2,
    (3 << 2) | 2,
    (2 << 2) | 1,
    (1 << 2) | 0,
    (0 << 2) | 2,
    (3 << 2) | 2,
    (2 << 2) | 3,
    (1 << 2) | 3,
    (0 << 2) | 0,
    (3 << 2) | 2,
    (2 << 2) | 1,
    (1 << 2) | 3,
    (0 << 2) | 3,
    (3 << 2) | 3,
    (2 << 2) | 3,
    (1 << 2) | 0,
    (0 << 2) | 3,
    (3 << 2) | 0,
    (2 << 2) | 1,
    (1 << 2) | 1,
};

constexpr uint32_t pack_h_row(const int8_t row[32]) {
    uint32_t w = 0;
    for (size_t j = 0; j < 16; ++j)
        w |= static_cast<uint32_t>(row[j] & 3) << (2 * j);
    return w;
}

constexpr uint32_t kPrsH[4] = {
    pack_h_row(kH[0]),
    pack_h_row(kH[1]),
    pack_h_row(kH[2]),
    pack_h_row(kH[3]),
};

constexpr bool verify_prs_compact() {
    for (size_t r = 0; r < kRows; ++r) {
        const int expected_k = (r < 24) ? (-768 + 32 * static_cast<int>(r)) : (1 + 32 * static_cast<int>(r - 24));
        if (kTable44[r].k_min != expected_k)
            return false;
        if (kPrsRows[r] != static_cast<uint8_t>((kTable44[r].i << 2) | kTable44[r].n))
            return false;
    }
    for (size_t i = 0; i < 4; ++i)
        for (size_t j = 0; j < 16; ++j)
            if (kH[i][j] != kH[i][j + 16])
                return false;
    return true;
}

static_assert(verify_prs_compact(), "compact PRS table must match EN 300 401 tables 43 & 44");

inline uint8_t phase_at(size_t index) {
    const uint8_t rn = kPrsRows[index >> 5];
    const uint8_t h = static_cast<uint8_t>((kPrsH[rn >> 2] >> (2 * (index & 15u))) & 3u);
    return static_cast<uint8_t>((h + (rn & 3u)) & 3u);
}

}  // namespace

uint8_t prs_phase(size_t index) {
    return index < kCarriers ? phase_at(index) : 0;
}

uint8_t prs_phase_of_carrier(int16_t k) {
    if (k == 0 || k < -768 || k > 768)
        return 0xFF;
    return phase_at(carrier_position(k));
}

void prs_conjugate_multiply(FftComplex* bins, size_t bin_shift) {
    if (bins == nullptr)
        return;

    /* conj(exp(j*pi/2*n)) is 1, -j, -1, +j: a swap and a sign, no multiply. */
    for (size_t p = 0; p < kCarriers; ++p) {
        const int16_t k = prs_carrier_at(p);
        const size_t bin = (static_cast<size_t>(k + static_cast<int>(kFftSize)) + bin_shift) & (kFftSize - 1);
        FftComplex& c = bins[bin];
        const int16_t re = c.re;
        const int16_t im = c.im;
        switch (phase_at(p)) {
            case 0:
                break;
            case 1:
                c.re = im;
                c.im = static_cast<int16_t>(-static_cast<int>(re));
                break;
            case 2:
                c.re = static_cast<int16_t>(-static_cast<int>(re));
                c.im = static_cast<int16_t>(-static_cast<int>(im));
                break;
            default:
                c.re = static_cast<int16_t>(-static_cast<int>(im));
                c.im = re;
                break;
        }
    }

    /* Empty bins would add a flat pedestal to the impulse response's peak
     * search. */
    bins[bin_shift & (kFftSize - 1)] = FftComplex{0, 0};
    for (size_t b = kFirstEmptyBin; b <= kLastEmptyBin; ++b)
        bins[(b + bin_shift) & (kFftSize - 1)] = FftComplex{0, 0};
}

/* ---- Frequency interleaving ---- */

size_t build_frequency_map(int16_t* out, size_t n) {
    if (out == nullptr || n != kCarriers)
        return 0;

    size_t written = 0;
    uint32_t pi = 0;

    /* One full cycle of the affine map visits all 2048 residues exactly once. */
    for (size_t i = 0; i < 2048 && written < n; ++i) {
        pi = (13 * pi + 511) & 2047;
        if (pi >= 256 && pi <= 1792 && pi != 1024)
            out[written++] = static_cast<int16_t>(static_cast<int32_t>(pi) - 1024);
    }

    return written;
}

const int16_t* frequency_map_inverse() {
    static int16_t inverse[kCarriers];
    static bool built = false;
    if (!built) {
        const int16_t* forward = frequency_map();

        /* forward[k] is the carrier that logical index k reads. */
        static size_t perm_inv[kCarriers];
        for (size_t k = 0; k < kCarriers; ++k)
            perm_inv[carrier_position(forward[k])] = k;

        for (size_t k = 0; k < kCarriers; ++k)
            inverse[k] = carrier_at_position(perm_inv[k]);

        built = true;
    }
    return inverse;
}

const int16_t* frequency_map() {
    static int16_t map[kCarriers];
    static bool built = false;
    if (!built) {
        build_frequency_map(map, kCarriers);
        built = true;
    }
    return map;
}

/* ---- OFDM demodulation ---- */

namespace {

constexpr float kTwoPi = 6.283185307179586f;

/* p radians across one useful part is p / (2 pi * 1 ms) Hz. */
constexpr float kUsefulSymbolSeconds = static_cast<float>(kFftSize) / static_cast<float>(kSampleRate);

inline uint32_t sample_power(const Iq16& s) {
    const int32_t i = s.i;
    const int32_t q = s.q;
    return static_cast<uint32_t>(i * i + q * q);
}

/* max + min/2 (alpha-max-plus-beta-min, within ~4%). always_inline: -Os
 * otherwise emits a call per carrier. */
inline __attribute__((always_inline)) int32_t magnitude(int32_t i, int32_t q) {
    /* `m` is (ai - aq) when ai < aq, else 0: ai - m is the larger, aq + m the
     * smaller. */
    const int32_t si = i >> 31;
    const int32_t sq = q >> 31;
    const int32_t ai = (i ^ si) - si;
    const int32_t aq = (q ^ sq) - sq;
    const int32_t d = ai - aq;
    const int32_t m = d & (d >> 31);
    const int32_t hi = ai - m;
    const int32_t lo = aq + m;
    return hi + (lo >> 1);
}

#if defined(DAB_DEMAP_PACKED)
/* (q:i) halfword pair for SIMD32. Iq16 is 2-byte aligned: memcpy compiles to
 * one unaligned LDR on ARMv7-M. */
inline uint32_t iq_word(const Iq16* p) {
    uint32_t w;
    __builtin_memcpy(&w, p, sizeof(w));
    return w;
}
inline int32_t lane_lo(uint32_t w) {
    return static_cast<int16_t>(w & 0xFFFFu);
}
inline int32_t lane_hi(uint32_t w) {
    return static_cast<int16_t>(w >> 16);
}
#endif

inline int32_t sat8(int32_t v) {
#if defined(__ARM_ARCH_7EM__) || defined(__ARM_FEATURE_SAT)
    int32_t r;
    __asm("ssat %0, #8, %1" : "=r"(r) : "r"(v));
    return r;
#else
    if (v > 127)
        return 127;
    if (v < -128)
        return -128;
    return v;
#endif
}

/* clamp(-v, -127, +127), since +128 is not an int8; exact for every int32
 * (v <= -128 -> -128 -> +128 -> +127). */
inline int32_t clamp127_neg(int32_t v) {
    return sat8(-sat8(v));
}

}  // namespace

bool find_null_symbol(const Iq16* samples,
                      size_t count,
                      size_t& null_offset,
                      uint32_t& confidence_ratio) {
    if (samples == nullptr || count < kNullSamples)
        return false;

    const size_t window = kNullSamples;
    const size_t positions = count - window + 1;

    uint64_t running = 0;
    for (size_t i = 0; i < window; ++i)
        running += sample_power(samples[i]);

    uint64_t best = running;
    size_t best_index = 0;
    uint64_t total = running;
    size_t windows_counted = 1;

    for (size_t start = 1; start < positions; ++start) {
        running -= sample_power(samples[start - 1]);
        running += sample_power(samples[start + window - 1]);

        if (running < best) {
            best = running;
            best_index = start;
        }

        total += running;
        ++windows_counted;
    }

    null_offset = best_index;

    const uint64_t mean = total / windows_counted;
    if (best == 0) {
        confidence_ratio = mean > 0 ? 1000 : 0;
    } else {
        confidence_ratio = static_cast<uint32_t>((mean * 100) / best);
    }

    return confidence_ratio >= 150;
}

namespace {

/* Minimax atan2f (< 0.0006 rad = < 0.1 Hz error): avoids pulling 824 B of
 * libm atan2f/atanf into the tight M4 code bank. */
float fast_atan2f(float y, float x) {
    constexpr float kPi = 3.14159265f;
    constexpr float kHalfPi = 1.57079633f;
    const float ax = x < 0.0f ? -x : x;
    const float ay = y < 0.0f ? -y : y;
    const bool swap = ay > ax;
    const float r = swap ? (ax / ay) : (ay / ax);
    const float r2 = r * r;
    float a = r * (0.995354f + r2 * (-0.288679f + r2 * 0.079331f));
    if (swap) a = kHalfPi - a;
    if (x < 0.0f) a = kPi - a;
    return y < 0.0f ? -a : a;
}

template <typename Sample>
float estimate_frequency_offset_t(const Sample* symbol, uint16_t* guard_quality) {
    if (guard_quality != nullptr)
        *guard_quality = 0;
    if (symbol == nullptr)
        return 0.0f;

    float real_sum = 0.0f;
    float imag_sum = 0.0f;

    float energy_sum = 0.0f;

    for (size_t n = 0; n < kGuardSamples; ++n) {
        const Sample& a = symbol[n];
        const Sample& b = symbol[n + kFftSize];

        /* b * conj(a) */
        real_sum += static_cast<float>(b.i) * a.i + static_cast<float>(b.q) * a.q;
        imag_sum += static_cast<float>(b.q) * a.i - static_cast<float>(b.i) * a.q;

        /* Identical blocks correlate to their energy: a guard in place gives 1. */
        energy_sum += 0.5f * (static_cast<float>(a.i) * a.i + static_cast<float>(a.q) * a.q +
                              static_cast<float>(b.i) * b.i + static_cast<float>(b.q) * b.q);
    }

    if (guard_quality != nullptr && energy_sum > 0.0f) {
        const float ratio = __builtin_sqrtf(real_sum * real_sum + imag_sum * imag_sum) / energy_sum;
        const uint32_t scaled = static_cast<uint32_t>(ratio * 1000.0f);
        *guard_quality = static_cast<uint16_t>(scaled > 0xFFFF ? 0xFFFF : scaled);
    }

    if (real_sum == 0.0f && imag_sum == 0.0f)
        return 0.0f;

    const float phase = fast_atan2f(imag_sum, real_sum);
    return phase / (kTwoPi * kUsefulSymbolSeconds);
}

template <typename Sample>
void accumulate_frequency_offset_t(const Sample* symbol, int32_t* real_acc, int32_t* imag_acc) {
    if (symbol == nullptr || real_acc == nullptr || imag_acc == nullptr)
        return;

    int32_t re = 0;
    int32_t im = 0;
    for (size_t n = 0; n < kGuardSamples; ++n) {
        const Sample& a = symbol[n];
        const Sample& b = symbol[n + kFftSize];
        /* b * conj(a) */
        re += static_cast<int32_t>(b.i) * a.i + static_cast<int32_t>(b.q) * a.q;
        im += static_cast<int32_t>(b.q) * a.i - static_cast<int32_t>(b.i) * a.q;
    }

    /* Full-scale int8 gives at most 504 * 2 * 127 * 127 = 16.3M per symbol;
     * >> 6 leaves 254k, so 76 symbols cannot overflow. */
    *real_acc += re >> 6;
    *imag_acc += im >> 6;
}

}  // namespace

float estimate_frequency_offset(const Iq16* symbol, uint16_t* guard_quality) {
    return estimate_frequency_offset_t(symbol, guard_quality);
}

float estimate_frequency_offset(const Iq8* symbol, uint16_t* guard_quality) {
    return estimate_frequency_offset_t(symbol, guard_quality);
}

void accumulate_frequency_offset(const Iq16* symbol, int32_t* real_acc, int32_t* imag_acc) {
    accumulate_frequency_offset_t(symbol, real_acc, imag_acc);
}

void accumulate_frequency_offset(const Iq8* symbol, int32_t* real_acc, int32_t* imag_acc) {
    accumulate_frequency_offset_t(symbol, real_acc, imag_acc);
}

float frequency_offset_from_sum(int32_t real_sum, int32_t imag_sum) {
    if (real_sum == 0 && imag_sum == 0)
        return 0.0f;
    const float phase = fast_atan2f(static_cast<float>(imag_sum), static_cast<float>(real_sum));
    return phase / (kTwoPi * kUsefulSymbolSeconds);
}

void correct_frequency_offset(Iq16* samples, size_t count, float offset_hz) {
    if (samples == nullptr || offset_hz == 0.0f)
        return;

    const float step = -kTwoPi * offset_hz / static_cast<float>(kSampleRate);
    float phase = 0.0f;

    for (size_t n = 0; n < count; ++n) {
        const float c = std::cos(phase);
        const float s = std::sin(phase);

        const float i = static_cast<float>(samples[n].i);
        const float q = static_cast<float>(samples[n].q);

        samples[n].i = static_cast<int16_t>(i * c - q * s);
        samples[n].q = static_cast<int16_t>(i * s + q * c);

        phase += step;
        if (phase > kTwoPi)
            phase -= kTwoPi;
        else if (phase < -kTwoPi)
            phase += kTwoPi;
    }
}

void FrequencyCorrector::reset() {
    phase_ = 0;
    phase_increment_ = 0;
}

void FrequencyCorrector::set_offset(float offset_hz) {
    const float turns_per_sample = -offset_hz / static_cast<float>(kSampleRate);
    phase_increment_ = static_cast<int32_t>(turns_per_sample * 4294967296.0f);
    phase_ = 0;
}

namespace {
DAB_FFT_INLINE int32_t sine_i8(uint8_t index) {
    return sine_table_i8[index];
}

#if defined(__ARM_FEATURE_SIMD32)
/* cos low, sin high for SMUSD/SMUADX. */
DAB_FFT_INLINE uint32_t pack_twiddle_i8(uint8_t index) {
    const uint32_t c = static_cast<uint16_t>(static_cast<int16_t>(sine_i8(static_cast<uint8_t>(index + 64))));
    const uint32_t s = static_cast<uint16_t>(static_cast<int16_t>(sine_i8(index)));
    return c | (s << 16);
}
#endif

#if defined(__ARM_FEATURE_SIMD32) || defined(DAB_SIMD_PORTABLE)
/* Load a 2-byte Iq8 pair and sign-extend both bytes to 16-bit SIMD lanes
 * (low=i, high=q) via one halfword load + SXTB16. */
DAB_FFT_INLINE uint32_t load_iq8_packed(const Iq8* p) {
    uint16_t raw;
    __builtin_memcpy(&raw, p, sizeof(raw));
#if defined(DAB_SIMD_PORTABLE)
    return static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(raw & 0xFFu)))) |
           (static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(raw >> 8)))) << 16);
#else
    const uint32_t spread = static_cast<uint32_t>(raw) | (static_cast<uint32_t>(raw) << 8);
    uint32_t out;
    __asm("sxtb16 %0, %1" : "=r"(out) : "r"(spread));
    return out;
#endif
}
#endif

#if defined(PRALINE) && defined(DAB_FFT_PACKED)
/* pack_twiddle_i8() times 2^boost for every phase. With the boost in the
 * twiddle every sample shifts by 7: (x * 2^b) >> 7 == x >> (7 - b) exactly, and
 * the largest lane, 127 * 2^7, still fits. Rebuilt when the boost changes. */
constexpr uint8_t kCorrTableBoostMax = 7;
alignas(4) uint32_t g_corr_tw[256];
uint8_t g_corr_tw_boost = 0xFF;

void ensure_corr_table(uint8_t boost) {
    if (g_corr_tw_boost == boost)
        return;
    for (size_t i = 0; i < 256; i++) {
        const int32_t c = sine_i8(static_cast<uint8_t>(i + 64)) * (1 << boost);
        const int32_t s = sine_i8(static_cast<uint8_t>(i)) * (1 << boost);
        g_corr_tw[i] = static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(c))) |
                       (static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(s))) << 16);
    }
    g_corr_tw_boost = boost;
}

/* Both lanes of x * tw, >> 7 and saturated: SSAT's own shift and one PKHBT. */
DAB_FFT_INLINE uint32_t corr_rotate(uint32_t x, uint32_t tw) {
    const int32_t re = dsp_smusd(x, tw);
    const int32_t im = dsp_smuadx(x, tw);
#if defined(DAB_SIMD_PORTABLE)
    return static_cast<uint32_t>(static_cast<uint16_t>(saturate16(re >> 7))) |
           (static_cast<uint32_t>(static_cast<uint16_t>(saturate16(im >> 7))) << 16);
#else
    int32_t sr, si;
    uint32_t r;
    __asm("ssat %0, #16, %1, asr #7" : "=r"(sr) : "r"(re));
    __asm("ssat %0, #16, %1, asr #7" : "=r"(si) : "r"(im));
    __asm("pkhbt %0, %1, %2, lsl #16" : "=r"(r) : "r"(sr), "r"(si));
    return r;
#endif
}

/* The corrector's output already in bit-reversed order with the radix-2 stage
 * done: bit-reversed slots p and p + 1 (p even) hold samples n and n + 1024,
 * n = rev(p), so each pair is rotated, butterflied and stored together. Returns
 * the phase after the window. */
template <bool kRotate>
__attribute__((noinline)) uint32_t corr_fused(const Iq8* samples, FftComplex* out, uint32_t phase, uint32_t inc) {
    const Iq8* const upper = samples + kFftSize / 2;
    uint32_t phase_hi = phase + inc * static_cast<uint32_t>(kFftSize / 2);
    for (size_t n = 0; n < kFftSize / 2; n++) {
        uint32_t a = load_iq8_packed(samples + n);
        uint32_t b = load_iq8_packed(upper + n);
        if (kRotate) {
            a = corr_rotate(a, g_corr_tw[phase >> 24]);
            b = corr_rotate(b, g_corr_tw[phase_hi >> 24]);
            phase += inc;
            phase_hi += inc;
        }
        FftComplex* const p = out + (reverse_bits32(static_cast<uint32_t>(n)) >> (32 - kStages));
        fft_store(p, dsp_qadd16(a, b));
        fft_store(p + 1, dsp_qsub16(a, b));
    }
    return phase_hi;
}
#endif
}  // namespace

void FrequencyCorrector::apply(Iq16* samples, size_t count) {
    if (samples == nullptr || (phase_increment_ == 0 && boost_ == 0))
        return;

#if defined(__ARM_FEATURE_SIMD32)
    const int shift = 7 - static_cast<int>(boost_);
    /* Sample i low, q high; twiddle cos low, sin high:
     *   smusd  = i*cos - q*sin,  smuadx = i*sin + q*cos
     * 32-bit accumulation as in the scalar form, so bit-identical. */
    for (size_t n = 0; n < count; n++) {
        const uint8_t index = static_cast<uint8_t>(phase_ >> 24);
        const uint32_t tw = pack_twiddle_i8(index);
        uint32_t sample;
        __builtin_memcpy(&sample, &samples[n], sizeof(sample));

        const int32_t re = dsp_smusd(sample, tw);
        const int32_t im = dsp_smuadx(sample, tw);

        samples[n].i = saturate16(shift >= 0 ? (re >> shift) : (re << -shift));
        samples[n].q = saturate16(shift >= 0 ? (im >> shift) : (im << -shift));

        phase_ += static_cast<uint32_t>(phase_increment_);
    }
#else
    for (size_t n = 0; n < count; n++) {
        const uint8_t index = static_cast<uint8_t>(phase_ >> 24);
        const int32_t sin_v = sine_i8(index) * (1 << boost_);
        const int32_t cos_v = sine_i8(static_cast<uint8_t>(index + 64)) * (1 << boost_);

        const int32_t i = samples[n].i;
        const int32_t q = samples[n].q;

        /* A rotation can exceed either input component: saturate, not wrap. */
        samples[n].i = saturate16((i * cos_v - q * sin_v) >> 7);
        samples[n].q = saturate16((i * sin_v + q * cos_v) >> 7);

        phase_ += static_cast<uint32_t>(phase_increment_);
    }
#endif
}

/* apply() on the samples widened to Iq16, written to `out` instead of in place:
 * the same word goes through the same arithmetic, so the result is identical. */
void FrequencyCorrector::apply(const Iq8* samples, FftComplex* out, size_t count) {
    if (samples == nullptr || out == nullptr)
        return;
    if (phase_increment_ == 0 && boost_ == 0) {
        for (size_t n = 0; n < count; n++) {
            out[n].re = samples[n].i;
            out[n].im = samples[n].q;
        }
        return;
    }

#if defined(__ARM_FEATURE_SIMD32)
    uint32_t phase = phase_;
    const uint32_t inc = static_cast<uint32_t>(phase_increment_);
    const int shift = 7 - static_cast<int>(boost_);
    const uint32_t rshift = shift >= 0 ? static_cast<uint32_t>(shift) : 0u;
    const uint32_t lshift = shift < 0 ? static_cast<uint32_t>(-shift) : 0u;
    for (size_t n = 0; n < count; n++) {
        const uint32_t tw = pack_twiddle_i8(static_cast<uint8_t>(phase >> 24));
        phase += inc;
        const uint32_t sample = load_iq8_packed(&samples[n]);

        const int32_t re = (dsp_smusd(sample, tw) << lshift) >> rshift;
        const int32_t im = (dsp_smuadx(sample, tw) << lshift) >> rshift;
        const uint32_t packed = static_cast<uint32_t>(static_cast<uint16_t>(saturate16(re))) |
                                (static_cast<uint32_t>(static_cast<uint16_t>(saturate16(im))) << 16);
        fft_store(&out[n], packed);
    }
    phase_ = phase;
#else
    for (size_t n = 0; n < count; n++) {
        const uint8_t index = static_cast<uint8_t>(phase_ >> 24);
        const int32_t sin_v = sine_i8(index) * (1 << boost_);
        const int32_t cos_v = sine_i8(static_cast<uint8_t>(index + 64)) * (1 << boost_);

        const int32_t i = samples[n].i;
        const int32_t q = samples[n].q;

        out[n].re = saturate16((i * cos_v - q * sin_v) >> 7);
        out[n].im = saturate16((i * sin_v + q * cos_v) >> 7);

        phase_ += static_cast<uint32_t>(phase_increment_);
    }
#endif
}

#if defined(DAB_FFT_PACKED) && !defined(PRALINE)
/* (lo >> n) in the low half, (hi >> n) in the high: no saturation needed. */
static inline uint32_t pack_shr(int32_t lo, int32_t hi, uint32_t n) {
#if defined(DAB_SIMD_PORTABLE)
    return static_cast<uint16_t>(lo >> n) | (static_cast<uint32_t>(hi >> n) << 16);
#else
    uint32_t r;
    __asm("pkhbt %0, %1, %2, lsl #16" : "=r"(r) : "r"(lo >> n), "r"(hi >> n));
    return r;
#endif
}
#endif

void FrequencyCorrector::apply_fft_input(const Iq8* samples, FftComplex* out) {
#if defined(DAB_FFT_PACKED)
#ifdef PRALINE
    if (phase_increment_ == 0 && boost_ == 0) {
        corr_fused<false>(samples, out, 0, 0);
        return;
    }
    if (boost_ <= kCorrTableBoostMax) {
        ensure_corr_table(boost_);
        phase_ = corr_fused<true>(samples, out, phase_, static_cast<uint32_t>(phase_increment_));
        return;
    }
#else
    /* Same arithmetic as apply(): (x * twiddle) >> (7 - boost), written
     * bit-reversed with the radix-2 stage done (boost <= 4: no saturation). */
    const uint32_t inc = static_cast<uint32_t>(phase_increment_);
    const uint32_t rshift = 7u - boost_;
    uint32_t pa = phase_;
    uint32_t pb = pa + inc * static_cast<uint32_t>(kFftSize / 2);
    for (size_t n = 0; n < kFftSize / 2; n++, pa += inc, pb += inc) {
        const uint32_t ta = pack_twiddle_i8(static_cast<uint8_t>(pa >> 24));
        const uint32_t tb = pack_twiddle_i8(static_cast<uint8_t>(pb >> 24));
        const uint32_t xa = load_iq8_packed(samples + n);
        const uint32_t xb = load_iq8_packed(samples + kFftSize / 2 + n);
        const uint32_t a = pack_shr(dsp_smusd(xa, ta), dsp_smuadx(xa, ta), rshift);
        const uint32_t b = pack_shr(dsp_smusd(xb, tb), dsp_smuadx(xb, tb), rshift);
        FftComplex* const p = out + (reverse_bits32(static_cast<uint32_t>(n)) >> (32 - kStages));
        fft_store(p, dsp_qadd16(a, b));
        fft_store(p + 1, dsp_qsub16(a, b));
    }
    phase_ = pb;
    return;
#endif
#endif
    apply(samples, out, kFftSize);
    fft2048_step(out, 0);
    fft2048_step(out, 1);
}

void extract_carriers(const Iq16* bins, Iq16* out) {
    if (bins == nullptr || out == nullptr)
        return;

    const int16_t* map = frequency_map();
    for (size_t k = 0; k < kCarriers; ++k)
        out[k] = bins[carrier_to_fft_bin(map[k])];
}

void dqpsk_demap(const Iq16* previous, const Iq16* current, size_t count, int8_t* soft_out) {
    if (previous == nullptr || current == nullptr || soft_out == nullptr || count == 0)
        return;

    /* Divide by the reference magnitude, then the symbol's mean: a global scale
     * lets strong carriers crush the rest to near-erasures. A
     * typical carrier lands at kSoftScale; dividing by |previous|^2 would
     * equalise every carrier and lose the fading. */
    constexpr int32_t kSoftScale = 72;

    /* Every fourth carrier is enough for the mean. */
    int32_t mag_total = 0;
#if defined(DAB_DEMAP_PACKED)
    for (size_t k = 0; k < count; k += 4) {
        const uint32_t w = iq_word(previous + k);
        mag_total += magnitude(lane_lo(w), lane_hi(w));
    }
#else
    for (size_t k = 0; k < count; k += 4)
        mag_total += magnitude(previous[k].i, previous[k].q);
#endif

    const int32_t mean_mag = mag_total / static_cast<int32_t>((count + 3) / 4);
    if (mean_mag <= 0) {
        for (size_t k = 0; k < 2 * count; ++k)
            soft_out[k] = 0;
        return;
    }

    /* Mean folded into one Q12 multiplier. The quotient below is bounded by
     * 1.5 * 32767, so capping scale_q keeps the product in int32; the cap binds
     * only at a mean magnitude under seven, i.e. no signal. */
    constexpr int32_t kScaleShift = 12;
    constexpr int32_t kScaleMax = 43000;  // 43000 * 49151 < 2^31
    int32_t scale_q = static_cast<int32_t>((kSoftScale * (1 << kScaleShift)) / mean_mag);
    if (scale_q > kScaleMax)
        scale_q = kScaleMax;

    for (size_t k = 0; k < count; ++k) {
#if defined(DAB_DEMAP_PACKED)
        const uint32_t pw = iq_word(previous + k);
        const int32_t pi_ = lane_lo(pw);
        const int32_t pq = lane_hi(pw);
#else
        const int32_t pi_ = previous[k].i;
        const int32_t pq = previous[k].q;
        const int32_t ci = current[k].i;
        const int32_t cq = current[k].q;
#endif

        const int32_t mag = magnitude(pi_, pq);
        if (mag == 0) {
            soft_out[k] = 0;
            soft_out[k + count] = 0;
            continue;
        }

        /* Same int32 as the scalar form. The FFT's scaling holds carriers near
         * 16k, so int32 has room. */
#if defined(DAB_DEMAP_PACKED)
        const uint32_t cw = iq_word(current + k);
        const int32_t real = dsp_smuad(cw, pw);
        const int32_t imag = dsp_smusdx(pw, cw);
#else
        const int32_t real = ci * pi_ + cq * pq;
        const int32_t imag = cq * pi_ - ci * pq;
#endif

        /* Divide first so the scale can be a multiply. Keep the SDIVs: reciprocal
         * plus SMMUL rounds toward -inf, a one-sided soft bias. */
        const int32_t rs = ((real / mag) * scale_q) >> kScaleShift;
        const int32_t is = ((imag / mag) * scale_q) >> kScaleShift;

        /* clamp127_neg is the negation the header describes. */
        soft_out[k] = static_cast<int8_t>(clamp127_neg(rs));
        soft_out[k + count] = static_cast<int8_t>(clamp127_neg(is));
    }
}

#ifdef PRALINE
/* The order demap_from_fft reads the carriers in: the EN 300 401 frequency
 * interleaving, precomputed once. The on-the-fly generator steps over ~512
 * skipped bins every symbol; the table is a straight 1536-entry walk. Pro only
 * (3 KB RAM); the HackRF One keeps the generator. */
alignas(4) static uint16_t g_demap_perm[kCarriers];
static bool g_demap_perm_ready = false;
static void ensure_demap_perm() {
    if (g_demap_perm_ready)
        return;
    uint32_t pi = 0;
    size_t k = 0;
    for (size_t i = 0; i < kFftSize && k < kCarriers; ++i) {
        pi = (13u * pi + 511u) & (kFftSize - 1);
        if (pi < 256u || pi > 1792u || pi == 1024u)
            continue;
        g_demap_perm[k++] = static_cast<uint16_t>(pi);
    }
    g_demap_perm_ready = true;
}

#if defined(DAB_DEMAP_PACKED)
namespace {

constexpr int32_t kDemapScaleShift = 12;

/* g_demap_perm with bin_base applied, as byte offsets into the transform.
 * bin_base moves only with the integer carrier offset. */
alignas(4) uint16_t g_demap_off[kCarriers];
uint32_t g_demap_off_base = 0xFFFFFFFFu;

void ensure_demap_off(size_t bin_base) {
    if (g_demap_off_base == bin_base)
        return;
    for (size_t k = 0; k < kCarriers; ++k)
        g_demap_off[k] = static_cast<uint16_t>(((g_demap_perm[k] + bin_base) & (kFftSize - 1)) * sizeof(FftComplex));
    g_demap_off_base = static_cast<uint32_t>(bin_base);
}

DAB_FFT_INLINE uint32_t word_at(const uint8_t* base, uint32_t offset) {
    uint32_t w;
    __builtin_memcpy(&w, base + offset, sizeof(w));
    return w;
}

/* |lane| per halfword as unsigned (-32768 gives 32768). One statement per
 * GE-setting pair, so nothing lands between the subtract and the SEL. */
DAB_FFT_INLINE uint32_t abs16x2(uint32_t w) {
#if defined(DAB_SIMD_PORTABLE)
    const int32_t lo = static_cast<int16_t>(w & 0xFFFFu);
    const int32_t hi = static_cast<int16_t>(w >> 16);
    return static_cast<uint32_t>(lo < 0 ? -lo : lo) | (static_cast<uint32_t>(hi < 0 ? -hi : hi) << 16);
#else
    uint32_t r, t;
    __asm("ssub16 %1, %2, %3\n\tsel %0, %1, %3" : "=r"(r), "=&r"(t) : "r"(0u), "r"(w) : "cc");
    return r;
#endif
}

/* Unsigned max per halfword. */
DAB_FFT_INLINE uint32_t umax16x2(uint32_t a, uint32_t b) {
#if defined(DAB_SIMD_PORTABLE)
    const uint32_t lo = (a & 0xFFFFu) > (b & 0xFFFFu) ? (a & 0xFFFFu) : (b & 0xFFFFu);
    const uint32_t hi = (a >> 16) > (b >> 16) ? (a >> 16) : (b >> 16);
    return lo | (hi << 16);
#else
    uint32_t r, t;
    __asm("usub16 %1, %2, %3\n\tsel %0, %2, %3" : "=r"(r), "=&r"(t) : "r"(a), "r"(b) : "cc");
    return r;
#endif
}

/* Largest |re| or |im| over `count` bins from `start`, wrapping at kFftSize. */
uint32_t max_abs_run(const FftComplex* fft, size_t start, size_t count, uint32_t m) {
    const uint8_t* const base = reinterpret_cast<const uint8_t*>(fft);
    while (count > 0) {
        const size_t run = (kFftSize - start) < count ? (kFftSize - start) : count;
        const uint8_t* p = base + start * sizeof(FftComplex);
        const uint8_t* const end = p + run * sizeof(FftComplex);
        for (; p != end; p += sizeof(FftComplex))
            m = umax16x2(m, abs16x2(word_at(p, 0)));
        count -= run;
        start = 0;
    }
    return m;
}

/* The scan demap_from_fft's scalar loop does: bins 256..1792 but 1024. */
int32_t active_max_abs(const FftComplex* fft, size_t bin_base) {
    uint32_t m = max_abs_run(fft, (256 + bin_base) & (kFftSize - 1), 768, 0);
    m = max_abs_run(fft, (1025 + bin_base) & (kFftSize - 1), 768, m);
    const uint32_t lo = m & 0xFFFFu;
    const uint32_t hi = m >> 16;
    return static_cast<int32_t>(lo > hi ? lo : hi);
}

/* One carrier of the chained, demapping, no-r4 case: the scalar loop's
 * arithmetic, with the products as SMUAD/SMUSDX on the packed pair
 * (real = ci*pi + cq*pq, imag = pi*cq - pq*ci) and the reference stored as one
 * halfword. */
template <bool kMag>
DAB_FFT_INLINE void demap_chained_one(const uint8_t* fft_bytes,
                                      uint32_t offset,
                                      Iq8* carrier,
                                      int8_t* soft,
                                      int32_t scale_q,
                                      int32_t round,
                                      uint32_t shift,
                                      int32_t& mag_total) {
    const uint32_t c = word_at(fft_bytes, offset);
    const int32_t ci = static_cast<int16_t>(c & 0xFFFFu);
    const int32_t cq = static_cast<int32_t>(c) >> 16;
    if (kMag)
        mag_total += magnitude(ci, cq);

    const uint32_t p = load_iq8_packed(carrier);
    const int32_t real = dsp_smuad(c, p);
    const int32_t imag = dsp_smusdx(p, c);
    const int32_t mag = magnitude(static_cast<int16_t>(p & 0xFFFFu), static_cast<int32_t>(p) >> 16);
    /* The scalar loop writes erasures for a zero reference. magnitude() is 0
     * only at (0, 0), where real and imag are 0 too, so dividing by 1 gives the
     * same 0 without a branch. */
    const int32_t divisor = mag != 0 ? mag : 1;
    soft[0] = static_cast<int8_t>(clamp127_neg(((real / divisor) * scale_q) >> kDemapScaleShift));
    soft[kCarriers] = static_cast<int8_t>(clamp127_neg(((imag / divisor) * scale_q) >> kDemapScaleShift));

    const uint16_t ref = static_cast<uint16_t>(static_cast<uint8_t>((ci + round) >> shift) |
                                               (static_cast<uint32_t>(static_cast<uint8_t>((cq + round) >> shift)) << 8));
    __builtin_memcpy(static_cast<void*>(carrier), &ref, sizeof(ref));
}

/* Returns the symbol's magnitude total (every fourth carrier). */
__attribute__((noinline)) int32_t demap_chained(const FftComplex* fft,
                                                Iq8* carriers,
                                                int8_t* soft_out,
                                                int32_t scale_q,
                                                int32_t round,
                                                uint32_t shift) {
    const uint8_t* const fft_bytes = reinterpret_cast<const uint8_t*>(fft);
    const uint16_t* off = g_demap_off;
    int32_t mag_total = 0;
    for (size_t k = 0; k < kCarriers; k += 4, off += 4) {
        demap_chained_one<true>(fft_bytes, off[0], carriers + k, soft_out + k, scale_q, round, shift, mag_total);
        demap_chained_one<false>(fft_bytes, off[1], carriers + k + 1, soft_out + k + 1, scale_q, round, shift, mag_total);
        demap_chained_one<false>(fft_bytes, off[2], carriers + k + 2, soft_out + k + 2, scale_q, round, shift, mag_total);
        demap_chained_one<false>(fft_bytes, off[3], carriers + k + 3, soft_out + k + 3, scale_q, round, shift, mag_total);
    }
    return mag_total;
}

}  // namespace
#endif
#endif

void demap_from_fft(const FftComplex* fft,
                    size_t bin_base,
                    Iq8* carriers,
                    int32_t* mean_mag_io,
                    bool chained,
                    int8_t* soft_out,
                    float* r4_re,
                    float* r4_im,
                    uint32_t* r4_count) {
    if (fft == nullptr || carriers == nullptr || mean_mag_io == nullptr)
        return;
#ifdef PRALINE
    ensure_demap_perm();
#endif

    /* Find peak active-carrier component so the stored Iq8 reference uses the
     * full 8-bit dynamic range (~40 dB SQNR, far above the 3-bit Viterbi input). */
#if defined(PRALINE) && defined(DAB_DEMAP_PACKED)
    const int32_t max_abs = active_max_abs(fft, bin_base);
#else
    int32_t max_abs = 0;
    for (size_t pi = 256; pi <= 1792; ++pi) {
        if (pi == 1024)
            continue;
        const FftComplex& c = fft[(pi + bin_base) & (kFftSize - 1)];
        const int32_t ai = c.re < 0 ? -static_cast<int32_t>(c.re) : static_cast<int32_t>(c.re);
        const int32_t aq = c.im < 0 ? -static_cast<int32_t>(c.im) : static_cast<int32_t>(c.im);
        if (ai > max_abs) max_abs = ai;
        if (aq > max_abs) max_abs = aq;
    }
#endif

    uint8_t cur_shift = 0;
    while ((max_abs >> cur_shift) > 127)
        ++cur_shift;
    int32_t round = cur_shift ? (1 << (cur_shift - 1)) : 0;
    if (cur_shift > 0 && ((max_abs + round) >> cur_shift) > 127) {
        ++cur_shift;
        round = 1 << (cur_shift - 1);
    }

    constexpr int32_t kSoftScale = 72;
#if defined(PRALINE) && defined(DAB_DEMAP_PACKED)
    constexpr int32_t kScaleShift = kDemapScaleShift;
#else
    constexpr int32_t kScaleShift = 12;
#endif
    constexpr int32_t kScaleMax = 43000;

    const bool do_demap = chained && soft_out != nullptr;
    int32_t scale_q = 0;
    if (do_demap) {
        const int32_t prev_mean = *mean_mag_io;
        if (prev_mean <= 0) {
            for (size_t k = 0; k < 2 * kCarriers; ++k)
                soft_out[k] = 0;
        } else {
            scale_q = static_cast<int32_t>((kSoftScale * (1 << kScaleShift)) / prev_mean);
            if (scale_q > kScaleMax)
                scale_q = kScaleMax;
        }
    }

    const bool want_r4 = chained && r4_re != nullptr && r4_im != nullptr && r4_count != nullptr;
    float acc_re = want_r4 ? *r4_re : 0.0f;
    float acc_im = want_r4 ? *r4_im : 0.0f;
    uint32_t acc_n = want_r4 ? *r4_count : 0;

    int32_t cur_mag_total = 0;
#ifdef PRALINE
#if defined(DAB_DEMAP_PACKED)
    if (do_demap && scale_q > 0 && !want_r4) {
        /* Every MSC symbol: the same arithmetic in its own unrolled loop. */
        ensure_demap_off(bin_base);
        cur_mag_total = demap_chained(fft, carriers, soft_out, scale_q, round, cur_shift);
    } else
#endif
        /* Table-driven: the permutation and the ~512 skipped bins are precomputed,
         * so this is a straight walk over the 1536 active carriers. */
        for (size_t k = 0; k < kCarriers; ++k) {
            const uint32_t pi = g_demap_perm[k];

            const FftComplex& c = fft[(pi + bin_base) & (kFftSize - 1)];
            const int32_t ci = c.re;
            const int32_t cq = c.im;

            if ((k & 3u) == 0u)
                cur_mag_total += magnitude(ci, cq);

            if (chained) {
                const int32_t pi_ = carriers[k].i;
                const int32_t pq = carriers[k].q;
                const int32_t real = ci * pi_ + cq * pq;
                const int32_t imag = cq * pi_ - ci * pq;

                if (want_r4) {
                    const float re = static_cast<float>(real);
                    const float im = static_cast<float>(imag);
                    const float m2 = re * re + im * im;
                    if (m2 > 0.0f) {
                        const float z2re = re * re - im * im;
                        const float z2im = 2.0f * re * im;
                        const float inv = 1.0f / (m2 * m2);
                        acc_re += (z2re * z2re - z2im * z2im) * inv;
                        acc_im += (2.0f * z2re * z2im) * inv;
                        ++acc_n;
                    }
                }

                if (scale_q > 0) {
                    const int32_t mag = magnitude(pi_, pq);
                    if (mag == 0) {
                        soft_out[k] = 0;
                        soft_out[k + kCarriers] = 0;
                    } else {
                        const int32_t rs = ((real / mag) * scale_q) >> kScaleShift;
                        const int32_t is = ((imag / mag) * scale_q) >> kScaleShift;
                        soft_out[k] = static_cast<int8_t>(clamp127_neg(rs));
                        soft_out[k + kCarriers] = static_cast<int8_t>(clamp127_neg(is));
                    }
                }
            }

            carriers[k] = Iq8{
                static_cast<int8_t>((ci + round) >> cur_shift),
                static_cast<int8_t>((cq + round) >> cur_shift),
            };
        }
#else
    uint32_t pi = 0;
    size_t k = 0;
    /* Generate the EN 300 401 frequency-interleaving permutation on the fly:
     * avoids the 3 KB frequency_map() BSS table and touches each bin once. */
    for (size_t i = 0; i < kFftSize && k < kCarriers; ++i) {
        pi = (13u * pi + 511u) & (kFftSize - 1);
        if (pi < 256u || pi > 1792u || pi == 1024u)
            continue;

        const FftComplex& c = fft[(pi + bin_base) & (kFftSize - 1)];
        const int32_t ci = c.re;
        const int32_t cq = c.im;

        if ((k & 3u) == 0u)
            cur_mag_total += magnitude(ci, cq);

        if (chained) {
            const int32_t pi_ = carriers[k].i;
            const int32_t pq = carriers[k].q;
            const int32_t real = ci * pi_ + cq * pq;
            const int32_t imag = cq * pi_ - ci * pq;

            if (want_r4) {
                const float re = static_cast<float>(real);
                const float im = static_cast<float>(imag);
                const float m2 = re * re + im * im;
                if (m2 > 0.0f) {
                    const float z2re = re * re - im * im;
                    const float z2im = 2.0f * re * im;
                    const float inv = 1.0f / (m2 * m2);
                    acc_re += (z2re * z2re - z2im * z2im) * inv;
                    acc_im += (2.0f * z2re * z2im) * inv;
                    ++acc_n;
                }
            }

            if (scale_q > 0) {
                const int32_t mag = magnitude(pi_, pq);
                if (mag == 0) {
                    soft_out[k] = 0;
                    soft_out[k + kCarriers] = 0;
                } else {
                    const int32_t rs = ((real / mag) * scale_q) >> kScaleShift;
                    const int32_t is = ((imag / mag) * scale_q) >> kScaleShift;
                    soft_out[k] = static_cast<int8_t>(clamp127_neg(rs));
                    soft_out[k + kCarriers] = static_cast<int8_t>(clamp127_neg(is));
                }
            }
        }

        carriers[k] = Iq8{
            static_cast<int8_t>((ci + round) >> cur_shift),
            static_cast<int8_t>((cq + round) >> cur_shift),
        };
        ++k;
    }
#endif

    if (want_r4) {
        *r4_re = acc_re;
        *r4_im = acc_im;
        *r4_count = acc_n;
    }
    *mean_mag_io = cur_mag_total / static_cast<int32_t>((kCarriers + 3) / 4);
}

} /* namespace dab */
