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

/* AAC-LC core decoder for DAB+ (ISO/IEC 14496-3), 960-sample frames, mono out.
 * Core only: FAAD2 is 97 KB against 25 KB free in the code bank, and SBR/PS
 * would add 51 KB, so HE-AAC plays as its 24 kHz core. SCE, or a CPE mixed to
 * (L+R)/2 (M/S, intensity); all codebooks, PNS, pulses, TNS, both window shapes.
 * Not: LTP, main prediction, SSR, error resilience. */

#ifndef __DAB_AAC_H__
#define __DAB_AAC_H__

#include "dab_common.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dab {

constexpr size_t kAacFrameLength = 960;
constexpr size_t kAacShortLength = kAacFrameLength / 8;
constexpr size_t kAacMaxSfb = 51;
constexpr size_t kAacMaxWindowGroups = 8;
/* 24 kHz 960-sample frames have at most 46 long bands (1 group) or 15 short
 * bands (up to 8 groups -> 120), and at most 3 long or 8 short TNS filters. */
constexpr size_t kAacMaxSfbFlat = 120;
constexpr size_t kAacMaxTnsFilters = 8;
constexpr size_t kAacMaxTnsOrder = 12;

class AacLcDecoder {
   public:
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Weffc++"
    AacLcDecoder() { std::memset(static_cast<void*>(this), 0, sizeof(*this)); }
    explicit AacLcDecoder(ZeroedTag) {}
#pragma GCC diagnostic pop

    /* Borrowed, not owned and only inside decode(): holds left spectrum (960),
     * right spectrum / IMDCT workspace (960), and right Ics tail (128 floats =
     * 512 B), fitting exactly in the receiver's 8 KB FFT buffer. */
    static constexpr size_t kScratchFloats = 2048;

    /* `sample_rate` is the *core* rate: 24000/16000 for HE-AAC (with SBR) or
     * 48000/32000 for AAC-LC (without SBR). */
    bool configure(uint32_t sample_rate, uint8_t channels, float* scratch, size_t scratch_floats);

    /* `pcm` holds kAacFrameLength. Returns samples written: zero for a rejected
     * unit and for the first after configure(), which only primes the overlap.
     * `ok` reports whether the unit parsed. */
    size_t decode(const uint8_t* au, size_t length, int16_t* pcm, bool* ok = nullptr);

    uint8_t last_error() const { return error_; }

#ifndef __arm__
    /* For the host harness. */
    uint8_t last_window_sequence() const { return last_window_sequence_; }
    uint8_t last_window_shape() const { return last_window_shape_; }
    bool last_had_tns() const { return last_had_tns_; }
#endif

    /* Last unit's DSE payload: start in bits from the unit start, length in
     * bytes (0: none). In DAB+ it carries the PAD (X-PAD, then two F-PAD bytes)
     * and need not be byte aligned. */
#ifdef PRALINE
    size_t dse_bit() const { return dse_bit_; }
    size_t dse_bytes() const { return dse_bytes_; }

    /* Last unit's SBR payload (fill element, extension type 13 or 14): `bit`
     * just past the type, `end` the element's end. False: none. */
    bool sbr_payload(size_t& bit, size_t& end, bool& crc, bool& cpe) const {
        bit = sbr_bit_;
        end = sbr_end_;
        crc = sbr_crc_;
        cpe = sbr_cpe_;
        return sbr_end_ != 0;
    }
#else
    size_t dse_bit() const { return 0; }
    size_t dse_bytes() const { return 0; }
#endif

    void reset();

    /* Public only so the file-local Huffman decoder can take one. */
    struct BitReader {
        const uint8_t* data;
        size_t bytes;
        size_t bit;

        uint32_t read(uint8_t n);
        void skip(uint8_t n) { bit += n; }
        bool overrun() const { return bit > bytes * 8; }
    };

   private:
#ifdef PRALINE
    size_t dse_bit_;
    uint16_t dse_bytes_;
    size_t sbr_bit_;
    size_t sbr_end_;
    bool sbr_crc_;
    bool sbr_cpe_;
#endif

    /* One channel's individual_channel_stream, before dequantisation. Compacted
     * to <= 512 bytes so a CPE's second Ics fits in scratch_'s 128-float tail. */
    struct TnsFilter {
        uint8_t length;
        uint8_t order;
        uint8_t flags;  // bit 0: direction, bit 1: coef_compress, bit 2: coef_res
        int8_t coef[kAacMaxTnsOrder];
    };

    struct Ics {
        const uint8_t* swb_offset; /* band edges / 4 */
        uint8_t window_sequence;
        uint8_t window_shape;
        uint8_t max_sfb;
        uint8_t num_windows;
        uint8_t num_window_groups;
        uint8_t num_swb;
        uint8_t tns_present;
        uint8_t window_group_length[kAacMaxWindowGroups];
        uint8_t tns_n_filt[kAacMaxWindowGroups];
        uint8_t sfb_cb[kAacMaxSfbFlat];
        int16_t scale_factor[kAacMaxSfbFlat];
        TnsFilter tns_filt[kAacMaxTnsFilters];

        uint16_t swb(size_t i) const { return static_cast<uint16_t>(swb_offset[i] << 2); }

        size_t band_index(uint8_t g, uint8_t sfb) const {
            return static_cast<size_t>(g) * num_swb + sfb;
        }
    };

    bool decode_ics_info(BitReader& br, Ics& ics);
    bool decode_section_data(BitReader& br, Ics& ics);
    bool decode_scale_factors(BitReader& br, Ics& ics, uint8_t global_gain);
#ifdef PRALINE
    bool decode_pulse_data(BitReader& br, const Ics& ics);
#endif
    bool decode_tns_data(BitReader& br, Ics& ics);
    bool decode_spectral_data(BitReader& br, const Ics& ics, float* spec);
    bool decode_channel_stream(BitReader& br, Ics& ics, bool read_info, float* spec);
#ifdef PRALINE
    void apply_pulses(const Ics& ics, float* spec);
#endif
    void apply_tns(const Ics& ics, float* spec);
    void mix_pair(const Ics& right, float* left_spec, float* right_spec, BitReader ms, uint8_t ms_mask_present);
    void store_overlap(const float* src, size_t count);
    void filterbank(const Ics& ics, int16_t* pcm);

    bool configured_;
    uint8_t rate_idx_; /* 0: 24 kHz, 1: 16 kHz, 2: 48 kHz, 3: 32 kHz */
    bool primed_;
    uint8_t error_;
    uint8_t prev_window_shape_;
#ifndef __arm__
    uint8_t last_window_sequence_;
    uint8_t last_window_shape_;
    bool last_had_tns_;
#endif

    /* Block-floating-point overlap (int16 mantissas + per-frame scale: >90 dB
     * dynamic range at half the RAM). Spectrum lives in scratch_ during decode(). */
    float overlap_scale_;
    uint32_t pns_rng_;
    int16_t overlap_[kAacFrameLength];
    float* scratch_;

    /* A member, not a local: keeps the worker thread stack small. */
    Ics ics_;

#ifdef PRALINE
    /* Pulse data patches quantised values before dequantisation. */
    uint8_t pulse_present_;
    uint8_t pulse_count_;
    uint16_t pulse_offset_[4];
    uint8_t pulse_amp_[4];
    uint8_t pulse_start_sfb_;
#endif
};

} /* namespace dab */

#endif /*__DAB_AAC_H__*/
