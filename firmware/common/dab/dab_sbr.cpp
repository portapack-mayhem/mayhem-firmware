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

/* Follows FAAD2 2.11.2 (sbr_*.c, float, HQ) step for step so the host can
 * hold it to FAAD2's output. FAAD2 keeps a 40 x 64 complex matrix per channel;
 * here rows 0..7 carry over (carry_), rows 8..37 hold only the low band
 * (borrowed scratch), and the high band is generated twice per envelope:
 * once to measure its energy, once to adjust it and feed the synthesis. */

#include "dab_sbr.hpp"
#include "dab_sbr_tables.hpp"

/* The host has no SIMD32: it runs dab_simd.hpp's portable twins. */
#if !defined(__ARM_FEATURE_SIMD32) && !defined(DAB_SIMD_PORTABLE)
#define DAB_SIMD_PORTABLE
#endif
#include "dab_simd.hpp"

namespace dab {

namespace {

constexpr uint8_t kFixFix = 0, kFixVar = 1, kVarFix = 2, kVarVar = 3;
constexpr uint8_t kTimeSlots = 15; /* per 960 frame, before the rate of 2 */
/* The high band stops below QMF band 48 (18 kHz): what lies above is beyond the
 * speaker and most ears. Energies and gains still run to the limiter border at
 * or above it, so every gain emitted is FAAD2's, and the noise index still
 * steps over the bands skipped. */
constexpr uint8_t kCapBand = 48;
constexpr uint8_t kInvalid = 0xFF;

/* VSQRT on the M4: the firmware builds with -fno-math-errno. */
inline float fsqrt(float x) {
    return __builtin_sqrtf(x);
}

inline float pow2i(int32_t n) { /* -126 <= n <= 127 */
    const uint32_t u = uint32_t(n + 127) << 23;
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}

/* No libm on the M4: the frequency tables need log2 and pow once per header. */
float log2_pos(float x) {
    uint32_t u;
    std::memcpy(&u, &x, sizeof u);
    int32_t e = int32_t(u >> 23) - 127;
    u = (u & 0x007FFFFFu) | 0x3F800000u;
    float m;
    std::memcpy(&m, &u, sizeof m);
    if (m > 1.41421356f) {
        m *= 0.5f;
        ++e;
    }
    const float s = (m - 1.0f) / (m + 1.0f), s2 = s * s;
    const float p = s * (1.0f + s2 * (1.0f / 3 + s2 * (1.0f / 5 + s2 * (1.0f / 7 + s2 * (1.0f / 9 + s2 * (1.0f / 11))))));
    return float(e) + p * 2.885390081777927f;
}

float exp2_any(float y) {
    int32_t i = int32_t(y);
    if (float(i) > y)
        --i;
    const float t = (y - float(i)) * 0.6931471805599453f;
    const float p = 1.0f + t * (1.0f + t * (1.0f / 2 + t * (1.0f / 6 + t * (1.0f / 24 + t * (1.0f / 120 + t * (1.0f / 720 + t * (1.0f / 5040 + t * (1.0f / 40320 + t * (1.0f / 362880)))))))));
    return p * pow2i(i);
}

/* sin x for |x| <= pi/2: the Taylor series to x^13, coefficients folded. */
float sin_poly(float x) {
    const float x2 = x * x;
    return x * (1.0f + x2 * (-1.6666667e-1f + x2 * (8.3333333e-3f + x2 * (-1.9841270e-4f + x2 * (2.7557319e-6f + x2 * (-2.5052108e-8f + x2 * 1.6059044e-10f))))));
}

/* cos and -sin of x, 0 <= x <= pi. Runs once per reset: kept out of line. */
__attribute__((noinline)) void twiddle(float x, float& c, float& s) {
    c = sin_poly(1.5707963f - x);
    s = -sin_poly(x <= 1.5707963f ? x : 3.14159265f - x);
}

int32_t find_bands(bool warp, uint8_t bands, uint8_t a0, uint8_t a1) {
    float v = float(bands) * log2_pos(float(a1) / float(a0));
    if (warp)
        v /= 1.3f;
    return int32_t(v + 0.5f);
}

float initial_power(uint8_t bands, uint8_t a0, uint8_t a1) {
    return exp2_any(log2_pos(float(a1) / float(a0)) / float(bands));
}

template <typename T>
void sort_small(T* v, size_t n) {
    for (size_t i = 1; i < n; i++) {
        const T x = v[i];
        size_t j = i;
        for (; j > 0 && v[j - 1] > x; j--)
            v[j] = v[j - 1];
        v[j] = x;
    }
}

struct Huffman {
    const uint8_t* counts; /* [0] = longest code */
    const int8_t* syms;
};

#define DAB_SBR_HUFF(name)                           \
    Huffman {                                        \
        sbr::k_##name##_counts, sbr::k_##name##_syms \
    }

/* Canonical decode; 0 for a code past the longest (corrupt data). */
int16_t huff(AacLcDecoder::BitReader& br, const Huffman& h) {
    int32_t code = 0, first = 0, index = 0;
    for (uint8_t len = 1; len <= h.counts[0]; len++) {
        code |= int32_t(br.read(1));
        const int32_t count = h.counts[len];
        if (code - first < count)
            return h.syms[index + code - first];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return 0;
}

/* Stands in for the 512-entry noise table V: same indexing, the same mean
 * energy (V's components have variance ~0.5; uniform on +-1.2247 matches).
 * One hash per entry: the real part from its top byte, the imaginary from the
 * next. */
inline uint32_t noise_hash(uint32_t index) {
    uint32_t h = (index + 1) * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    return h ^ (h >> 12);
}
constexpr float kNoiseScale = 1.2247449f / 128.0f;

float q_div(int32_t q) { /* 1 / (1 + Q), Q = 2^(6 - q) */
    return (q < 0 || q > 30) ? 0.0f : 1.0f / (1.0f + pow2i(6 - q));
}

float q_div2(int32_t q) { /* Q / (1 + Q) */
    return (q < 0 || q > 30) ? 0.0f : 1.0f / (1.0f + pow2i(q - 6));
}

float map_bw(uint8_t mode, uint8_t prev) {
    switch (mode) {
        case 1:
            return prev == 0 ? 0.6f : 0.75f;
        case 2:
            return 0.9f;
        case 3:
            return 0.98f;
        default:
            return prev == 1 ? 0.6f : 0.0f;
    }
}

} /* namespace */

void SbrDecoder::reset() {
    std::memset(static_cast<void*>(this), 0, sizeof(*this));
    /* Header fields need no defaults: nothing runs before the first header. */
    prev_hdr_[0] = kInvalid;
    lim_built_ = kInvalid;
    prev_env_short_ = -1;
    for (size_t i = 0; i < 32; i++) {
        twiddle(3.14159265f * float(4 * i + 1) / 256.0f, pre_tw_[i].re, pre_tw_[i].im);
        twiddle(3.14159265f * float(i) / 64.0f, post_tw_[i].re, post_tw_[i].im);
    }
    for (size_t i = 0; i < 16; i++)
        twiddle(3.14159265f * float(i) / 16.0f, fft_tw_[i].re, fft_tw_[i].im);
    int32_t w2 = sbr::kQmfStart[0], w1 = sbr::kQmfStart[1];
    window_[0] = int16_t(w2);
    window_[1] = int16_t(w1);
    const int8_t* d2 = sbr::kQmfD2;
    const int16_t* edge = sbr::kQmfEdges;
    for (int k = 2; k <= 320; k++) {
        const int32_t w = (k >= 128 && (k & 127) <= 1) ? *edge++ : 2 * w1 - w2 + *d2++;
        window_[k] = int16_t(w);
        w2 = w1;
        w1 = w;
    }
    for (int k = 321; k < 640; k++)
        window_[k] = int16_t((k == 384 || k == 512) ? -window_[640 - k] : window_[640 - k]);
}

/* ---- Frequency band tables ---- */

/* bs_freq_scale 1..3; 0 (linear bands) is not supported: that header plays
 * the core. */
bool SbrDecoder::master_table(uint8_t k2) {
    const uint8_t k0 = k0_;
    N_master_ = 0;
    if (k2 <= k0 || hdr_[kFreqScale] == 0)
        return false;

    static constexpr uint8_t kBands[] = {6, 5, 4};
    const uint8_t bands = kBands[hdr_[kFreqScale] - 1];
    const bool two = float(k2) / float(k0) > 2.2449f;
    const uint8_t k1 = two ? uint8_t(k0 << 1) : k2;

    int32_t nr0 = 2 * find_bands(false, bands, k0, k1);
    if (nr0 > 63)
        nr0 = 63;
    if (nr0 <= 0)
        return false;
    int8_t vdk0[64];
    float q = initial_power(uint8_t(nr0), k0, k1);
    float qk = float(k0);
    int32_t a1 = int32_t(qk + 0.5f);
    for (int32_t k = 0; k <= nr0 && k < 64; k++) {
        const int32_t a0 = a1;
        qk *= q;
        a1 = int32_t(qk + 0.5f);
        if (k < nr0)
            vdk0[k] = int8_t(a1 - a0);
    }
    sort_small(vdk0, size_t(nr0));
    f_master_[0] = k0;
    for (int32_t k = 1; k <= nr0; k++) {
        if (vdk0[k - 1] == 0)
            return false;
        f_master_[k] = uint8_t(f_master_[k - 1] + vdk0[k - 1]);
    }
    if (!two) {
        N_master_ = uint8_t(nr0);
        return true;
    }

    int32_t nr1 = 2 * find_bands(true, bands, k1, k2);
    if (nr1 > 63)
        nr1 = 63;
    int8_t vdk1[65] = {0};
    q = initial_power(uint8_t(nr1), k1, k2);
    qk = float(k1);
    a1 = int32_t(qk + 0.5f);
    for (int32_t k = 0; k <= nr1 - 1; k++) {
        const int32_t a0 = a1;
        qk *= q;
        a1 = int32_t(qk + 0.5f);
        vdk1[k] = int8_t(a1 - a0);
    }
    if (vdk1[0] < vdk0[nr0 - 1]) {
        sort_small(vdk1, size_t(nr1 + 1));
        const int32_t change = vdk0[nr0 - 1] - vdk1[0];
        vdk1[0] = vdk0[nr0 - 1];
        vdk1[nr1 - 1] = int8_t(vdk1[nr1 - 1] - change);
    }
    sort_small(vdk1, size_t(nr1));
    int32_t n = nr0 + nr1;
    if (n > 64)
        n = 64;
    int32_t v = k1;
    for (int32_t k = 1; k <= nr1; k++) {
        if (vdk1[k - 1] == 0)
            return false;
        v += vdk1[k - 1];
        if (nr0 + k <= n)
            f_master_[nr0 + k] = uint8_t(v);
    }
    N_master_ = uint8_t(n);
    return true;
}

/* 48 kHz output only (sample rate index 3). */
bool SbrDecoder::calc_tables() {
    const uint8_t start = hdr_[kStart], stop = hdr_[kStop], xover = hdr_[kXover], noise_bands = hdr_[kNoiseBands];
    static constexpr int8_t kStartOffset[16] = {-4, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16, 20};
    static constexpr uint8_t kStopOffset[14] = {0, 2, 4, 6, 8, 11, 14, 17, 20, 24, 28, 33, 38, 43};
    k0_ = uint8_t(11 + kStartOffset[start]);
    uint32_t k2;
    if (stop == 15)
        k2 = 3u * k0_;
    else if (stop == 14)
        k2 = 2u * k0_;
    else
        k2 = 21u + kStopOffset[stop];
    if (k2 > 64)
        k2 = 64;

    bool ok = int32_t(k2) - int32_t(k0_) <= 32;
    ok = master_table(uint8_t(k2)) && ok;

    /* derived_frequency_table() */
    if (N_master_ <= xover)
        return false;
    N_high_ = uint8_t(N_master_ - xover);
    N_low_ = uint8_t((N_high_ >> 1) + (N_high_ & 1));
    if (N_high_ > kMaxM)
        return false;
    for (uint8_t k = 0; k <= N_high_; k++)
        f_res_[1][k] = f_master_[k + xover];
    M_ = uint8_t(f_res_[1][N_high_] - f_res_[1][0]);
    kx_ = f_res_[1][0];
    if (M_ > kMaxM || kx_ > 32 || kx_ + M_ > 64)
        return false;
    const uint8_t minus = N_high_ & 1;
    for (uint8_t k = 0, i = 0; k <= N_low_; k++) {
        if (k != 0)
            i = uint8_t(2 * k - minus);
        f_res_[0][k] = f_res_[1][i];
    }
    int32_t nq = 1;
    if (noise_bands != 0) {
        nq = find_bands(false, noise_bands, kx_, uint8_t(k2));
        if (nq < 1)
            nq = 1;
        if (nq > 5)
            nq = 5;
    }
    N_Q_ = uint8_t(nq);
    for (uint8_t k = 0, i = 0; k <= N_Q_; k++) {
        if (k != 0)
            i = uint8_t(i + (N_low_ - i) / (N_Q_ + 1 - k));
        f_noise_[k] = f_res_[0][i];
    }
    for (uint8_t r = 0; r < 2; r++) {
        for (uint8_t m = 0, b = 0; m < M_; m++) {
            while (f_res_[r][b + 1] <= kx_ + m)
                b++;
            band_of_[r][m] = b;
        }
    }
    return ok;
}

void SbrDecoder::patch_construction() {
    constexpr uint8_t kGoalSb = 43; /* 2.048e6 / 48000 */
    uint8_t msb = k0_, usb = kx_;
    no_patches_ = 0;
    std::memset(source_, kInvalid, sizeof source_);
    if (N_master_ == 0)
        return;
    uint8_t k = N_master_;
    if (kGoalSb < kx_ + M_) {
        k = 0;
        for (uint8_t i = 0; f_master_[i] < kGoalSb; i++)
            k = uint8_t(i + 1);
    }
    uint8_t sb;
    do {
        uint8_t j = uint8_t(k + 1);
        uint8_t odd;
        do {
            j--;
            sb = f_master_[j];
            odd = uint8_t((sb - 2 + k0_) % 2);
        } while (sb > (k0_ - 1 + msb - odd));
        const uint8_t n = sb > usb ? uint8_t(sb - usb) : 0;
        if (no_patches_ < 6) {
            patch_bands_[no_patches_] = n;
            patch_start_[no_patches_] = uint8_t(k0_ - odd - n);
        }
        if (n > 0) {
            usb = sb;
            msb = sb;
            no_patches_++;
        } else {
            msb = kx_;
        }
        if (f_master_[k] - sb < 3)
            k = N_master_;
    } while (sb != kx_ + M_ && no_patches_ < 6);
    if (no_patches_ > 1 && patch_bands_[no_patches_ - 1] < 3)
        no_patches_--;
    if (no_patches_ > 5)
        no_patches_ = 5;

    uint8_t m = 0;
    for (uint8_t i = 0; i < no_patches_; i++)
        for (uint8_t x = 0; x < patch_bands_[i] && m < kMaxM; x++)
            source_[m++] = uint8_t(patch_start_[i] + x);
    for (m = 0; m < M_; m++) {
        uint8_t g = 0;
        while (g + 1 < N_Q_ && kx_ + m >= f_noise_[g + 1])
            g++;
        noise_band_[m] = g;
    }
}

/* For the header's bs_limiter_bands only; FAAD2 builds all four. */
void SbrDecoder::limiter_table() {
    if (limiter_bands_ == 0) {
        f_lim_[0] = uint8_t(f_res_[0][0] - kx_);
        f_lim_[1] = uint8_t(f_res_[0][N_low_] - kx_);
        N_L_ = 1;
        return;
    }
    static constexpr float kCompare[3] = {1.327152f, 1.185093f, 1.119872f};
    const float limit = kCompare[limiter_bands_ - 1];
    uint8_t borders[7];
    borders[0] = kx_;
    for (uint8_t k = 1; k <= no_patches_; k++)
        borders[k] = uint8_t(borders[k - 1] + patch_bands_[k - 1]);
    uint8_t lim[kMaxM + 8] = {0};
    for (uint8_t k = 0; k <= N_low_; k++)
        lim[k] = f_res_[0][k];
    for (uint8_t k = 1; k < no_patches_; k++)
        lim[k + N_low_] = borders[k];
    sort_small(lim, size_t(no_patches_ + N_low_));
    int32_t nr = no_patches_ + N_low_ - 1;
    if (nr < 0)
        return;
    auto is_border = [&](uint8_t v) {
        for (uint8_t i = 0; i <= no_patches_; i++)
            if (v == borders[i])
                return true;
        return false;
    };
    for (int32_t k = 1; k <= nr;) {
        const float octaves = lim[k - 1] != 0 ? float(lim[k]) / float(lim[k - 1]) : 0.0f;
        if (octaves >= limit) {
            k++;
            continue;
        }
        if (lim[k] != lim[k - 1] && is_border(lim[k])) {
            if (is_border(lim[k - 1])) {
                k++;
                continue;
            }
            lim[k - 1] = f_res_[0][N_low_];
            sort_small(lim, size_t(no_patches_ + N_low_));
            nr--;
            continue;
        }
        lim[k] = f_res_[0][N_low_];
        sort_small(lim, size_t(nr));
        nr--;
    }
    N_L_ = uint8_t(nr);
    for (int32_t k = 0; k <= nr; k++)
        f_lim_[k] = uint8_t(lim[k] - kx_);
}

/* ---- Bitstream ---- */

void SbrDecoder::parse(const uint8_t* data, size_t bytes, size_t bit, size_t end_bit, bool with_crc, bool cpe) {
    BitReader br{data, bytes, bit};
    if (with_crc)
        br.skip(10);

    if (br.read(1)) {
        header_seen_ = true;
        amp_res_hdr_ = uint8_t(br.read(1));
        hdr_[kStart] = uint8_t(br.read(4));
        hdr_[kStop] = uint8_t(br.read(4));
        hdr_[kXover] = uint8_t(br.read(3));
        br.skip(2);
        const bool extra1 = br.read(1) != 0;
        const bool extra2 = br.read(1) != 0;
        if (extra1) {
            hdr_[kFreqScale] = uint8_t(br.read(2));
            hdr_[kAlter] = uint8_t(br.read(1));
            hdr_[kNoiseBands] = uint8_t(br.read(2));
        } else {
            hdr_[kFreqScale] = 2;
            hdr_[kAlter] = 1;
            hdr_[kNoiseBands] = 2;
        }
        if (extra2) {
            limiter_bands_ = uint8_t(br.read(2));
            limiter_gains_ = uint8_t(br.read(2));
            br.skip(2); /* bs_interpol_freq (0 plays as 1), bs_smoothing_mode */
        } else {
            limiter_bands_ = 2;
            limiter_gains_ = 2;
        }
    }

    reset_ = std::memcmp(hdr_, prev_hdr_, sizeof hdr_) != 0;
    std::memcpy(prev_hdr_, hdr_, sizeof hdr_);

    bool ok = header_seen_;
    /* A header whose tables fail plays the core until a good one (FAAD2
     * would keep the previous tables). */
    if (ok && reset_)
        tables_ok_ = calc_tables();
    ok = ok && tables_ok_ && parse_data(br, cpe);
    if (br.bit > end_bit)
        ok = false;
    parsed_ok_ = ok;
    /* A reset that failed is retried with the next header. */
    if (!ok && reset_)
        prev_hdr_[0] = kInvalid;
}

bool SbrDecoder::parse_data(BitReader& br, bool cpe) {
    if (br.read(1))
        br.skip(cpe ? 8 : 4);
    bool coupled = false;
    if (cpe)
        coupled = br.read(1) != 0;
    if (!parse_grid(br, g_))
        return false;
    Grid g1;
    if (cpe)
        g1 = g_;
    uint8_t invf1[kMaxNoise];
    if (cpe && !coupled && !parse_grid(br, g1))
        return false;
    parse_dtdf(br, g_);
    if (cpe)
        parse_dtdf(br, g1);
    parse_invf(br, invf_);
    if (cpe && !coupled)
        parse_invf(br, invf1);
    parse_envelope(br, g_, true);
    if (cpe && !coupled)
        parse_envelope(br, g1, false);
    parse_noise(br, g_, true);
    /* Under coupling channel 0 is the pair's level and is complete here; the
     * rest (the balance, then both channels' sinusoids) is not read, so a
     * coupled frame adds no sinusoids. */
    if (coupled) {
        std::memset(add_harmonic_, 0, sizeof add_harmonic_);
        add_harmonic_flag_ = 0;
    } else {
        if (cpe)
            parse_noise(br, g1, false);
        parse_harmonics(br, true);
        if (cpe)
            parse_harmonics(br, false);
        if (br.read(1)) { /* extended data (parametric stereo): skipped */
            uint32_t cnt = br.read(4);
            if (cnt == 15)
                cnt += br.read(8);
            br.bit += size_t(cnt) * 8;
        }
    }
    delta_decode();
    return true;
}

bool SbrDecoder::parse_grid(BitReader& br, Grid& g) {
    static constexpr uint8_t kLog2[10] = {0, 0, 1, 2, 2, 3, 3, 3, 3, 4};
    uint8_t rel[8] = {0}; /* n0 from the leading border, then n1 from the trailing */
    uint8_t n0 = 0, n1 = 0, num_env, lead = 0, trail = kTimeSlots;
    const uint8_t cls = uint8_t(br.read(2));
    g.frame_class = cls;
    if (cls == kFixFix) {
        num_env = uint8_t(1u << br.read(2));
        if (num_env > 4)
            num_env = 4;
        const uint8_t res = uint8_t(br.read(1));
        for (uint8_t e = 0; e < num_env; e++)
            g.f[e] = res;
    } else {
        if (cls == kVarVar) {
            lead = uint8_t(br.read(2));
            trail = uint8_t(br.read(2) + kTimeSlots);
            n0 = uint8_t(br.read(2));
            n1 = uint8_t(br.read(2));
        } else {
            const uint8_t abs = uint8_t(br.read(2));
            const uint8_t n = uint8_t(br.read(2));
            if (cls == kFixVar) {
                trail = uint8_t(abs + kTimeSlots);
                n1 = n;
            } else {
                lead = abs;
                n0 = n;
            }
        }
        for (uint8_t r = 0; r < n0 + n1; r++)
            rel[r] = uint8_t(2 * br.read(2) + 2);
        const uint8_t total = uint8_t(n0 + n1 + 1);
        g.pointer = uint8_t(br.read(kLog2[total + 1]));
        if (g.pointer > total)
            g.pointer = total;
        num_env = total > (cls == kVarVar ? 5 : 4) ? uint8_t(cls == kVarVar ? 5 : 4) : total;
        for (uint8_t e = 0; e < num_env; e++)
            g.f[cls == kFixVar ? num_env - e - 1 : e] = uint8_t(br.read(1));
    }
    const uint8_t L_E = num_env;

    /* envelope_time_border_vector() */
    uint8_t t[kMaxEnv + 1] = {0};
    t[0] = uint8_t(2 * lead);
    t[L_E] = uint8_t(2 * trail);
    if (cls == kFixFix) {
        const uint8_t step = L_E == 4 ? kTimeSlots / 4 : kTimeSlots / 2;
        for (uint8_t i = 1; i < L_E; i++)
            t[i] = uint8_t(2 * step * i);
    } else {
        uint8_t border = lead;
        for (uint8_t r = 0, i = 1; r < n0; r++) {
            border = uint8_t(border + rel[r]);
            if (border > trail)
                return false;
            t[i++] = uint8_t(2 * border);
        }
        border = trail;
        for (uint8_t r = 0, i = L_E; r < n1; r++) {
            if (border < rel[n0 + r])
                return false;
            border = uint8_t(border - rel[n0 + r]);
            t[--i] = uint8_t(2 * border);
        }
    }
    g.L_E = L_E;
    g.L_Q = L_E > 1 ? 2 : 1;
    std::memcpy(g.t_E, t, sizeof t);

    /* noise_floor_time_border_vector() */
    int32_t mid = L_E; /* L_E == 1: t_Q = {t0, t1, 0} */
    if (L_E > 1) {
        if (cls == kFixFix)
            mid = L_E / 2;
        else if (cls == kVarFix)
            mid = g.pointer == 0 ? 1 : (g.pointer == 1 ? L_E - 1 : g.pointer - 1);
        else
            mid = g.pointer > 1 ? L_E + 1 - g.pointer : L_E - 1;
        if (mid < 0)
            mid = 0;
    }
    g.t_Q[0] = t[0];
    g.t_Q[1] = t[mid];
    g.t_Q[2] = L_E > 1 ? t[L_E] : 0;
    return true;
}

void SbrDecoder::parse_dtdf(BitReader& br, Grid& g) {
    for (uint8_t i = 0; i < g.L_E; i++)
        g.df_env[i] = uint8_t(br.read(1));
    for (uint8_t i = 0; i < g.L_Q; i++)
        g.df_noise[i] = uint8_t(br.read(1));
}

void SbrDecoder::parse_invf(BitReader& br, uint8_t* invf) {
    for (uint8_t i = 0; i < N_Q_; i++)
        invf[i] = uint8_t(br.read(2));
}

void SbrDecoder::parse_envelope(BitReader& br, const Grid& g, bool store) {
    const uint8_t amp = (g.L_E == 1 && g.frame_class == kFixFix) ? 0 : amp_res_hdr_;
    if (store)
        g_.amp_res = amp;
    static const Huffman kTables[2][2] = {
        /* [amp][time] */
        {DAB_SBR_HUFF(f_huffman_env_1_5dB), DAB_SBR_HUFF(t_huffman_env_1_5dB)},
        {DAB_SBR_HUFF(f_huffman_env_3_0dB), DAB_SBR_HUFF(t_huffman_env_3_0dB)},
    };
    for (uint8_t env = 0; env < g.L_E; env++) {
        const uint8_t n = g.f[env] ? N_high_ : N_low_;
        const bool time = g.df_env[env] != 0;
        for (uint8_t band = 0; band < n; band++) {
            const int16_t v = (band == 0 && !time) ? int16_t(br.read(uint8_t(amp ? 6 : 7)))
                                                   : huff(br, kTables[amp][time]);
            if (store)
                E_[band][env] = v;
        }
    }
}

void SbrDecoder::parse_noise(BitReader& br, const Grid& g, bool store) {
    static const Huffman kTables[2] = {DAB_SBR_HUFF(f_huffman_env_3_0dB), DAB_SBR_HUFF(t_huffman_noise_3_0dB)};
    for (uint8_t n = 0; n < g.L_Q; n++) {
        const bool time = g.df_noise[n] != 0;
        for (uint8_t band = 0; band < N_Q_; band++) {
            const int32_t v = (band == 0 && !time) ? int32_t(br.read(5)) : huff(br, kTables[time]);
            if (store)
                Q_[band][n] = v;
        }
    }
}

void SbrDecoder::parse_harmonics(BitReader& br, bool store) {
    const uint8_t flag = uint8_t(br.read(1));
    if (store) {
        std::memset(add_harmonic_, 0, sizeof add_harmonic_);
        add_harmonic_flag_ = flag;
    }
    if (!flag)
        return;
    for (uint8_t n = 0; n < N_high_; n++) {
        const uint8_t b = uint8_t(br.read(1));
        if (store)
            add_harmonic_[n] = b;
    }
}

/* extract_envelope_data() and extract_noise_floor_data(), channel 0. A time
 * delta against the other resolution takes the band that FAAD2's search finds:
 * low band k starts at high band 2k - (N_high odd), high band k lies in the
 * low band holding its start. */
void SbrDecoder::delta_decode() {
    for (uint8_t l = 0; l < g_.L_E; l++) {
        const uint8_t res = g_.f[l];
        const uint8_t n = res ? N_high_ : N_low_;
        if (g_.df_env[l] == 0) {
            for (uint8_t k = 1; k < n; k++) {
                E_[k][l] = int16_t(E_[k - 1][l] + E_[k][l]);
                if (E_[k][l] < 0)
                    E_[k][l] = 0;
            }
            continue;
        }
        const uint8_t g = l == 0 ? f_prev_ : g_.f[l - 1];
        for (uint8_t k = 0; k < n; k++) {
            uint8_t i = k;
            if (g != res)
                i = res ? band_of_[0][f_res_[1][k] - kx_] : uint8_t(k == 0 ? 0 : 2 * k - (N_high_ & 1));
            E_[k][l] = int16_t((l == 0 ? E_prev_[i] : E_[i][l - 1]) + E_[k][l]);
        }
    }
    for (uint8_t l = 0; l < g_.L_Q; l++) {
        for (uint8_t k = 0; k < N_Q_; k++) {
            if (g_.df_noise[l] == 0)
                Q_[k][l] += k ? Q_[k - 1][l] : 0;
            else
                Q_[k][l] += l == 0 ? Q_prev_[k] : Q_[k][l - 1];
        }
    }
}

void SbrDecoder::save_prev() {
    kx_prev_ = kx_;
    M_prev_ = M_;
    f_prev_ = g_.f[g_.L_E - 1];
    for (uint8_t i = 0; i < kMaxM; i++)
        E_prev_[i] = E_[i][g_.L_E - 1];
    for (uint8_t i = 0; i < kMaxNoise; i++)
        Q_prev_[i] = Q_[i][g_.L_Q - 1];
    std::memcpy(add_harmonic_prev_, add_harmonic_, sizeof add_harmonic_);
    add_harmonic_flag_prev_ = add_harmonic_flag_;
    prev_env_short_ = (l_A_ == int8_t(g_.L_E)) ? 0 : -1;
}

/* ---- Filter banks ---- */

namespace {
constexpr uint8_t kRev[32] = {0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30,
                              1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31};
}

/* The 32-point FFT of FAAD2's dct4_kernel(), on input already pre-twiddled
 * and in bit-reversed order, twiddle-outer so each twiddle loads once (k = 0
 * needs no multiply). The post-twiddle is left to the caller. Float: a Q15
 * transform loses up to 5 bits on the sparse rows SBR feeds it (49 dB against
 * FAAD2, 6.136). */
void SbrDecoder::fft32(float* re, float* im) const {
    /* The first two stages in one pass: their twiddles are 1 and -i. */
    for (uint32_t a = 0; a < 32; a += 4) {
        const float s0r = re[a] + re[a + 1], s0i = im[a] + im[a + 1];
        const float d0r = re[a] - re[a + 1], d0i = im[a] - im[a + 1];
        const float s1r = re[a + 2] + re[a + 3], s1i = im[a + 2] + im[a + 3];
        const float d1r = re[a + 2] - re[a + 3], d1i = im[a + 2] - im[a + 3];
        re[a] = s0r + s1r;
        im[a] = s0i + s1i;
        re[a + 2] = s0r - s1r;
        im[a + 2] = s0i - s1i;
        re[a + 1] = d0r + d1i;
        im[a + 1] = d0i - d1r;
        re[a + 3] = d0r - d1i;
        im[a + 3] = d0i + d1r;
    }
    for (uint32_t half = 4, step = 4; half < 32; half <<= 1, step >>= 1) {
        for (uint32_t k = 0; k < half; k++) {
            const Cplx w = fft_tw_[k * step];
            for (uint32_t a = k; a < 32; a += 2 * half) {
                const uint32_t b = a + half;
                float tr = re[b], ti = im[b];
                if (k) {
                    const float r = tr;
                    tr = r * w.re - ti * w.im;
                    ti = r * w.im + ti * w.re;
                }
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
}

/* Pre-twiddle in place into bit-reversed order: pairs swap, the
 * self-reversed stay. */
void SbrDecoder::pre_twiddle(float* re, float* im) const {
    for (size_t i = 0; i < 32; i++) {
        const size_t j = kRev[i];
        if (j < i)
            continue;
        const float ar = re[i], ai = im[i], br = re[j], bi = im[j];
        re[j] = ar * pre_tw_[i].re - ai * pre_tw_[i].im;
        im[j] = ar * pre_tw_[i].im + ai * pre_tw_[i].re;
        re[i] = br * pre_tw_[j].re - bi * pre_tw_[j].im;
        im[i] = br * pre_tw_[j].im + bi * pre_tw_[j].re;
    }
}

/* sbr_qmf_analysis_32() for the 30 slots of a frame into rows 8..37. The taps
 * run in integers: int16 PCM by the int16 window, under 2^30 at full scale. */
__attribute__((optimize("O2"))) void SbrDecoder::analysis(const int16_t* core, Cplx* low, float* work, uint8_t kx) {
    float* const re = work + 64;
    float* const im = work + 96;
    int32_t* const u = reinterpret_cast<int32_t*>(work);
    for (size_t l = 0; l < kSlots; l++) {
        const int16_t* in = core + 32 * l;
        for (int n = 31; n >= 0; n--)
            ana_x_[ana_index_ + n] = ana_x_[ana_index_ + n + 320] = *in++;
        const int16_t* const x = ana_x_ + ana_index_;
        for (int n = 0; n < 64; n++) {
            int32_t acc = 0;
            for (int j = 0; j < 5; j++)
                acc += int32_t(x[n + 64 * j]) * window_[2 * (n + 64 * j)];
            u[n] = acc;
        }
        ana_index_ = int16_t(ana_index_ - 32);
        if (ana_index_ < 0)
            ana_index_ = 320 - 32;

        /* FAAD2's reordering; u is in 1/32768ths. */
        constexpr float kU = 1.0f / 32768.0f;
        for (int n = 0; n < 32; n++) {
            re[n] = n == 0 ? kU * float(u[0]) : -kU * float(u[64 - n]);
            im[n] = kU * float(u[n == 31 ? 1 : 32 - n]);
        }
        pre_twiddle(re, im);
        fft32(re, im);

        /* Post-twiddle on the way out: X[2n] from bin n, X[2n + 1] from bin 31 - n. */
        Cplx* const X = low + 32 * l;
        for (int n = 0; n < 32; n++) {
            const Cplx t = post_tw_[n];
            const float cr = 2.0f * (re[n] * t.re - im[n] * t.im);
            const float ci = 2.0f * (re[n] * t.im + im[n] * t.re);
            if (n < 16)
                X[2 * n] = Cplx{cr, ci};
            else
                X[2 * (31 - n) + 1] = Cplx{-ci, -cr};
        }
        for (int k = kx; k < 32; k++)
            X[k] = Cplx{0, 0};
    }
}

/* sbr_qmf_synthesis_64() for one row; `work` holds the row scattered (re1,
 * im1, re2, im2, 32 floats each, unscaled). v is kept as int32 in 1/64ths of a
 * sample (FAAD2's 1/64 input scale cancels), so the window taps run as
 * SMLAWB/SMLAWT on output pairs. */
void SbrDecoder::synthesis_row(int16_t* out, float* work) {
    float* const re1 = work;
    float* const im1 = work + 32;
    float* const re2 = work + 64;
    float* const im2 = work + 96;
    pre_twiddle(re1, im1);
    fft32(re1, im1);
    pre_twiddle(re2, im2);
    fft32(re2, im2);
    /* Truncated: v is in 1/64ths of a sample. */
    auto fix = [](float x) { return int32_t(x); };
    int32_t* const v = syn_v_ + syn_index_;
    /* Post-twiddled bin m feeds v[2m], v[127 - 2m] (real) and v[63 - 2m],
     * v[64 + 2m] (imaginary). */
    for (int m = 0; m < 32; m++) {
        const Cplx t = post_tw_[m];
        const float c1r = re1[m] * t.re - im1[m] * t.im, c1i = re1[m] * t.im + im1[m] * t.re;
        const float c2r = re2[m] * t.re - im2[m] * t.im, c2i = re2[m] * t.im + im2[m] * t.re;
        v[2 * m] = fix(c2r - c1r);
        v[127 - 2 * m] = fix(c2r + c1r);
        v[63 - 2 * m] = fix(c2i + c1i);
        v[64 + 2 * m] = fix(c2i - c1i);
    }
    static constexpr uint16_t kOff[10] = {0, 192, 256, 448, 512, 704, 768, 960, 1024, 1216};
    const int32_t* b[10];
    for (int j = 0; j < 10; j++) {
        uint32_t p = uint32_t(syn_index_) + kOff[j];
        if (p >= 1280)
            p -= 1280;
        b[j] = syn_v_ + p;
    }
    /* acc = sum v * w / 2^16, v in 1/64ths and w in 1/32768ths: out * 32. */
    const uint32_t* const w = reinterpret_cast<const uint32_t*>(window_);
    for (int k = 0; k < 64; k += 2) {
        int32_t a0 = 16, a1 = 16;
        const uint32_t* const wk = w + (k >> 1);
        /* Unrolled: each window word sits at a constant offset from wk. */
#pragma GCC unroll 10
        for (int j = 0; j < 10; j++) {
            const uint32_t wp = wk[32 * j];
            a0 = dsp_smlawb(b[j][k], wp, a0);
            a1 = dsp_smlawt(b[j][k + 1], wp, a1);
        }
        out[k] = saturate16(a0 >> 5);
        out[k + 1] = saturate16(a1 >> 5);
    }
    syn_index_ = int16_t(syn_index_ - 128);
    if (syn_index_ < 0)
        syn_index_ = 1280 - 128;
}

/* ---- High frequency generation and adjustment ---- */

/* calc_prediction_coef(): covariance over rows 0..37 of low band p. */
void SbrDecoder::prediction(const Cplx* low, uint8_t p) {
    float r01r = 0, r01i = 0, r02r = 0, r02i = 0, r11r = 0;
    const float rel = 1 / (1 + 1e-6f);
    Cplx t1, t2 = row(low, 0)[p], t3 = row(low, 1)[p];
    const Cplx t4 = t2, t5 = t3;
    for (size_t j = kHfAdj; j < kHfAdj + kSlots + 6; j++) {
        t1 = t2;
        t2 = t3;
        t3 = row(low, j)[p];
        r01r += t3.re * t2.re + t3.im * t2.im;
        r01i += t3.im * t2.re - t3.re * t2.im;
        r02r += t3.re * t1.re + t3.im * t1.im;
        r02i += t3.im * t1.re - t3.re * t1.im;
        r11r += t2.re * t2.re + t2.im * t2.im;
    }
    const float r12r = r01r - (t3.re * t2.re + t3.im * t2.im) + (t5.re * t4.re + t5.im * t4.im);
    const float r12i = r01i - (t3.im * t2.re - t3.re * t2.im) + (t5.im * t4.re - t5.re * t4.im);
    const float r22r = r11r - (t2.re * t2.re + t2.im * t2.im) + (t4.re * t4.re + t4.im * t4.im);
    const float det = r11r * r22r - rel * (r12r * r12r + r12i * r12i);

    Cplx a0{0, 0}, a1{0, 0};
    if (det != 0) {
        const float tmp = 1.0f / det;
        a1.re = (r01r * r12r - r01i * r12i - r02r * r11r) * tmp;
        a1.im = (r01i * r12r + r01r * r12i - r02i * r11r) * tmp;
    }
    if (r11r != 0) {
        const float tmp = 1.0f / r11r;
        a0.re = -(r01r + a1.re * r12r + a1.im * r12i) * tmp;
        a0.im = -(r01i + a1.im * r12r - a1.re * r12i) * tmp;
    }
    if (!(a0.re * a0.re + a0.im * a0.im <= 16.0f && a1.re * a1.re + a1.im * a1.im <= 16.0f)) {
        a0 = Cplx{0, 0};
        a1 = Cplx{0, 0};
    }
    /* Scaled once per frame here instead of per sample in hf_sample(). */
    for (uint8_t m = 0; m < M_cap_; m++) {
        if (source_[m] != p)
            continue;
        float bw = bw_[noise_band_[m]];
        if (!(bw * bw > 0))
            bw = 0;
        const float bw2 = bw * bw;
        tap1_[m] = Cplx{a0.re * bw, a0.im * bw};
        tap2_[m] = Cplx{a1.re * bw2, a1.im * bw2};
    }
}

/* hf_generation() for one sample: band kx + m of a row, from the low band of
 * that row (x3) and the two before it. */
SbrDecoder::Cplx SbrDecoder::hf_sample(const Cplx* x3r, const Cplx* x2r, const Cplx* x1r, uint8_t m) const {
    const uint8_t p = source_[m];
    if (p == kInvalid)
        return Cplx{0, 0};
    const Cplx x3 = x3r[p], x2 = x2r[p], x1 = x1r[p];
    const Cplx a = tap1_[m], b = tap2_[m];
    return Cplx{x3.re + (a.re * x2.re - a.im * x2.im + b.re * x1.re - b.im * x1.im),
                x3.im + (a.im * x2.re + a.re * x2.im + b.im * x1.re + b.re * x1.im)};
}

float SbrDecoder::e_orig(uint8_t band, uint8_t env) const {
    const int16_t e = E_[band][env];
    const uint8_t shift = g_.amp_res ? 0 : 1;
    const int32_t exp = e >> shift;
    if (exp < 0 || exp >= 64)
        return 0.0f;
    float v = pow2i(exp + 6);
    if (shift && (e & 1))
        v *= 1.414213562f;
    return v;
}

uint8_t SbrDecoder::sinusoid_mapped(uint8_t l, uint8_t band) const {
    if (g_.f[l]) {
        if (int32_t(l) >= l_A_ || (add_harmonic_prev_[band] && add_harmonic_flag_prev_))
            return add_harmonic_[band];
        return 0;
    }
    const uint8_t odd = N_high_ & 1;
    const uint8_t lb = uint8_t(2 * band - odd), ub = uint8_t(2 * (band + 1) - odd);
    for (uint8_t b = lb; b < ub; b++)
        if ((int32_t(l) >= l_A_ || (add_harmonic_prev_[b] && add_harmonic_flag_prev_)) && add_harmonic_[b] == 1)
            return 1;
    return 0;
}

/* calculate_gain() for envelope l; e_curr_ holds the estimated energies.
 * FAAD2 walks the band tables alongside m; band_of_ holds the same indices. */
void SbrDecoder::calculate_gain(uint8_t l, uint8_t t_noise) {
    static constexpr float kLimGain[4] = {0.5f, 1.0f, 2.0f, 1e10f};
    constexpr float kEps = 1e-12f;
    const uint8_t res = g_.f[l];
    const bool delta = !(int32_t(l) == l_A_ || int32_t(l) == prev_env_short_);

    for (uint8_t k = 0; k < N_L_ && f_lim_[k] < M_cap_; k++) {
        uint8_t ml1 = f_lim_[k], ml2 = f_lim_[k + 1];
        if (ml1 > kMaxM)
            ml1 = kMaxM;
        if (ml2 > kMaxM)
            ml2 = kMaxM;
        float acc1 = 0, acc2 = 0, den = 0;
        for (uint8_t m = ml1; m < ml2; m++) {
            acc1 += e_orig(band_of_[res][m], l);
            acc2 += e_curr_[m];
        }
        float g_max = ((kEps + acc1) / (kEps + acc2)) * kLimGain[limiter_gains_];
        if (g_max > 1e10f)
            g_max = 1e10f;

        for (uint8_t m = ml1; m < ml2; m++) {
            const uint8_t rb = band_of_[res][m], hb = band_of_[1][m];
            const uint8_t s_mapped = sinusoid_mapped(l, rb);
            uint8_t s_index = 0;
            if ((int32_t(l) >= l_A_ || (add_harmonic_prev_[hb] && add_harmonic_flag_prev_)) &&
                m + kx_ == ((f_res_[1][hb + 1] + f_res_[1][hb]) >> 1))
                s_index = add_harmonic_[hb];

            const int32_t q = Q_[noise_band_[m]][t_noise];
            const float qd = q_div(q), qd2 = q_div2(q);
            const float eo = e_orig(rb, l);
            const float q_m = eo * qd2;
            S_M_[m] = s_index ? eo * qd : 0.0f;
            den += S_M_[m];
            float gain = eo / (1.0f + e_curr_[m]);
            if (s_mapped == 0 && delta)
                gain *= qd;
            else if (s_mapped == 1)
                gain *= qd2;
            if (gain <= g_max) {
                Q_M_[m] = q_m;
                G_[m] = gain;
            } else {
                Q_M_[m] = q_m * g_max / gain;
                G_[m] = g_max;
            }
            den += e_curr_[m] * G_[m];
            if (s_index == 0 && int32_t(l) != l_A_)
                den += Q_M_[m];
        }

        float boost = (acc1 + kEps) / (den + kEps);
        if (boost > 2.51188643f)
            boost = 2.51188643f;
        for (uint8_t m = ml1; m < ml2; m++) {
            G_[m] = fsqrt(G_[m] * boost);
            Q_M_[m] = fsqrt(Q_M_[m] * boost);
            S_M_[m] = fsqrt(S_M_[m] * boost);
        }
    }
}

/* ---- One frame ---- */

/* One row: low bands from the low band store (or the carry), then, when `hf`,
 * the adjusted high band (hf_assembly() without smoothing). Rows 2..31 go to
 * the synthesis, rows 30..37 to the carry. */
void SbrDecoder::emit_row(const Cplx* low, size_t r, uint8_t low_bands, bool hf, bool no_noise, float* work, int16_t* out) {
    static constexpr int8_t kPhiRe[4] = {1, 0, -1, 0};
    static constexpr int8_t kPhiIm[4] = {0, 1, 0, -1};
    const bool synth = r < kHfAdj + kSlots;
    Cplx* const c = r >= kSlots ? carry_[r - kSlots] : nullptr;
    if (synth)
        std::memset(work, 0, 128 * sizeof(float));
    /* Band k into the DCT inputs: re1 | im1 | re2 | im2, 32 each. */
    auto put = [&](uint8_t k, const Cplx& x) {
        if (c)
            c[k] = x;
        if (!synth)
            return;
        const uint8_t h = uint8_t(k >> 1);
        if (k & 1) {
            work[32 + 31 - h] = x.re;
            work[64 + 31 - h] = x.im;
        } else {
            work[h] = x.re;
            work[96 + h] = x.im;
        }
    };
    const Cplx* const x3 = row(low, r);
    const uint8_t nlow = hf ? kx_ : low_bands;
    for (uint8_t k = 0; k < nlow; k++)
        put(k, x3[k]);
    uint8_t end = nlow;
    if (hf) {
        const Cplx* const x2 = row(low, r - 1);
        const Cplx* const x1 = row(low, r - 2);
        for (uint8_t m = 0; m < M_emit_; m++) {
            const Cplx h = hf_sample(x3, x2, x1, m);
            const float qf = (S_M_[m] != 0 || no_noise) ? 0.0f : Q_M_[m];
            noise_index_ = uint16_t((noise_index_ + 1) & 511);
            const uint32_t v = noise_hash(noise_index_);
            const float q = qf * kNoiseScale;
            const uint8_t k = uint8_t(kx_ + m);
            put(k, Cplx{G_[m] * h.re + q * float(int8_t(v >> 24)) + S_M_[m] * float(kPhiRe[sine_index_]),
                        G_[m] * h.im + q * float(int8_t(v >> 16)) +
                            float((k & 1) ? -1 : 1) * S_M_[m] * float(kPhiIm[sine_index_])});
        }
        noise_index_ = uint16_t((noise_index_ + M_ - M_emit_) & 511);
        sine_index_ = uint8_t((sine_index_ + 1) & 3);
        end = uint8_t(kx_ + M_emit_);
    }
    if (c)
        for (uint8_t k = end; k < 64; k++)
            c[k] = Cplx{0, 0};
    if (synth)
        synthesis_row(out, work);
}

void SbrDecoder::process(const int16_t* core, int16_t* out_a, int16_t* out_b, float* scratch) {
    Cplx* const low = reinterpret_cast<Cplx*>(scratch);
    float* const work = scratch + kSlots * 64;
    const bool run = active();
    analysis(core, low, work, run ? kx_ : 32);
    auto out_row = [&](size_t r) {
        const size_t i = (r - kHfAdj) * 64;
        return i < 960 ? out_a + i : out_b + (i - 960);
    };
    constexpr size_t kRows = kHfGen + kSlots; /* rows 0..37 */

    if (!run) {
        for (size_t r = kHfAdj; r < kRows; r++)
            emit_row(low, r, 32, false, false, work, out_row(r));
        return;
    }

    /* hf_adjustment(): l_A */
    if (g_.frame_class == kFixFix)
        l_A_ = -1;
    else if (g_.frame_class == kVarFix)
        l_A_ = g_.pointer > 1 ? int8_t(g_.pointer - 1) : -1;
    else
        l_A_ = g_.pointer == 0 ? -1 : int8_t(g_.L_E + 1 - g_.pointer);

    /* calc_chirp_factors() */
    for (uint8_t i = 0; i < N_Q_; i++) {
        float bw = map_bw(invf_[i], invf_prev_[i]);
        if (bw < bw_prev_[i])
            bw = bw * 0.75f + bw_prev_[i] * 0.25f;
        else
            bw = bw * 0.90625f + bw_prev_[i] * 0.09375f;
        if (bw < 0.015625f)
            bw = 0;
        if (bw >= 0.99609375f)
            bw = 0.99609375f;
        bw_[i] = bw_prev_[i] = bw;
        invf_prev_[i] = invf_[i];
    }
    if (reset_) {
        patch_construction();
        noise_index_ = 0;
    }
    if (reset_ || lim_built_ != limiter_bands_) {
        limiter_table();
        lim_built_ = limiter_bands_;
    }
    M_cap_ = M_;
    for (uint8_t k = 0; k <= N_L_; k++) {
        if (kx_ + f_lim_[k] >= kCapBand) {
            M_cap_ = f_lim_[k] < M_ ? f_lim_[k] : M_;
            break;
        }
    }
    M_emit_ = kx_ >= kCapBand ? 0 : uint8_t(kCapBand - kx_);
    if (M_emit_ > M_cap_)
        M_emit_ = M_cap_;
    uint32_t source_mask = 0;
    for (uint8_t m = 0; m < M_cap_; m++)
        if (source_[m] != kInvalid)
            source_mask |= 1u << source_[m];
    for (uint8_t p = 0; p < kx_; p++)
        if (source_mask & (1u << p))
            prediction(low, p);

    /* Rows before the first envelope keep last frame's high band. */
    for (size_t r = kHfAdj; r < g_.t_E[0] + kHfAdj; r++)
        emit_row(low, r, uint8_t(kx_prev_ + M_prev_), false, false, work, out_row(r));

    uint8_t t_noise = 0;
    for (uint8_t l = 0; l < g_.L_E; l++) {
        const size_t r0 = g_.t_E[l] + kHfAdj, r1 = g_.t_E[l + 1] + kHfAdj;
        if (g_.t_E[l + 1] > g_.t_Q[t_noise + 1])
            t_noise++;

        /* estimate_current_envelope() */
        for (uint8_t m = 0; m < M_cap_; m++)
            e_curr_[m] = 0;
        for (size_t r = r0; r < r1; r++) {
            const Cplx *x3 = row(low, r), *x2 = row(low, r - 1), *x1 = row(low, r - 2);
            for (uint8_t m = 0; m < M_cap_; m++) {
                const Cplx x = hf_sample(x3, x2, x1, m);
                e_curr_[m] += x.re * x.re + x.im * x.im;
            }
        }
        const float div = r1 > r0 ? float(r1 - r0) : 1.0f;
        for (uint8_t m = 0; m < M_cap_; m++)
            e_curr_[m] /= div;

        calculate_gain(l, t_noise);

        const bool no_noise = int32_t(l) == l_A_ || int32_t(l) == prev_env_short_;
        for (size_t r = r0; r < r1; r++)
            emit_row(low, r, kx_, true, no_noise, work, out_row(r));
    }

    /* Rows past the last envelope: carried, low band only. */
    for (size_t r = g_.t_E[g_.L_E] + kHfAdj; r < kRows; r++)
        emit_row(low, r, 32, false, false, work, out_row(r));
    save_prev();
}

} /* namespace dab */
