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

/* The DAB image's audio output: the codec pulls. The transfer-complete
 * interrupt asks the refill callback for every TX transfer freed since the
 * last one, oldest first, so each is written once and in order whatever the
 * decoder is doing (DAB-IMPL 6.93). The image owns the TX channel whole:
 * storage, transfers and handler; audio_dma.cpp only for its types and
 * disable(). */

#ifndef __DAB_AUDIO_OUT_H__
#define __DAB_AUDIO_OUT_H__

#include "audio_dma.hpp"

#include <cstddef>

namespace dab::audio_out {

/* Interrupt context: keep it short. */
using refill_t = void (*)(audio::sample_t* p, size_t count);

/* In place of audio::dma::init_audio_out(). */
void init();
/* nullptr stops the calls. */
void set_refill(refill_t refill);

/* The transfer that has just finished, i.e. the newest writable one, when the
 * DMA's next transfer is `next_index`. */
constexpr size_t newest_free(size_t next_index, size_t mask) {
    return (next_index + mask - 1) & mask;
}

/* Transfers to refill, ending at newest_free(), after `last_refilled`. Only
 * next + 1 and next + 2 are writable (next may be in flight), so at most two,
 * and a missed interrupt replays stale transfers, never a torn one. Modulo
 * four, four missed completions (~2.7 ms masked) read as none. */
constexpr size_t refill_count(size_t next_index, size_t last_refilled, size_t mask) {
    const size_t behind = (newest_free(next_index, mask) - last_refilled) & mask;
    return behind > 2 ? 2 : behind;
}

} /* namespace dab::audio_out */

#endif /*__DAB_AUDIO_OUT_H__*/
