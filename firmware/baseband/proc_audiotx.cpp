/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#include "proc_audiotx.hpp"
#include "portapack_shared_memory.hpp"
#include "sine_table_int8.hpp"
#include "event_m4.hpp"
#include "audio_dma.hpp"

#include <array>
#include <cstdint>

namespace {
// Four 64-frame stereo DMA blocks; static lifetime in M4 SRAM.
alignas(4) std::array<audio::sample_t, 4 * AUDIO_OUTPUT_BUFFER_SIZE> audio_tx_dma_ring{};
}  // namespace

void AudioTXProcessor::execute(const buffer_c8_t& buffer) {
    // Serialize control messages with complete execution blocks, never individual samples.
    chMtxLock(&state_mutex.mutex);
    if (!configured || !bytes_per_frame) {
        chMtxUnlock();
        return;
    }

    // Decimate 1.536 MHz baseband to 48 kHz audio (1536000 / 32 = 48000):
    // one 2048-sample baseband buffer produces one 64-frame DMA block.
    const auto audio_buffer = (tone_key_delta == 0) ? audio::dma::tx_empty_buffer() : audio::buffer_t{nullptr, 0};

    // Zero-order hold (poop)
    for (size_t i = 0; i < buffer.count; i++) {
        resample_acc += resample_inc;
        if (resample_acc >= 0x10000) {
            resample_acc -= 0x10000;
            if (stream) {
                uint32_t next_sample = 0;
                if (stream->read(&next_sample, bytes_per_frame) == bytes_per_frame) {
                    if (bytes_per_sample == 1) {
                        audio_sample.left = (int32_t(next_sample & 0xff) - 0x80) * 256;
                        audio_sample.right = (channels == 2) ? (int32_t((next_sample >> 8) & 0xff) - 0x80) * 256 : audio_sample.left;
                    } else {
                        audio_sample.left = static_cast<int16_t>(next_sample);
                        audio_sample.right = (channels == 2) ? static_cast<int16_t>(next_sample >> 16) : audio_sample.left;
                    }
                    // Sum in 32 bits, average (left == right for mono) and quantize to signed 8-bit RF modulation.
                    source_sample = (int32_t(audio_sample.left) + audio_sample.right) / 512;
                    samples_read++;
                }
            }
        }

        if (audio_buffer.p && ((i & 31) == 0)) {
            const size_t audio_index = i >> 5;
            if (audio_index < audio_buffer.count)
                audio_buffer.p[audio_index] = audio_sample;
        }

        const int32_t sample = tone_gen.process(source_sample);

        // FM
        const int32_t delta = sample * fm_delta;

        phase += delta;
        const uint32_t sphase = phase + (64 << 24);

        const int8_t re = sine_table_i8[(sphase & 0xFF000000U) >> 24];
        const int8_t im = sine_table_i8[(phase & 0xFF000000U) >> 24];

        buffer.p[i] = {re, im};
    }

    progress_samples += buffer.count;
    if (progress_samples >= progress_interval_samples) {
        progress_samples -= progress_interval_samples;

        txprogress_message.progress = samples_read;  // Inform UI about progress
        txprogress_message.done = false;
        shared_memory.application_queue.push(txprogress_message);
    }
    chMtxUnlock();
}

void AudioTXProcessor::on_message(const Message* const message) {
    chMtxLock(&state_mutex.mutex);
    switch (message->id) {
        case Message::ID::AudioTXConfig:
            audio_config(*reinterpret_cast<const AudioTXConfigMessage*>(message));
            break;

        case Message::ID::ReplayConfig:
            configured = false;
            samples_read = 0;
            replay_config(*reinterpret_cast<const ReplayConfigMessage*>(message));
            break;

        case Message::ID::SampleRateConfig:
            sample_rate_config(*reinterpret_cast<const SampleRateConfigMessage*>(message));
            break;

        case Message::ID::FIFOData:
            configured = true;
            break;

        default:
            break;
    }
    chMtxUnlock();
}

void AudioTXProcessor::audio_config(const AudioTXConfigMessage& message) {
    if ((message.bits_per_sample != 8 && message.bits_per_sample != 16) ||
        (message.channels != 1 && message.channels != 2)) {
        bytes_per_frame = 0;
        return;
    }

    const bool format_changed = !bytes_per_frame || bytes_per_sample != message.bits_per_sample / 8 || channels != message.channels;
    bytes_per_sample = message.bits_per_sample / 8;
    channels = message.channels;
    bytes_per_frame = bytes_per_sample * channels;
    // Peak frequency deviation (±Hz) at full-scale modulation.
    // 2^25 = 2^32 / 128 for a signed 8-bit modulation sample.
    fm_delta = message.deviation_hz *
               (static_cast<float>(0x2000000ULL) / baseband_fs);
    const bool tone_changed = (tone_key_delta != message.tone_key_delta || tone_key_mix_weight != message.tone_key_mix_weight);
    tone_key_delta = message.tone_key_delta;
    tone_key_mix_weight = message.tone_key_mix_weight;
    progress_interval_samples = message.divider;

    // Bandwidth-only updates must not disturb source pacing or queued monitor audio.
    if (!stream || format_changed)
        reset_audio();
    else if (tone_changed)
        tone_gen.configure(tone_key_delta, tone_key_mix_weight);
}

void AudioTXProcessor::reset_audio() {
    resample_acc = 0;
    audio_sample.left = audio_sample.right = 0;
    source_sample = 0;
    tone_gen.configure(tone_key_delta, tone_key_mix_weight);
    audio::dma::shrink_tx_buffer(false);
}

void AudioTXProcessor::replay_config(const ReplayConfigMessage& message) {
    if (message.config) {
        stream = std::make_unique<StreamOutput>(message.config);
        reset_audio();

        // Tell application that the buffers and FIFO pointers are ready, prefill
        shared_memory.application_queue.push(sig_message);
    } else {
        stream.reset();
    }
}

void AudioTXProcessor::sample_rate_config(const SampleRateConfigMessage& message) {
    resample_inc = (((uint64_t)message.sample_rate) << 16) / baseband_fs;  // 16.16 fixed point message.sample_rate
}

int main() {
    audio::dma::init_audio_out(audio_tx_dma_ring.data(), AUDIO_OUTPUT_BUFFER_SIZE);

    EventDispatcher event_dispatcher{std::make_unique<AudioTXProcessor>()};
    event_dispatcher.run();
    return 0;
}
