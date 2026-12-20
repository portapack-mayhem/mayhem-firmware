/*
 * satcore - see satcore.hpp.
 *
 * The whole app has to fit in 32k, so the CRC runs bit by bit, without a table.
 *
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#include "satcore.hpp"

namespace ui::external_app::satellite_tx::satcore {

// CRC-16/X.25, the AX.25 frame check sequence
uint16_t crc_x25(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
    }
    return crc ^ 0xFFFF;
}

// AX.25 UI
static void encode_callsign(const char* call, uint8_t ssid, uint8_t* out7, bool last) {
    bool ended = false;
    for (uint8_t i = 0; i < 6; i++) {
        char c = ' ';
        if (!ended) {
            if (call[i] == 0)
                ended = true;
            else
                c = call[i];
        }
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out7[i] = (uint8_t)((uint8_t)c << 1);
    }
    // 011SSSSx - the two reserved bits are sent as 1, x marks the last address
    out7[6] = (uint8_t)(0x60 | ((ssid & 0x0F) << 1) | (last ? 0x01 : 0x00));
}

size_t ax25_ui_frame(
    const char* dst,
    uint8_t dst_ssid,
    const char* src,
    uint8_t src_ssid,
    const uint8_t* payload,
    size_t payload_len,
    uint8_t* out,
    size_t out_cap) {
    if (out_cap < ax25_ui_overhead + payload_len) return 0;

    size_t n = 0;
    encode_callsign(dst, dst_ssid, &out[n], false);
    n += 7;
    encode_callsign(src, src_ssid, &out[n], true);  // last address field
    n += 7;

    out[n++] = 0x03;  // control: UI
    out[n++] = 0xF0;  // PID: no layer 3

    for (size_t i = 0; i < payload_len; i++) out[n++] = payload[i];

    const uint16_t fcs = crc_x25(out, n);
    out[n++] = (uint8_t)(fcs & 0xFF);  // low byte first
    out[n++] = (uint8_t)(fcs >> 8);
    return n;
}

// HDLC bit stream
namespace {
struct BitSink {
    uint8_t* out;
    size_t cap_bits;
    size_t n;
    uint32_t lfsr;
    uint8_t level;
    bool nrzi;
    bool g3ruh;
    bool overflow;

    void put(uint8_t bit) {
        if (nrzi) {
            if (!bit) level ^= 1;
            bit = level;
        }
        if (g3ruh) {
            bit = (uint8_t)((bit ^ (lfsr >> 16) ^ (lfsr >> 11)) & 1);
            lfsr = (lfsr << 1) | bit;
        }
        if (n >= cap_bits) {
            overflow = true;
            return;
        }
        const uint8_t mask = (uint8_t)(0x80 >> (n & 7));
        if (bit)
            out[n >> 3] |= mask;
        else
            out[n >> 3] &= (uint8_t)~mask;
        n++;
    }

    void put_flags(uint16_t count) {
        for (uint16_t f = 0; f < count; f++)
            for (uint8_t i = 0; i < 8; i++) put((0x7E >> i) & 1);
    }
};
}  // namespace

size_t hdlc_encode(
    const uint8_t* frame,
    size_t frame_len,
    const HdlcConfig& cfg,
    uint8_t* out,
    size_t out_cap_bytes) {
    BitSink sink{out, out_cap_bytes * 8, 0, 0, 0, cfg.nrzi, cfg.g3ruh, false};

    sink.put_flags(cfg.pre_flags);

    uint8_t ones = 0;
    for (size_t i = 0; i < frame_len; i++) {
        for (uint8_t b = 0; b < 8; b++) {
            const uint8_t bit = (frame[i] >> b) & 1;  // LSB first
            sink.put(bit);
            if (bit) {
                if (++ones == 5) {
                    sink.put(0);  // stuffed bit
                    ones = 0;
                }
            } else {
                ones = 0;
            }
        }
    }

    sink.put_flags(cfg.post_flags);
    return sink.overflow ? 0 : sink.n;
}

// Morse
// Codes are a leading 1 followed by the elements (0 dit, 1 dah), so the
// length comes for free: E = 0b10, A = 0b101, zero = 0b111111.
static uint8_t morse_code(char c) {
    static const uint8_t letters[26] = {
        5, 24, 26, 12, 2, 18, 14, 16, 4, 23, 13, 20, 7,
        6, 15, 22, 29, 10, 8, 3, 9, 17, 11, 25, 27, 28};
    static const uint8_t digits[10] = {63, 47, 39, 35, 33, 32, 48, 56, 60, 62};

    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    switch (c) {
        case '/':
            return 50;
        case '-':
            return 97;
        case '.':
            return 85;
        case ',':
            return 115;
        case '?':
            return 76;
        case '=':
            return 49;
        default:
            return 0;
    }
}

size_t morse_encode(const char* text, size_t text_len, uint8_t* out, size_t out_cap_bytes) {
    BitSink sink{out, out_cap_bytes * 8, 0, 0, 0, false, false, false};
    uint8_t gap = 0;  // units of silence owed before the next letter

    for (size_t i = 0; i < text_len; i++) {
        const uint8_t code = morse_code(text[i]);
        if (code == 0) {
            if (sink.n) gap = 7;
            continue;
        }
        for (; gap; gap--) sink.put(0);

        int8_t top = 7;
        while (!(code & (1u << top))) top--;
        for (int8_t b = (int8_t)(top - 1); b >= 0; b--) {
            const uint8_t units = (code & (1u << b)) ? 3 : 1;
            for (uint8_t u = 0; u < units; u++) sink.put(1);
            if (b) sink.put(0);
        }
        gap = 3;
    }

    // always end key-up; keep the word gap if the text ended with a space
    if (sink.n)
        for (uint8_t u = (gap == 7) ? 7 : 1; u; u--) sink.put(0);
    return sink.overflow ? 0 : sink.n;
}

}  // namespace ui::external_app::satellite_tx::satcore
