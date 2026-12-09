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

#include "dab_audio_out.hpp"

#include "gpdma.hpp"
#include "portapack_dma.hpp"

#include <array>
#include <cstdint>

namespace dab::audio_out {

namespace {

/* init_audio_out()'s contract: four transfers of 32 or 64 frames, in order. */
constexpr size_t kTransfers = 4;
constexpr size_t kMask = kTransfers - 1;
constexpr size_t kFrames = 32;

alignas(4) std::array<audio::sample_t, kTransfers * kFrames> storage;

constexpr auto& tx_channel = gpdma::channels[portapack::i2s0_tx_gpdma_channel_number];

volatile refill_t refill_fn = nullptr;
size_t last_refilled = 0;

/* The transfer the DMA loads next, from its LLI register. */
size_t next_index() {
    const auto lli = reinterpret_cast<uintptr_t>(tx_channel.next_lli()) & ~uintptr_t{3};
    const uint32_t src = reinterpret_cast<const gpdma::channel::LLI*>(lli)->srcaddr;
    return ((src - reinterpret_cast<uint32_t>(storage.data())) / (kFrames * sizeof(audio::sample_t))) & kMask;
}

/* Replaces audio_dma.cpp's handler, which only feeds tx_empty_buffer() and
 * the beep; this image uses neither. */
void tx_complete() {
    const refill_t refill = refill_fn;
    if (refill == nullptr)
        return;
    const size_t next = next_index();
    const size_t newest = newest_free(next, kMask);
    for (size_t i = refill_count(next, last_refilled, kMask); i > 0; i--)
        refill(&storage[((newest + kTransfers + 1 - i) & kMask) * kFrames], kFrames);
    last_refilled = newest;
}

void tx_error() {
    audio::dma::disable();
}

}  // namespace

void init() {
    audio::dma::init_audio_out(storage.data(), kFrames);
    tx_channel.set_handlers(tx_complete, tx_error);
}

void set_refill(refill_t refill) {
    /* Start one behind the free transfer, so the first interrupt fills it and
     * the one just freed (both idle), never one in flight. The barrier orders
     * the store to last_refilled before the callback is published. */
    refill_fn = nullptr;
    last_refilled = (newest_free(next_index(), kMask) - 1) & kMask;
    __asm__ volatile("" ::: "memory");
    refill_fn = refill;
}

} /* namespace dab::audio_out */
