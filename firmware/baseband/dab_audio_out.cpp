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
#include "hal.h"
#include "portapack_dma.hpp"

#include <array>
#include <cstdint>

namespace dab::audio_out {

namespace {

constexpr size_t kTransfers = 4;
constexpr size_t kMask = kTransfers - 1;
constexpr size_t kFrames = 32;

/* What audio_dma.cpp's init_audio_out(storage, 32) programs, set up here so
 * the image links neither its handlers nor the beep: memory to the I2S0 TX
 * FIFO (DMA request 0xa), word wide, bursts of 32, an interrupt a transfer. */
constexpr uint32_t kTxRequest = 0xa;
constexpr gpdma::channel::Control kControl{
    .transfersize = gpdma::buffer_words(kFrames * sizeof(audio::sample_t), 4),
    .sbsize = 4,
    .dbsize = 4,
    .swidth = 2,
    .dwidth = 2,
    .s = 0,
    .d = 1,
    .si = 1,
    .di = 0,
    .prot1 = 0,
    .prot2 = 0,
    .prot3 = 0,
    .i = 1,
};
constexpr gpdma::channel::Config kConfig{
    .e = 0,
    .srcperipheral = kTxRequest,
    .destperipheral = kTxRequest,
    .flowcntrl = gpdma::FlowControl::MemoryToPeripheral_DMAControl,
    .ie = 1,
    .itc = 1,
    .l = 0,
    .a = 0,
    .h = 0,
};

alignas(4) std::array<audio::sample_t, kTransfers * kFrames> storage;
std::array<gpdma::channel::LLI, kTransfers> lli;

/* Its own object, not a reference into gpdma::channels: that table would be
 * copied into this translation unit's .rodata. */
constexpr gpdma::channel::Channel tx_channel{portapack::i2s0_tx_gpdma_channel_number};

volatile refill_t refill_fn = nullptr;
size_t last_refilled = 0;

/* The transfer the DMA loads next, from its LLI register. */
size_t next_index() {
    const auto next = reinterpret_cast<uintptr_t>(tx_channel.next_lli()) & ~uintptr_t{3};
    return ((next - reinterpret_cast<uintptr_t>(lli.data())) / sizeof(gpdma::channel::LLI)) & kMask;
}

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

}  // namespace

void init() {
    /* disable(), as audio_dma.cpp's own error handler: the shutdown links it. */
    tx_channel.set_handlers(tx_complete, audio::dma::disable);
    for (size_t i = 0; i < kTransfers; i++) {
        lli[i].srcaddr = reinterpret_cast<uint32_t>(&storage[i * kFrames]);
        lli[i].destaddr = reinterpret_cast<uint32_t>(&LPC_I2S0->TXFIFO);
        lli[i].lli = gpdma::channel::LLIPointer{.lm = 0, .r = 0, .lli = reinterpret_cast<uint32_t>(&lli[(i + 1) & kMask])};
        lli[i].control = kControl;
    }
    tx_channel.configure(lli[0], kConfig);
    tx_channel.enable();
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
