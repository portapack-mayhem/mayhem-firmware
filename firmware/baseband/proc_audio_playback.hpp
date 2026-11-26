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

#ifndef PROC_AUDIO_PLAYBACK_HPP
#define PROC_AUDIO_PLAYBACK_HPP

#include "baseband_processor.hpp"
#include "audio_playback_output.hpp"

class AudioPlaybackProcessor : public BasebandProcessor {
   public:
    AudioPlaybackProcessor();
    void execute(const buffer_c8_t&) override {}  // No IQ execution or BasebandThread.

   private:
    static bool fill(void* context, audio::sample_t* frames, size_t count);
    uint32_t phase_{0};
    audio::playback::AudioPlaybackOutput output_{fill, this};
};
#endif
