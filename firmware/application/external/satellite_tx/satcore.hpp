/*
 * satcore - framing, coding and link arithmetic for Satellite TX. No Mayhem
 * includes, so it also builds on a PC.
 *
 * external.ld places symbols by name, so everything in here has to stay inside
 * the ui::external_app::satellite_tx namespace to end up in the app's region.
 *
 * All framers write a packed bit stream, MSB first, which is how the baseband
 * reads it, and return the number of bits; 0 means it does not fit. Nothing is
 * ever written past out_cap.
 *
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#ifndef SATELLITE_TX_SATCORE_HPP
#define SATELLITE_TX_SATCORE_HPP

#include "satellite_tx_types.hpp"

#include <cstdint>
#include <cstddef>

namespace ui::external_app::satellite_tx::satcore {

using Mod = ::satellite_tx::Mod;
using Shape = ::satellite_tx::Shape;

// Link: what the baseband is told, and what it will accept

struct Link {
    Mod mod;
    Shape shape;
    uint32_t rate;       // channel symbol rate; with Manchester the bit rate
    uint32_t deviation;  // Hz, or mrad for PM
    uint8_t flags;       // ::satellite_tx::flag
    bool doppler = false;
};

enum class LinkError : uint8_t {
    None = 0,
    BadMod,
    BadShape,
    RateLow,
    RateHigh,
    BadDeviation,
    BadFlags,
};

// Same rules as SatelliteTxProcessor::accept(): change both together.
LinkError check_link(const Link& link);
uint8_t bits_per_symbol(Mod mod);
uint32_t occupied_bw_hz(const Link& link);
// Burst length as the baseband plays it, rounded up to whole ms.
// The passes after the first start at bit repeat_from.
uint32_t airtime_ms(const Link& link, uint32_t stream_bits, uint32_t repeat, uint32_t repeat_from = 0);

// Checksums and codes

uint16_t crc_x25(const uint8_t* data, size_t len);      // AX.25 FCS
uint16_t crc16_ccitt(const uint8_t* data, size_t len);  // CCSDS FECF: init FFFF, poly 1021, MSB first

// CCSDS pseudo-randomizer x^8 + x^7 + x^5 + x^3 + 1, all ones at the start,
// XORed onto data (FF 48 0E C0 9A ...).
void ccsds_randomize(uint8_t* data, size_t len);

// RS(255,223) E=16 as in CCSDS 131.0-B: field x^8+x^7+x^2+x+1, generator
// roots alpha^(11j), j = 112..143. block holds data_len (<= 223) bytes and
// gets 32 parity bytes appended (a shortened code for data_len < 223).
// dual_basis = CCSDS Berlekamp representation, else the conventional one.
void rs_encode(uint8_t* block, size_t data_len, bool dual_basis);

// Framings

enum class Framing : uint8_t {
    Raw = 0,
    Prbs9,
    Prbs15,
    Prbs23,
    Ax25,
    CcsdsTm,
    RemovedTc,     // CCSDS TC and AX100 did not fit; the slots keep Morse
    RemovedAx100,  // and Carrier at the numbers old settings files have
    Morse,
    Carrier,
    COUNT
};

enum class Coding : uint8_t {
    None = 0,
    Crc,     // CCSDS TM: FECF only
    Rs,      // RS(255,223)
    Conv,    // convolutional, done by the baseband
    RsConv,  // both
    COUNT
};

enum class Crc : uint8_t {
    None = 0,
    Ccitt,  // CRC-16/CCITT-FALSE, MSB first (CCSDS FECF)
    X25,    // CRC-16/X.25, LSB first (AX.25 FCS)
    Crc32,  // CRC-32/IEEE, LSB first
    COUNT
};

enum class Scrambler : uint8_t {
    None = 0,
    Ccsds,  // CCSDS randomizer, h(x) = x^8 + x^7 + x^5 + x^3 + 1
    G3ruh,  // x^17 + x^12 + 1, self-synchronising
    COUNT
};

// Everything the Data frame screen can change. standard_frame() gives the
// values that reproduce the standard frame of a framing.
struct FrameParams {
    uint8_t preamble;  // bytes of pattern before the first sync word; AX.25: before the first flag
    uint8_t pattern;   // 0x7E on AX.25 = HDLC flags
    Crc crc;
    bool wrong_crc;     // the CRC value goes out inverted
    bool lsb_first;     // frame bytes go out LSB first (AX.25 standard)
    uint8_t sync_bits;  // 0, 8, 16, 24 or 32; not used on AX.25
    uint32_t sync;
    Scrambler scrambler;
    uint16_t scid;    // CCSDS
    uint8_t vcid;     // CCSDS
    uint8_t counter;  // CCSDS frame counters
    char dst[7];      // AX.25, up to 6 characters
    uint8_t dst_ssid;
    char src[7];
    uint8_t src_ssid;
};

// symbol_bits and conv pick the preamble pattern: 0x55 is one and the same point
// on 2 and 4 bit symbols (with conv only on 4), a bare carrier without symbol
// edges. Those get a pattern that moves.
FrameParams standard_frame(Framing framing, uint32_t rate, uint8_t symbol_bits = 1, bool conv = false);
// Fewest preamble bytes a receiver can use. AX.25 needs its opening flag. With
// G3RUH the descrambler loses the first 17 line bits of every pass (the
// scrambler starts again on each repeat), so the 4th flag is the first whole one.
uint8_t min_preamble(Framing framing, Scrambler scrambler);
size_t crc_length(Crc crc);
uint32_t crc32(const uint8_t* data, size_t len);
uint8_t reverse_bits(uint8_t b);

// Largest payload one frame carries; longer payloads get cut.
size_t payload_capacity(Framing framing, Coding coding, const FrameParams& fp);

// Bits at the start of the burst that sync depends on: preamble and the
// first sync word. Error injection leaves them alone.
uint32_t protected_bits(Framing framing, const FrameParams& fp);
// Where a repeat starts. CCSDS TM: behind the preamble, so that the frames are
// back-to-back CADUs as in CCSDS 131.0-B. AX.25 needs its flags between the
// frames, Raw repeats as built.
uint32_t repeat_from_bits(Framing framing, const FrameParams& fp);

// Builds the burst into out (MSB first) and returns its bit count, 0 if the
// payload is too long (or empty, for Raw) or the burst does not
// fit. work needs frame_work_size bytes. The order:
//   preamble, then header, payload, CRC, bit order, RS, scrambler, then
//   sync word and line format (HDLC for AX.25).
//
// CCSDS TM: transfer frame with header, data field and FECF; with RS the
//   frame is always 223 bytes, the data field filled with 0x55.
// AX.25: UI frame dest, src, ctrl, pid, payload, FCS, stuffed and NRZ-I
//   coded between flags; G3RUH runs over the line bits.
constexpr size_t frame_work_size = 512;
size_t build_frames(
    Framing framing,
    Coding coding,
    const FrameParams& fp,
    const uint8_t* payload,
    size_t len,
    uint8_t* work,
    uint8_t* out,
    size_t out_cap);

// Data frame profiles and what a receiver set up for the standard frame
// should make of the burst.
enum class Outcome : uint8_t {
    Decode = 0,
    Edge,
    Reject,
    RejectNoFec,
};

// Errors row: Off, N bits, Burst, BER 1e-4, BER 1e-3, BER 1e-2
constexpr uint8_t error_choices = 6;

// A profile is the standard frame plus these changes.
struct FrameProfile {
    char name[14];
    uint8_t errors;      // Errors row choice
    uint8_t error_bits;  // 0 = keep the default
    uint8_t changes;     // profile_* bits
};
constexpr uint8_t profile_invert = 0x01;
constexpr uint8_t profile_weak_sync = 0x02;  // shortest preamble
constexpr uint8_t profile_wrong_crc = 0x04;
constexpr uint8_t profile_wrong_sync = 0x08;
constexpr uint8_t profile_saved = 0x10;  // no red setting: may stay selected after a restart

constexpr uint8_t profile_count = 10;
extern const FrameProfile profiles[profile_count];

// TM with RS or Conv, Raw with Conv
bool has_fec(Framing framing, Coding coding);

// broken: wrong CRC or a sync word the receiver does not look for;
// nonstandard: any yellow setting.
//   Reject       broken, BER 1e-2
//   RejectNoFec  any bit error without FEC
//   Edge         burst, BER 1e-3, more than 8 flips, or nonstandard
//   Decode       everything else
Outcome expectation(bool fec, bool broken, uint8_t errors, uint8_t error_bits, bool nonstandard);

// Morse (CW ID)
// One bit per Morse unit, 1 = key down. Usual timing: dah = 3 units, 3 units
// between letters, 7 between words. Knows A-Z, 0-9 and / - . , ? =
// Everything else is treated as a space. Returns the unit count, 0 if it
// does not fit.
size_t morse_encode(const char* text, size_t text_len, uint8_t* out, size_t out_cap_bytes);

}  // namespace ui::external_app::satellite_tx::satcore

#endif  // SATELLITE_TX_SATCORE_HPP
