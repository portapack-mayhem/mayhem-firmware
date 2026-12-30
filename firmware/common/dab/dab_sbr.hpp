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

/* Spectral band replication (ISO/IEC 14496-3 4.6.18) for a 24 kHz DAB+ core:
 * 960-sample frames in, 1,920 samples at 48 kHz out. One channel, complex
 * (HQ) QMF banks, after FAAD2 2.11.2's float decoder. A channel pair runs as
 * one channel on the (L+R)/2 core with the left channel's SBR data; under
 * coupling that data is the pair's sum level, and the frame adds no sinusoids
 * (they follow the balance data, which is not read). Not done: parametric
 * stereo, gain smoothing (bs_smoothing_mode 0 plays as 1), per-band energy
 * estimation (bs_interpol_freq 0 plays as 1), linear band tables
 * (bs_freq_scale 0: the core plays), 32 kHz output. */

#ifndef __DAB_SBR_H__
#define __DAB_SBR_H__

#include "dab_aac.hpp"
#include "dab_common.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dab {

class SbrDecoder {
   public:
    static constexpr size_t kSlots = 30; /* QMF slots in a 960 frame */
    static constexpr size_t kHfGen = 8;  /* look-back rows kept across frames */
    static constexpr size_t kHfAdj = 2;  /* SBR runs two slots behind the core */
    static constexpr size_t kMaxM = 49;
    static constexpr size_t kMaxEnv = 5;
    static constexpr size_t kMaxNoise = 5;
    /* Borrowed per frame: the low band of rows 8..37 (30 x 32 complex) and a
     * 128-float transform workspace, 8 KB in all. */
    static constexpr size_t kScratchFloats = kSlots * 32 * 2 + 128;

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Weffc++"
    SbrDecoder() { std::memset(static_cast<void*>(this), 0, sizeof(*this)); }
    explicit SbrDecoder(ZeroedTag) {}
#pragma GCC diagnostic pop

    /* Clears every filter state and forgets the header. */
    void reset();

    /* One sbr_extension_data() payload: `bit` is just past the 4-bit
     * extension type, `end_bit` the FIL element's end. */
    void parse(const uint8_t* data, size_t bytes, size_t bit, size_t end_bit, bool with_crc, bool cpe);

    /* The last parse() left data process() will use. */
    bool active() const { return parsed_ok_ && header_seen_ && tables_ok_; }

    /* A unit that carried no SBR payload: process() only resamples it. */
    void skip_frame() { parsed_ok_ = false; }

    /* `core` (960 samples) may be `out_b`: it is read in full before any
     * output is written. out_a gets output samples 0..959, out_b 960..1919. */
    void process(const int16_t* core, int16_t* out_a, int16_t* out_b, float* scratch);

   private:
    using BitReader = AacLcDecoder::BitReader;

    struct Cplx {
        float re;
        float im;
    };

    /* One channel's time grid and coding flags for the frame. */
    struct Grid {
        uint8_t frame_class;
        uint8_t L_E;
        uint8_t L_Q;
        uint8_t pointer;
        uint8_t amp_res;
        uint8_t t_E[kMaxEnv + 1];
        uint8_t t_Q[3];
        uint8_t f[kMaxEnv + 1];
        uint8_t df_env[kMaxEnv];
        uint8_t df_noise[2];
    };

    bool calc_tables();
    bool master_table(uint8_t k2);
    void patch_construction();
    void limiter_table();

    bool parse_data(BitReader& br, bool cpe);
    bool parse_grid(BitReader& br, Grid& g);
    void parse_dtdf(BitReader& br, Grid& g);
    void parse_invf(BitReader& br, uint8_t* invf);
    void parse_envelope(BitReader& br, const Grid& g, bool store);
    void parse_noise(BitReader& br, const Grid& g, bool store);
    void parse_harmonics(BitReader& br, bool store);
    void delta_decode();
    void save_prev();

    void analysis(const int16_t* core, Cplx* low, float* work, uint8_t kx);
    void synthesis_row(int16_t* out, float* work);
    void emit_row(const Cplx* low, size_t r, uint8_t low_bands, bool hf, bool no_noise, float* work, int16_t* out);
    void fft32(float* re, float* im) const;
    void pre_twiddle(float* re, float* im) const;
    /* Row r of the low band: the carry for rows 0..7, else the frame's store. */
    const Cplx* row(const Cplx* low, size_t r) const { return r < kHfGen ? carry_[r] : low + (r - kHfGen) * 32; }
    void prediction(const Cplx* low, uint8_t p);
    inline __attribute__((always_inline)) Cplx hf_sample(const Cplx* x3, const Cplx* x2, const Cplx* x1, uint8_t m) const;
    float e_orig(uint8_t band, uint8_t env) const;
    void calculate_gain(uint8_t l, uint8_t t_noise);
    uint8_t sinusoid_mapped(uint8_t l, uint8_t band) const;

    /* Header and the tables derived from it. */
    bool header_seen_;
    bool tables_ok_;
    bool reset_;     /* header changed this frame: patches, noise index */
    bool parsed_ok_; /* this frame's data is usable */
    uint8_t amp_res_hdr_;
    /* The fields whose change resets the tables, as FAAD2's sbr_reset(). */
    enum { kStart,
           kStop,
           kFreqScale,
           kAlter,
           kXover,
           kNoiseBands,
           kHeaderFields };
    uint8_t hdr_[kHeaderFields];
    uint8_t prev_hdr_[kHeaderFields];
    uint8_t limiter_bands_, limiter_gains_;

    uint8_t k0_, kx_, M_, N_master_, N_high_, N_low_, N_Q_, N_L_;
    uint8_t kx_prev_, M_prev_;
    uint8_t f_master_[65];
    uint8_t f_res_[2][kMaxM + 1]; /* [0] low, [1] high resolution */
    uint8_t f_noise_[kMaxNoise + 1];
    uint8_t f_lim_[kMaxM + 1]; /* relative to kx */
    uint8_t lim_built_;        /* bs_limiter_bands f_lim_ was built for */
    uint8_t no_patches_;
    uint8_t patch_bands_[6];
    uint8_t patch_start_[6];
    uint8_t source_[kMaxM];     /* low band each HF band copies, 0xFF: none */
    uint8_t noise_band_[kMaxM]; /* noise band of each HF band */
    uint8_t M_cap_;             /* HF bands with energy and gains: to the limiter border at or above the cap */
    uint8_t M_emit_;            /* HF bands emitted: below the cap band */
    uint8_t band_of_[2][kMaxM]; /* low/high resolution band of each HF band */

    /* Channel 0's data, this frame and what the next one is coded against. */
    Grid g_;
    int16_t E_[kMaxM][kMaxEnv];
    int32_t Q_[kMaxNoise][2];
    uint8_t invf_[kMaxNoise];
    uint8_t add_harmonic_[kMaxM];
    uint8_t add_harmonic_flag_;
    int16_t E_prev_[kMaxM];
    int32_t Q_prev_[kMaxNoise];
    uint8_t f_prev_;
    uint8_t invf_prev_[kMaxNoise];
    float bw_[kMaxNoise];
    float bw_prev_[kMaxNoise];
    uint8_t add_harmonic_prev_[kMaxM];
    uint8_t add_harmonic_flag_prev_;
    int8_t l_A_;
    int8_t prev_env_short_;
    uint16_t noise_index_;
    uint8_t sine_index_;

    /* Per frame: hf_generation()'s two taps for band kx + m, its source band's
     * prediction coefficients times bw and bw^2 (0 where bw^2 is not
     * positive); per envelope: the estimated energy and the boosted gains. */
    Cplx tap1_[kMaxM], tap2_[kMaxM];
    float e_curr_[kMaxM];
    float G_[kMaxM];
    float Q_M_[kMaxM];
    float S_M_[kMaxM];

    /* Filter banks: the analysis input in a double ring (it is the core PCM,
     * so int16 loses nothing), the synthesis state in a single ring. */
    int16_t ana_x_[640];
    int16_t ana_index_;
    int16_t syn_index_;
    int32_t syn_v_[1280]; /* in 1/64ths of a sample */
    /* Rows 30..37 of the last frame (all 64 bands) are rows 0..7 of this one. */
    Cplx carry_[kHfGen][64];
    alignas(4) int16_t window_[640]; /* the QMF prototype, mirrored out at reset() */
    Cplx pre_tw_[32];
    Cplx post_tw_[32];
    Cplx fft_tw_[16];
};

} /* namespace dab */

#endif /*__DAB_SBR_H__*/
