/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2024 Mark Thompson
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

#ifndef __AUDIO_OUTPUT_H__
#define __AUDIO_OUTPUT_H__

#include "dsp_types.hpp"
#include "audio_dma.hpp"

#include "dsp_iir.hpp"
#include "dsp_squelch.hpp"

#include "stream_input.hpp"
#include "block_decimator.hpp"
#include "audio_stats_collector.hpp"

#include <cstdint>
#include <memory>

class AudioOutput {
   public:
    void configure(const bool do_proc);

    void configure(
        const iir_biquad_config_t& hpf_config,
        const iir_biquad_config_t& deemph_config = iir_config_passthrough,
        const float squelch_threshold = 0.0f);

    // Input must contain one complete block matching the selected TX DMA geometry.
    void write_unprocessed(const buffer_s16_t& audio);
    void write_unprocessed_stereo(const audio::buffer_t& audio);
    void apt_write(const buffer_s16_t& audio);
    void apt_write(const buffer_s16_t& audio, std::array<float, 32>& audio_f);
    void write(const buffer_s16_t& audio);
    void write(const buffer_f32_t& audio);
    void write_stereo(const buffer_s16_t& sum, const buffer_s16_t& diff, const float diff_gain, const float stereo_blend);

    void set_stream(std::unique_ptr<StreamInput> new_stream) {
        stream = std::move(new_stream);
    }

    bool is_squelched();

   private:
    static constexpr float k = 32768.0f;
    static constexpr float ki = 1.0f / k;
    static constexpr float cos_theta = 0.30901699437494742410f;
    static constexpr float sin_theta = 0.95105651629515357212f;

    float cur = 0.0f, cur2 = 0.0f, prev = 0.0f, prev2 = 0.0f, mag_am = 0.0f;

    BlockDecimator<float, 32> block_buffer{1};

    IIRBiquadFilter hpf{};
    IIRBiquadFilter deemph{};
    IIRBiquadFilter hpf_diff{};
    IIRBiquadFilter deemph_diff{};
    FMSquelch squelch{};

    std::unique_ptr<StreamInput> stream{};

    AudioStatsCollector audio_stats{};

    uint64_t audio_present_history = 0;

    bool audio_present = false;
    bool do_processing = true;
    int16_t prev_upsample_sample = 0;

    void on_block(const buffer_f32_t& audio);

    void fill_audio_buffer(const buffer_s16_t& audio, const bool send_to_fifo);
    void fill_audio_buffer(const buffer_f32_t& audio, const bool send_to_fifo);

    void feed_audio_stats(const buffer_s16_t& audio);
    void feed_audio_stats(const buffer_f32_t& audio);
};

#endif /*__AUDIO_OUTPUT_H__*/
