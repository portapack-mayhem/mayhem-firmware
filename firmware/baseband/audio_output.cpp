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

#include "audio_output.hpp"

#include "portapack_shared_memory.hpp"

#include "audio_dma.hpp"

#include "message.hpp"

#include <cstdint>
#include <cstddef>
#include <array>

void AudioOutput::configure(const bool do_proc) {
    do_processing = do_proc;
}

void AudioOutput::configure(const iir_biquad_config_t& hpf_config, const iir_biquad_config_t& deemph_config, const float squelch_threshold) {
    hpf.configure(hpf_config);
    deemph.configure(deemph_config);
    hpf_diff.configure(hpf_config);
    deemph_diff.configure(deemph_config);
    squelch.set_threshold(squelch_threshold);
}

void AudioOutput::write_unprocessed(const buffer_s16_t& audio) {
    audio_present = true;
    fill_audio_buffer(audio, audio_present);
}

void AudioOutput::write_unprocessed_stereo(const audio::buffer_t& audio) {
    auto audio_buffer = audio::dma::tx_empty_buffer();
    if (!audio_buffer.p || audio_buffer.count != audio.count)
        return;

    audio_present = true;
    for (size_t i = 0; i < audio.count; i++) {
        audio_buffer.p[i] = audio.p[i];
    }
}

void AudioOutput::apt_write(const buffer_s16_t& audio) {
    std::array<float, 32> audio_f;
    for (size_t i = 0; i < audio.count; i++) {
        cur = audio.p[i];
        cur2 = cur * cur;
        mag_am = sqrtf(prev2 + cur2 - (2 * prev * cur * cos_theta)) / sin_theta;
        audio_f[i] = mag_am * ki;  // normalize.
        prev = cur;
        prev2 = cur2;
    }
    write(buffer_f32_t{audio_f.data(), audio.count, audio.sampling_rate});
}

void AudioOutput::apt_write(const buffer_s16_t& audio, std::array<float, 32>& audio_f) {
    for (size_t i = 0; i < audio.count; i++) {
        cur = audio.p[i];
        cur2 = cur * cur;
        mag_am = sqrtf(prev2 + cur2 - (2 * prev * cur * cos_theta)) / sin_theta;
        audio_f[i] = mag_am * ki;  // normalize.
        prev = cur;
        prev2 = cur2;
    }
    write(buffer_f32_t{audio_f.data(), audio.count, audio.sampling_rate});
}

void AudioOutput::write(const buffer_s16_t& audio) {
    std::array<float, 32> audio_f;
    for (size_t i = 0; i < audio.count; i++) {
        audio_f[i] = audio.p[i] * ki;
    }
    write(buffer_f32_t{audio_f.data(), audio.count, audio.sampling_rate});
}

void AudioOutput::write(const buffer_f32_t& audio) {
    block_buffer.feed(
        audio,
        [this](const buffer_f32_t& buffer) {
            this->on_block(buffer);
        });
}

void AudioOutput::write_stereo(
    const buffer_s16_t& sum,
    const buffer_s16_t& diff,
    const float diff_gain,
    const float stereo_blend) {
    // WFM produces exact 32-sample blocks at 48 kHz matching I2S DMA buffers.
    std::array<float, 32> sum_f;
    std::array<float, 32> diff_f;
    const float diff_scale = ki * diff_gain;
    const size_t n = (sum.count < 32) ? sum.count : 32;
    for (size_t i = 0; i < n; i++) {
        sum_f[i] = sum.p[i] * ki;
        diff_f[i] = diff.p[i] * diff_scale;
    }

    const buffer_f32_t sum_buf{sum_f.data(), n, sum.sampling_rate};
    const buffer_f32_t diff_buf{diff_f.data(), n, diff.sampling_rate};

    if (do_processing) {
        const auto audio_present_now = squelch.execute(sum_buf);

        hpf.execute_in_place(sum_buf);
        deemph.execute_in_place(sum_buf);
        hpf_diff.execute_in_place(diff_buf);
        deemph_diff.execute_in_place(diff_buf);

        audio_present_history = (audio_present_history << 1) | (audio_present_now ? 1 : 0);
        audio_present = (audio_present_history != 0);

        if (!audio_present) {
            for (size_t i = 0; i < n; i++) {
                sum_f[i] = 0.0f;
                diff_f[i] = 0.0f;
            }
        }
    } else {
        audio_present = true;
    }

    auto audio_buffer = audio::dma::tx_empty_buffer();
    for (size_t i = 0; i < audio_buffer.count; i++) {
        const float s = sum_f[i];
        const float d = diff_f[i] * stereo_blend;
        audio_buffer.p[i].left = __SSAT(static_cast<int32_t>((s + d) * k), 16);
        audio_buffer.p[i].right = __SSAT(static_cast<int32_t>((s - d) * k), 16);
    }
    if (stream && audio_present) {
        // audio_buffer.p holds interleaved 16-bit {left, right} stereo PCM frames.
        stream->write(audio_buffer.p, audio_buffer.count * sizeof(audio_buffer.p[0]));
    }

    feed_audio_stats(sum_buf);
}

void AudioOutput::on_block(const buffer_f32_t& audio) {
    if (do_processing) {
        const auto audio_present_now = squelch.execute(audio);

        hpf.execute_in_place(audio);     // IIRBiquadFilter name is "hpf", but we will call with "hpf-coef" for all  except AMFM (WFAX) with "lpf-coef" and notch for WFMAM (NOAA)
        deemph.execute_in_place(audio);  // IIRBiquadFilter name is "deemph", but we will call LPF de-emphasis or  other LPF for WFAM (NOAA).

        audio_present_history = (audio_present_history << 1) | (audio_present_now ? 1 : 0);
        audio_present = (audio_present_history != 0);

        if (!audio_present) {
            for (size_t i = 0; i < audio.count; i++) {
                audio.p[i] = 0;
            }
        }
    } else
        audio_present = true;

    fill_audio_buffer(audio, audio_present);
}

bool AudioOutput::is_squelched() {
    return !audio_present;
}

void AudioOutput::fill_audio_buffer(const buffer_s16_t& audio, const bool send_to_fifo) {
    auto audio_buffer = audio::dma::tx_empty_buffer();
    for (size_t i = 0; i < audio_buffer.count; i++) {
        audio_buffer.p[i].left = audio_buffer.p[i].right = audio.p[i];
    }
    if (stream && send_to_fifo) {
        stream->write(audio.p, audio_buffer.count * sizeof(int16_t));
    }

    feed_audio_stats(audio);
}

[[gnu::optimize("Os")]] void AudioOutput::fill_audio_buffer(const buffer_f32_t& audio, const bool send_to_fifo) {
    std::array<int16_t, 32> audio_int;
    for (size_t i = 0; i < audio_int.size(); i++) {
        audio_int[i] = __SSAT(static_cast<int32_t>(audio.p[i] * k), 16);
    }

    size_t stream_count = 0;
    if ((audio.sampling_rate == 12000) && audio::dma::is_24khz_hardware_rate()) {
        for (size_t half = 0; half < 2; half++) {
            auto audio_buffer = audio::dma::tx_empty_buffer();
            if (audio_buffer.count < 32) {
                prev_upsample_sample = audio_int[31];
                break;
            }
            const int16_t* src = &audio_int[half * 16];
            for (size_t i = 0; i < 16; i++) {
                const int16_t cur = src[i];
                const int16_t mid = static_cast<int16_t>((static_cast<int32_t>(prev_upsample_sample) + cur) >> 1);
                audio_buffer.p[2 * i].left = audio_buffer.p[2 * i].right = mid;
                audio_buffer.p[2 * i + 1].left = audio_buffer.p[2 * i + 1].right = cur;
                prev_upsample_sample = cur;
            }
        }
        stream_count = audio_int.size();
    } else {
        auto audio_buffer = audio::dma::tx_empty_buffer();
        for (size_t i = 0; i < audio_buffer.count; i++) {
            audio_buffer.p[i].left = audio_buffer.p[i].right = audio_int[i];
        }
        stream_count = audio_buffer.count;
    }

    if (stream && send_to_fifo) {
        stream->write(audio_int.data(), stream_count * sizeof(audio_int[0]));
    }

    feed_audio_stats(audio);
}

void AudioOutput::feed_audio_stats(const buffer_s16_t& audio) {
    audio_stats.feed(
        audio,
        [](const AudioStatistics& statistics) {
            const AudioStatisticsMessage audio_stats_message{statistics};
            shared_memory.application_queue.push(audio_stats_message);
        });
}

void AudioOutput::feed_audio_stats(const buffer_f32_t& audio) {
    audio_stats.feed(
        audio,
        [](const AudioStatistics& statistics) {
            const AudioStatisticsMessage audio_stats_message{statistics};
            shared_memory.application_queue.push(audio_stats_message);
        });
}
