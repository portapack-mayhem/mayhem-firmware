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

#ifndef AUDIO_PLAYBACK_OUTPUT_HPP
#define AUDIO_PLAYBACK_OUTPUT_HPP

#include "audio_dma.hpp"
#include "ch.h"

namespace audio::playback {
// One instance owns TX. Fill is called only by this worker (and stopped priming).
// It must fill count stereo frames, in order, without blocking or allocation.
class AudioPlaybackOutput {
   public:
    using Fill = bool (*)(void*, sample_t*, size_t);
    AudioPlaybackOutput(Fill fill, void* context);
    ~AudioPlaybackOutput();
    AudioPlaybackOutput(const AudioPlaybackOutput&) = delete;
    AudioPlaybackOutput& operator=(const AudioPlaybackOutput&) = delete;
    void start();
    void stop();

   private:
    static msg_t thread_fn(void* context);
    static void notify(void* context);
    void run();
    void publish();
    uint32_t free_stack_bytes() const;
    Fill fill_;
    void* context_;
    BinarySemaphore semaphore_{};
    Thread* thread_{nullptr};
    bool stopping_{false};  // Read/written under the kernel lock.
    sample_t staging_[dma::sync_frames]{};
    Diagnostics diagnostics_{};
    systime_t last_publish_{0};
};
}  // namespace audio::playback
#endif
