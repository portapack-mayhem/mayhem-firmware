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

#ifndef __STANDALONE_BASEBAND_ABI_H__
#define __STANDALONE_BASEBAND_ABI_H__

#include <cstddef>
#include <cstdint>

// Event bitmask values delivered to standalone_application_information_t::on_event
constexpr uint32_t STANDALONE_EVENT_FRAME_SYNC = (1U << 0);
constexpr uint32_t STANDALONE_EVENT_BASEBAND = (1U << 1);

// Standalone baseband image ABI (stored in reserved Cortex-M4 vector slots 0x1C..0x28).
// This lets a standalone baseband remain a plain objcopy raw binary with zero dependency
// on firmware/common/message.hpp or portapack_shared_memory.hpp.
constexpr uint32_t STANDALONE_BASEBAND_MAGIC = 0x50504242U;  // "PPBB"
constexpr uint32_t STANDALONE_BASEBAND_ABI_VERSION = 1U;
constexpr uint32_t STANDALONE_BASEBAND_MAGIC_VECTOR_OFFSET = 0x1CU;
constexpr uint32_t STANDALONE_BASEBAND_BRIDGE_VECTOR_OFFSET = 0x20U;
constexpr uint32_t STANDALONE_BASEBAND_RAM_SIZE_VECTOR_OFFSET = 0x24U;
constexpr uint32_t STANDALONE_BASEBAND_ABI_VECTOR_OFFSET = 0x28U;

enum standalone_baseband_status_t : uint32_t {
    STANDALONE_BB_BOOTING = 0,
    STANDALONE_BB_READY = 1,
    STANDALONE_BB_STOPPED = 2,
    STANDALONE_BB_FAULT = 3,
};

constexpr uint32_t STANDALONE_BOARD_FLAG_PRALINE = (1U << 0);

// Fixed, firmware-independent control bridge shared between the M0 loader and
// a standalone M4 baseband image. Before M4 reset is released, the M0 loader writes
// the address of this struct into m4_code + STANDALONE_BASEBAND_BRIDGE_VECTOR_OFFSET.
struct standalone_baseband_bridge_t {
    uint32_t magic;
    uint32_t abi_version;
    volatile uint32_t status;
    volatile uint32_t shutdown_requested;
    void* user_ipc;
    uint32_t user_ipc_size;
    uint32_t m4_ram_limit;
    uint32_t board_flags;
    char panic_msg[32];
};

enum standalone_radio_direction_t : uint8_t {
    STANDALONE_RADIO_RX = 0,
    STANDALONE_RADIO_TX = 1,
};

struct standalone_radio_config_t {
    uint64_t frequency_hz;
    uint32_t sample_rate_hz;
    uint32_t baseband_bandwidth_hz;
    uint8_t direction;     // standalone_radio_direction_t
    uint8_t rf_amp;        // 0 or 1
    int8_t lna_gain_db;    // RX: 0..40 step 8
    int8_t vga_gain_db;    // RX: 0..62 step 2
    int8_t tx_gain_db;     // TX: 0..47
    uint8_t antenna_bias;  // 0 or 1
    uint8_t reserved[2];
};

// Optional 16-byte trailer appended at the very end of a single-file .ppmp
// bundle that embeds a Cortex-M4 .ppbb image (works from SD card and I2C):
//   [0 .. app_size)                       M0 .ppmp image
//   [app_size .. bb_offset)               zero pad (128-byte aligned)
//   [bb_offset .. bb_offset + bb_size)    M4 .ppbb raw binary
//   [bb_offset + bb_size .. total - 16)   zero pad (total size 128-byte aligned)
//   [total - 16 .. total)                 standalone_bundle_trailer_t
constexpr uint32_t STANDALONE_BUNDLE_TRAILER_MAGIC = STANDALONE_BASEBAND_MAGIC;  // "PPBB"

struct standalone_bundle_trailer_t {
    uint32_t app_size;   // Exact M0 .ppmp size in bytes
    uint32_t bb_offset;  // Byte offset of embedded .ppbb (>= app_size, 4/128-byte aligned)
    uint32_t bb_size;    // Exact M4 .ppbb size in bytes
    uint32_t magic;      // STANDALONE_BUNDLE_TRAILER_MAGIC ("PPBB")
};

#endif /* __STANDALONE_BASEBAND_ABI_H__ */
