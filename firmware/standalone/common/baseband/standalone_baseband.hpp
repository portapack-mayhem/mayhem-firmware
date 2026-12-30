/*
 * Copyright (C) 2026 PortaPack Mayhem Contributors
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

#ifndef __STANDALONE_BASEBAND_H__
#define __STANDALONE_BASEBAND_H__

#include <cstddef>
#include <cstdint>

#include "baseband.hpp"
#include "dsp_types.hpp"
#include "standalone_baseband_abi.hpp"

namespace standalone_bb {

// Returns the control bridge injected by the M0 firmware before M4 reset.
standalone_baseband_bridge_t* bridge();

// Returns the application-owned shared IPC buffer cast to the project's private struct.
template <typename T>
inline T* ipc() {
    auto* b = bridge();
    if (!b || !b->user_ipc || b->user_ipc_size < sizeof(T)) {
        return nullptr;
    }
    return reinterpret_cast<T*>(b->user_ipc);
}

// Raises an M4 -> M0 interrupt so the standalone app receives STANDALONE_EVENT_BASEBAND.
void signal_host();

// True once the host has requested baseband shutdown.
bool should_stop();

// Base interface for a standalone M4 baseband processor.
class Processor {
   public:
    virtual ~Processor() = default;

    // Called from the high-priority baseband DMA thread for each 2048-sample IQ block
    // when SGPIO/DMA streaming is enabled.
    virtual void execute(const buffer_c8_t& buffer) { (void)buffer; }

    // Called on the M4 main thread whenever the M0 standalone app calls api->baseband_signal().
    virtual void on_signal() {}
};

// Runs the standalone baseband lifecycle:
//   - optionally starts SGPIO + GPDMA IQ streaming (8192-sample ring, 4 x 2048 transfers),
//   - enables M0 -> M4 signaling and marks bridge status READY,
//   - dispatches on_signal() until shutdown_requested is set,
//   - stops DMA/SGPIO cleanly and returns (CRT0 _default_exit marks STOPPED and halts M4).
void run(
    Processor& processor,
    baseband::Direction direction = baseband::Direction::Receive,
    uint32_t sampling_rate = 0,
    bool enable_sgpio_dma = true);

// Updates the sampling_rate metadata attached to IQ buffers passed to execute().
void set_sampling_rate(uint32_t sampling_rate);

// Returns the number of missed DMA buffers since streaming started.
uint32_t missed_buffers();

}  // namespace standalone_bb

#endif /* __STANDALONE_BASEBAND_H__ */
