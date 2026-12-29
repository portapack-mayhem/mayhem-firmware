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

/* Shared M17 v2.2.0 protocol constants, LSF TYPE bitfield helpers, and
 * META Text Data block encoding used by both the M0 UI and M4 baseband. */

#ifndef __M17_COMMON_H__
#define __M17_COMMON_H__

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace m17 {

// M17 protocol constants (v2.2.0)
constexpr size_t LSF_BYTES = 30;
constexpr size_t LSF_BODY_BYTES = 28;
constexpr size_t LSF_HEADER_BYTES = 14;  // DST(6) + SRC(6) + TYPE(2)
constexpr size_t CALLSIGN_BYTES = 6;
constexpr size_t CALLSIGN_MAX_LEN = 9;
constexpr size_t CALLSIGN_BUF_SIZE = CALLSIGN_MAX_LEN + 1;
constexpr uint32_t CALLSIGN_HASH_BASE_HI24 = 0xEE6B28u;  // 40^9 >> 24 (exact: 40^9 = 0xEE6B28000000)
constexpr uint32_t CALLSIGN_HASH_END_HI24 = 0xF46109u;   // (40^9 + 40^8) >> 24 (exact: 0xF46109000000)
constexpr size_t META_BYTES = 14;
constexpr size_t META_BLOCK_TEXT = 13;
constexpr size_t STREAM_C2_BYTES = 16;  // Two 20 ms Codec 2 3200 frames
constexpr size_t LICH_CHUNKS = 6;
constexpr size_t LICH_CHUNK_BYTES = 5;
constexpr uint8_t LICH_FULL_MASK = (1u << LICH_CHUNKS) - 1u;  // 0x3F
constexpr size_t LICH_SOFT_BITS = 96;
constexpr size_t CRC_BYTES = 2;
constexpr size_t PACKET_CHUNK_BYTES = 25;
constexpr size_t PACKET_MIN_BYTES = 1u + CRC_BYTES;
constexpr uint8_t PACKET_TRAILER_EOF = 0x80u;
constexpr uint8_t PACKET_TRAILER_FN_SHIFT = 2u;
constexpr uint8_t PACKET_TRAILER_FN_MASK = 0x1Fu;
constexpr size_t MAX_PACKET_PAYLOAD = 240u;
constexpr uint16_t FN_MASK = 0x7FFFu;
constexpr uint16_t FN_EOS = 0x8000;

// LSF TYPE bitfield helpers (16-bit big-endian at LSF[12..13])
// Bit 0: 0 = Packet, 1 = Stream
// Bits 2..1: 01 = Data, 10 = Voice (Codec2 3200), 11 = Voice+Data (Codec2 1600)
// Bits 10..7: CAN (0..15)
constexpr uint16_t TYPE_STREAM_BIT = 0x0001u;
constexpr uint16_t TYPE_STREAM_VOICE_3200 = 0x0005;  // Stream + Voice (3200)
constexpr uint16_t TYPE_PACKET_DATA = 0x0002;        // Packet + Data
constexpr uint16_t TYPE_ENCR_MASK = 0x0018u;         // Encryption type bits (4..3); 00 = None
constexpr uint16_t TYPE_VOICE_MODE_MASK = 0x001F;    // Stream bit + data type (2..1) + encryption type (4..3)
constexpr uint16_t TYPE_META_MODE_MASK = 0x0079;     // Stream bit + encryption type (4..3) + subtype (6..5)
constexpr uint16_t TYPE_CAN_SHIFT = 7;

// Packet mode protocol identifier for SMS
constexpr uint8_t PROTO_SMS = 0x05;

// Maximum SMS text length that fits in shared_memory.bb_data[30..511] and M17RxEventMessage
constexpr size_t MAX_SMS_TEXT = 200;

// Maximum M17 META Text Data length (4 blocks x 13 bytes per M17 spec)
constexpr size_t MAX_META_TEXT = 52;

// Encode one 14-byte M17 META Text Data block (1..4 blocks x 13 bytes, max 52 bytes).
// Control byte: upper nibble = length bitmap (0x1/0x3/0x7/0xF), lower nibble = 1 << block_idx.
// Unused trailing bytes are padded with ASCII spaces (0x20). Empty text writes 14 zero bytes.
inline uint8_t encode_meta_text_block(const char* text, size_t text_len, uint8_t block_idx, uint8_t out_meta[META_BYTES]) {
    if (!text || text_len == 0) {
        memset(out_meta, 0, META_BYTES);
        return 0;
    }
    if (text_len > MAX_META_TEXT) text_len = MAX_META_TEXT;
    const uint8_t n_blocks = static_cast<uint8_t>((text_len + META_BLOCK_TEXT - 1u) / META_BLOCK_TEXT);
    if (block_idx >= n_blocks) block_idx = 0;
    out_meta[0] = static_cast<uint8_t>((((1u << n_blocks) - 1u) << 4) | (1u << block_idx));
    memset(&out_meta[1], ' ', META_BLOCK_TEXT);
    const size_t off = static_cast<size_t>(block_idx) * META_BLOCK_TEXT;
    size_t chunk = text_len - off;
    if (chunk > META_BLOCK_TEXT) chunk = META_BLOCK_TEXT;
    memcpy(&out_meta[1], text + off, chunk);
    return n_blocks;
}

inline uint16_t lsf_type(const uint8_t lsf[LSF_HEADER_BYTES]) {
    return static_cast<uint16_t>((static_cast<uint16_t>(lsf[12]) << 8) | lsf[13]);
}

inline bool lsf_is_stream(const uint8_t lsf[LSF_HEADER_BYTES]) {
    return (lsf_type(lsf) & TYPE_STREAM_BIT) != 0;
}

inline uint8_t lsf_can(const uint8_t lsf[LSF_HEADER_BYTES]) {
    return static_cast<uint8_t>((lsf_type(lsf) >> TYPE_CAN_SHIFT) & 0x0Fu);
}

}  // namespace m17

#endif /* __M17_COMMON_H__ */
