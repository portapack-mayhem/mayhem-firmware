/*
 * satcore - framing and line coding for Satellite TX. No Mayhem includes.
 *
 * external.ld places symbols by name, so everything in here has to stay inside
 * the ui::external_app::satellite_tx namespace to end up in the app's region.
 *
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#ifndef SATELLITE_TX_SATCORE_HPP
#define SATELLITE_TX_SATCORE_HPP

#include <cstdint>
#include <cstddef>

namespace ui::external_app::satellite_tx::satcore {

uint16_t crc_x25(const uint8_t* data, size_t len);

// AX.25 UI frame
// dest(7) src(7) ctrl pid payload FCS(2). Flags and bit stuffing are added
// later by hdlc_encode(). Callsigns are C strings, cut or padded to 6 chars.
// Returns the frame length, 0 if it does not fit.
constexpr size_t ax25_ui_overhead = 18;

size_t ax25_ui_frame(
    const char* dst,
    uint8_t dst_ssid,
    const char* src,
    uint8_t src_ssid,
    const uint8_t* payload,
    size_t payload_len,
    uint8_t* out,
    size_t out_cap);

// HDLC bit stream
// Flags, stuffed frame (LSB first), flags. Then NRZ-I (a 0 toggles the line)
// and, for 9600 Bd style links, the G3RUH scrambler x^17 + x^12 + 1.
// Bits come out packed MSB first, which is how the baseband reads them.
struct HdlcConfig {
    uint16_t pre_flags;
    uint16_t post_flags;
    bool nrzi;
    bool g3ruh;
};

// Returns the bit count, 0 if it does not fit.
size_t hdlc_encode(
    const uint8_t* frame,
    size_t frame_len,
    const HdlcConfig& cfg,
    uint8_t* out,
    size_t out_cap_bytes);

// Morse (CW ID)
// One bit per Morse unit, 1 = key down. Usual timing: dah = 3 units, 3 units
// between letters, 7 between words. Knows A-Z, 0-9 and / - . , ? =
// Everything else is treated as a space. Returns the unit count, 0 if it
// does not fit.
size_t morse_encode(const char* text, size_t text_len, uint8_t* out, size_t out_cap_bytes);

}  // namespace ui::external_app::satellite_tx::satcore

#endif  // SATELLITE_TX_SATCORE_HPP
