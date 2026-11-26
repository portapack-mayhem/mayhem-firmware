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

namespace {
// round(16384 * sin(2*pi*n/48)), n=0..47. Unsaturated signed 16-bit PCM.
// One exact period at nominal 48 ksps; 96 bytes, no runtime trigonometry.
constexpr int16_t sine_1khz[48] = {
    0, 2139, 4240, 6270, 8192, 9974, 11585, 12998,
    14189, 15137, 15826, 16244, 16384, 16244, 15826, 15137,
    14189, 12998, 11585, 9974, 8192, 6270, 4240, 2139,
    0, -2139, -4240, -6270, -8192, -9974, -11585, -12998,
    -14189, -15137, -15826, -16244, -16384, -16244, -15826, -15137,
    -14189, -12998, -11585, -9974, -8192, -6270, -4240, -2139};
}  // namespace

AudioPlaybackProcessor::AudioPlaybackProcessor() {
    output_.start();  // Prime all four descriptors before EventDispatcher signals ready.
}

bool AudioPlaybackProcessor::fill(void* context, audio::sample_t* frames, size_t count) {
    auto& self = *static_cast<AudioPlaybackProcessor*>(context);
    for (size_t i = 0; i < count; ++i) {
        frames[i].left = frames[i].right = sine_1khz[self.phase_];
        if (++self.phase_ == 48) self.phase_ = 0;
    }
    return true;
}

int main() {
    EventDispatcher dispatcher{std::make_unique<AudioPlaybackProcessor>()};
    dispatcher.run();
    return 0;  // Processor destruction stops DMA, detaches notification and joins worker.
}
