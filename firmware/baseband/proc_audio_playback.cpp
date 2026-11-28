/*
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

#include "proc_audio_playback.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"
#include <new>

AudioPlaybackProcessor::AudioPlaybackProcessor() {
    new (shared_memory.bb_data.data) audio::playback::Diagnostics{};
}

void AudioPlaybackProcessor::on_message(const Message* message) {
    if (message->id == Message::ID::ReplayConfig) {
        output_.reset();  // Stop, detach and join before releasing StreamOutput.
        stream_.reset();
        config_ = static_cast<audio::playback::PcmReplayConfig*>(
            static_cast<const ReplayConfigMessage*>(message)->config);
        drain_ = {};
        if (config_) {
            new (shared_memory.bb_data.data) audio::playback::Diagnostics{};
            if (config_->read_size != 2048 || config_->buffer_count != 3 ||
                !audio::pcm::valid_format(config_->sample_rate, config_->bits_per_sample) ||
                !resampler_.reset(config_->sample_rate, config_->source_samples)) {
                config_->fault = uint32_t(audio::playback::Fault::Source);
                return;
            }
            stream_ = std::make_unique<StreamOutput>(config_);
        }
    } else if (message->id == Message::ID::FIFOData && config_ && stream_ && !output_) {
        output_ = std::make_unique<audio::playback::AudioPlaybackOutput>(fill, this);
        output_->start();  // Source prefilled; prime stopped DMA before starting.
        __DMB();
        config_->started = 1;
    }
}

bool AudioPlaybackProcessor::next_sample(int16_t& value) {
    uint8_t bytes[2];
    const size_t count = config_->bits_per_sample / 8;
    if (stream_->read(bytes, count) != count) return false;
    value = audio::pcm::decode(bytes, config_->bits_per_sample);
    return true;
}

bool AudioPlaybackProcessor::fill(void* context, audio::sample_t* frames, size_t count) {
    auto& self = *static_cast<AudioPlaybackProcessor*>(context);
    // Block k is first retired at completion k+1. One further complete 32-frame
    // block drains the <=16-frame combined DMA/I2S/shifter pipeline. This also
    // covers EOF in initial priming and a final partially populated descriptor.
    // Completion is checked by the worker; the validated DMA mechanism is intact.
    if (self.drain_.complete(audio::dma::sync_tx_status().completions, self.config_->producer_eof)) {
        __DMB();
        self.config_->playback_done = 1;
    }
    for (size_t i = 0; i < count; ++i) {
        int16_t sample = 0;
        auto result = self.resampler_.next(sample, [&self](int16_t& value) { return self.next_sample(value); });
        if (result == audio::pcm::Result::Starved) return false;  // Latches Source; never reuse stale PCM.
        frames[i].left = frames[i].right = sample;
    }
    self.config_->consumed_samples = self.resampler_.consumed();
    self.drain_.queued(!self.resampler_.remaining());
    return true;
}

int main() {
    EventDispatcher dispatcher{std::make_unique<AudioPlaybackProcessor>()};
    dispatcher.run();
    return 0;
}
