/*
 * Copyright (C) 2026 radon
 *
 * This file is part of PortaPack.
 * GPL-3.0-or-later
 *
 * Satellite TX: numbers shared by the app (M0) and proc_satellite_tx (M4).
 * Only enums and constants in here, no code: an out-of-line function would
 * land outside the external app's memory region.
 */

#ifndef __SATELLITE_TX_TYPES_HPP__
#define __SATELLITE_TX_TYPES_HPP__

#include <cstdint>

namespace satellite_tx {

enum class Mod : uint8_t {
    FSK = 0,  // 2-FSK; MSK / GMSK when deviation = rate / 4
    AFSK,     // Bell 202 on FM: 1 = 1200 Hz, 0 = 2200 Hz
    BPSK,
    QPSK,  // first bit on I, second on Q
    OQPSK,
    PSK8,
    APSK16,
    QAM16,
    PM,  // phase modulation, deviation = index in mrad
    CW,  // carrier on/off (Morse)
    COUNT
};

// Plain means rectangular for the FSK family and a half-cosine transition
// between symbols for everything else.
enum class Shape : uint8_t {
    Plain = 0,
    GaussBT05,
    GaussBT03,  // removed for space, like RRC020 and RRC050: refused; the
    RRC020,     // numbers stay because the settings file has them
    RRC035,
    RRC050,
    COUNT
};

namespace flag {
inline constexpr uint8_t diff = 0x01;        // NRZ-M on 1 bit/symbol, DQPSK on QPSK
inline constexpr uint8_t reserved = 0x02;    // refused (was pi/4-DQPSK)
inline constexpr uint8_t conv = 0x04;        // CCSDS r=1/2 K=7
inline constexpr uint8_t manchester = 0x08;  // bi-phase-L
inline constexpr uint8_t prbs9 = 0x10;
inline constexpr uint8_t prbs15 = 0x20;
inline constexpr uint8_t prbs23 = 0x40;
inline constexpr uint8_t prbs_mask = 0x70;
inline constexpr uint8_t invert = 0x80;  // whole channel stream, after the coder
}  // namespace flag

// Channel bit errors: after NRZ-M and the convolutional encoder, before
// Manchester and the mapper, so they test the receiver's FEC.
enum class ErrorMode : uint8_t {
    Off = 0,
    Bits,   // error_count flips at random places in the first pass
    Burst,  // error_count flips in a row at one random place in the first pass
    Ber,    // every bit flips with probability error_threshold / 2^32
    COUNT
};
inline constexpr uint8_t max_error_count = 64;

// Limits that both sides enforce. Rates are channel symbol rates; with
// Manchester the doubled rate is what is checked.
inline constexpr uint32_t max_linear_rate = 100000;  // PSK, APSK, QAM, PM
inline constexpr uint32_t max_fsk_rate = 200000;
inline constexpr uint32_t min_data_rate = 50;
inline constexpr uint32_t afsk_rate = 1200;
inline constexpr uint32_t min_cw_rate = 5;
inline constexpr uint32_t max_cw_rate = 50;
inline constexpr uint32_t max_fsk_deviation = 400000;
inline constexpr uint32_t max_afsk_deviation = 20000;
inline constexpr uint32_t min_pm_index = 100;  // mrad
inline constexpr uint32_t max_pm_index = 1500;
inline constexpr uint32_t max_buffer_bits = 4096;  // bb_data is 512 bytes
// longest burst, in the app and in the baseband
inline constexpr uint32_t max_airtime_s = 60;
inline constexpr uint32_t max_prbs_bits = 1u << 20;
inline constexpr uint32_t conv_tail_bits = 64;   // encoder input after a Conv stream: 8 zeros, 7 bytes of 0x55
inline constexpr uint32_t rrc_tail_symbols = 6;  // zero symbols that flush the RRC filter

// Doppler: the carrier starts doppler_offset_hz away and moves by
// doppler_drift_hz_s every second, burst or continuous, and stops at
// +-max_doppler_offset_hz. Only on the modulations that already turn a
// phase (FSK family, PM); not on CW and the linear ones.
inline constexpr int32_t max_doppler_offset_hz = 50000;
inline constexpr int32_t max_doppler_drift_hz_s = 2000;
inline constexpr uint16_t doppler_mods = 1 << (int)Mod::FSK | 1 << (int)Mod::AFSK | 1 << (int)Mod::PM;  // bit = Mod

// Continuous TX (CUSTOM region only, the app checks that): the same frame
// plays back to back until Stop, at most max_continuous_s. Doppler may then
// follow a LEO pass of pass_s seconds instead of offset + drift.
enum class TxMode : uint8_t {
    Burst = 0,
    Continuous,
};
inline constexpr uint32_t max_continuous_s = 900;
inline constexpr uint16_t min_pass_s = 60;
inline constexpr uint16_t max_pass_s = 900;

// M4 time. At 200 MHz and 2.28 MS/s there are 87.7 cycles per sample; the
// rule is 70 at most (80 %). A sample loop costs a fixed part, and the
// symbol fetch costs about symbol_cycles per symbol plus bit_cycles per bit.
// The RRC (60) and Gauss (52, 55 with Doppler) loops leave this many cycles
// per second for the fetch: rate x (symbol_cycles + bit_cycles x bits) must
// stay below. The other loops are cheap enough for every allowed rate.
inline constexpr uint32_t symbol_cycles = 120;
inline constexpr uint32_t bit_cycles = 115;
inline constexpr uint32_t rrc_fetch_cycles_s = 10 * 2280000;    // 70 - 60
inline constexpr uint32_t gauss_fetch_cycles_s = 15 * 2280000;  // 70 - 55

}  // namespace satellite_tx

#endif /*__SATELLITE_TX_TYPES_HPP__*/
