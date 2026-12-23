/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
 * Copyright (C) 2014 zilog80
 * Copyright (C) 2024 Mark Thompson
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

/* Notes to self (or others, welcome !):
 * Sharebrained wrote in matched_filter.hpp that taps should be those of a complex low-pass filter combined with a complex sinusoid, so
 * that the filter shifts the spectrum where we want (signal of interest around 0Hz).
 *
 * In this baseband processor, after decim_0 and decim_1, the signal ends up being sampled at 38400Hz (2457600 / 8 / 8)
 * Since the applied shift in ui_sonde.cpp is -fs/4 = -2457600/4 = -614400Hz to avoid the DC spike, the FSK signal ends up being
 * shifted by 614400 / 8 / 8 = 9600Hz. So decim_1_out should look like this:
 *
 *   _______________|______/'\______
 * -C               A       B       C
 *
 * A is the DC spike at 0Hz
 * B is the FSK signal shifted right at 9600Hz
 * C is the bandwidth edge at 19200Hz
 *
 * Taps should be computed to shift the whole spectrum by -9600Hz ("left") so that it looks like this:
 *
 *   ______________/'\______________
 * -C               D               C
 *
 * Anything unwanted (like A) should have been filtered off
 * D is B around 0Hz now
 *
 * Then the clock_recovery function should be happy :)
 *
 * Mathworks.com says:
 * In the case of a single-rate FIR design, we simply multiply each set of coefficients by (aka 'heterodyne with') a complex exponential.
 *
 * Can SciPy's remez function be used for this ? See tools/firtest.py
 * GnuRadio's firdes only outputs an odd number of taps
 *
 * ---------------------------------------------------------------------
 *
 * Looking at the AIS baseband processor:
 *
 * Copied everything necessary to get decim_1_out (so same 8 * 8 = 64 decimation factor)
 * The samplerate is also the same (2457600)
 * After the matching filter, the data is decimated by 2 so the final samplerate for clock_recovery is 38400 / 2 = 19200Hz.
 * Like here, the shift used is fs/4, so decim_1_out should be looking similar.
 * The AIS signal deviates by 2400 (4800Hz signal width), the symbol rate is 9600.
 *
 * The matched filter's input samplerate is 38400Hz, to get a 9600Hz shift it must use 4 taps ?
 * To obtain unity gain, the sinusoid length must be / by the number of taps ?
 *
 * See ais_baseband.hpp
 *
 * */

#ifndef __PROC_SONDE_H__
#define __PROC_SONDE_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"
#include "proc_ais.hpp"

#include "channel_decimator.hpp"
#include "matched_filter.hpp"

#include "clock_recovery.hpp"
#include "symbol_coding.hpp"
#include "packet_builder.hpp"
#include "baseband_packet.hpp"

#include "message.hpp"
#include "portapack_shared_memory.hpp"

#include "buffer.hpp"

#include <cstdint>
#include <cstddef>
#include <bitset>

#define BEEP_MIN_DURATION 60
#define BEEP_DURATION_RANGE 100
#define BEEP_BASE_FREQ 400  // Lowest audible freq for some PortaPack speakers
#define BEEP_MAX_FREQ 8000  // Highest audible freq for some PortaPack speakers
#define BEEP_SIMPLE_FREQ 1000
#define RSSI_CEILING 1000
#define PROPORTIONAL_BEEP_THRES 0.8
#define RSSI_PITCH_WEIGHT (float(BEEP_MAX_FREQ - BEEP_BASE_FREQ) / RSSI_CEILING)
#define DEFAULT_AUDIO_SAMPLE_RATE 24000

// Vaisala RS41 matched filter: one 4800 bit/s symbol (8 samples at 38.4 kHz), half a 2400 Hz
// cycle for +/-2400 Hz GFSK deviation; gain 1/8.
constexpr std::array<std::complex<float>, 8> rs41_taps_38k4_8{{
    {0.12500000f, 0.00000000f},
    {0.11548494f, 0.04783543f},
    {0.08838835f, 0.08838835f},
    {0.04783543f, 0.11548494f},
    {0.00000000f, 0.12500000f},
    {-0.04783543f, 0.11548494f},
    {-0.08838835f, 0.08838835f},
    {-0.11548494f, 0.04783543f},
}};

// MRZ matched filter: one 2400 Hz cycle over 16 taps at 38.4 kHz, i.e. one 2400 chip/s
// chip; gain 1/16 (sinusoid / number of taps), as the AIS taps are scaled.
constexpr std::array<std::complex<float>, 16> mrz_taps_38k4_16{{
    {0.06250000f, 0.00000000f},
    {0.05774247f, 0.02391771f},
    {0.04419417f, 0.04419417f},
    {0.02391771f, 0.05774247f},
    {0.00000000f, 0.06250000f},
    {-0.02391771f, 0.05774247f},
    {-0.04419417f, 0.04419417f},
    {-0.05774247f, 0.02391771f},
    {-0.06250000f, 0.00000000f},
    {-0.05774247f, -0.02391771f},
    {-0.04419417f, -0.04419417f},
    {-0.02391771f, -0.05774247f},
    {0.00000000f, -0.06250000f},
    {0.02391771f, -0.05774247f},
    {0.04419417f, -0.04419417f},
    {0.05774247f, -0.02391771f},
}};

// iMS-100 matched filter: as the MRZ one, one 2400 chip/s chip over 16 taps, but tuned to the
// +/-3600 Hz deviation measured on a live iMS-100 (404.5 MHz): with the +/-2400 Hz taps no frame of
// that recording passed, and on simulated noisy signals these decode frames up to 500 Hz off tune.
constexpr std::array<std::complex<float>, 16> ims100_taps_38k4_16{{
    {0.06250000f, 0.00000000f},
    {0.05196685f, 0.03472314f},
    {0.02391771f, 0.05774247f},
    {-0.01219315f, 0.06129908f},
    {-0.04419417f, 0.04419417f},
    {-0.06129908f, 0.01219315f},
    {-0.05774247f, -0.02391771f},
    {-0.03472314f, -0.05196685f},
    {0.00000000f, -0.06250000f},
    {0.03472314f, -0.05196685f},
    {0.05774247f, -0.02391771f},
    {0.06129908f, 0.01219315f},
    {0.04419417f, 0.04419417f},
    {0.01219315f, 0.06129908f},
    {-0.02391771f, 0.05774247f},
    {-0.05196685f, 0.03472314f},
}};

// DFM matched filter: one 2500 chip/s chip over 16 taps, tuned to 2000 Hz. The DFM-17 sends GFSK of
// about +/-3000 Hz peak, but its Manchester chips rarely reach the peak: on the sigidwiki DFM-17 IQ
// recording with added noise these taps decode 86/88 frames at 8 dB SNR where the iMS-100 +/-3600 Hz
// taps decode none.
constexpr std::array<std::complex<float>, 16> dfm_taps_38k4_16{{
    {0.06250000f, 0.00000000f},
    {0.05918313f, 0.02008997f},
    {0.04958458f, 0.03804759f},
    {0.03472314f, 0.05196685f},
    {0.01617619f, 0.06037036f},
    {-0.00408770f, 0.06236618f},
    {-0.02391771f, 0.05774247f},
    {-0.04120911f, 0.04698999f},
    {-0.05412659f, 0.03125000f},
    {-0.06129908f, 0.01219315f},
    {-0.06196530f, -0.00815789f},
    {-0.05605455f, -0.02764304f},
    {-0.04419417f, -0.04419417f},
    {-0.02764304f, -0.05605455f},
    {-0.00815789f, -0.06196530f},
    {0.01219315f, -0.06129908f},
}};

class SondeProcessor : public BasebandProcessor {
   public:
    SondeProcessor();

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const msg);

   private:
    static constexpr size_t baseband_fs = 2457600;

    bool pitch_rssi_enabled{false};

    uint32_t last_rssi{0};
    uint32_t beep_freq{0};

    std::array<complex16_t, 512> dst{};
    const buffer_c16_t dst_buffer{
        dst.data(),
        dst.size()};

    dsp::decimate::FIRC8xR16x24FS4Decim8 decim_0{};
    dsp::decimate::FIRC16xR16x32Decim8 decim_1{};
    dsp::matched_filter::MatchedFilter mf{baseband::ais::square_taps_38k4_1t_p, 2};

    // Actually 4800bits/s but the Manchester coding doubles the symbol rate
    clock_recovery::ClockRecovery<clock_recovery::FixedErrorFilter> clock_recovery_fsk_9600{
        19200,
        9600,
        {0.0555f},
        [this](const float raw_symbol) {
            const uint_fast8_t sliced_symbol = (raw_symbol >= 0.0f) ? 1 : 0;
            this->packet_builder_fsk_9600_Meteomodem.execute(sliced_symbol);
        }};
    PacketBuilder<BitPattern, NeverMatch, FixedLength> packet_builder_fsk_9600_Meteomodem{
        {0b00110011001100110101100110110011, 32, 1},
        {},
        {88 * 2 * 8},
        [this](const baseband::Packet& packet) {
            const SondePacketMessage message{sonde::Packet::Type::Meteomodem_unknown, packet};
            shared_memory.application_queue.push(message);
        }};

    dsp::matched_filter::MatchedFilter mf_rs41{rs41_taps_38k4_8, 2};

    clock_recovery::ClockRecovery<clock_recovery::FixedErrorFilter> clock_recovery_fsk_4800{
        19200,
        4800,
        {0.0555f},
        [this](const float raw_symbol) {
            const uint_fast8_t sliced_symbol = (raw_symbol >= 0.0f) ? 1 : 0;
            this->packet_builder_fsk_4800_Vaisala.execute(sliced_symbol);
        }};
    // Sync on the full 64-bit RS41 header (0x10B6CA11229612F8, LSB-first on air), allowing 4 bit errors.
    // The 312 remaining bytes (2496 bits) of a standard 320-byte frame follow (bytes 0x08..0x13F).
    PacketBuilder<BitPattern, NeverMatch, FixedLength> packet_builder_fsk_4800_Vaisala{
        {0x086D53884469481FULL, 64, 4},
        {},
        {312 * 8},
        [this](const baseband::Packet& packet) {
            const SondePacketMessage message{sonde::Packet::Type::Vaisala_RS41_SG, packet};
            shared_memory.application_queue.push(message);
        }};

    // MRZ-N1 / MP3-H1 (Meteo-Radiy, 403 MHz, issue #3309): 1200 bit/s Manchester, so
    // 2400 chips/s. It gets its own matched filter, one chip long and tuned to +/-2400 Hz:
    // the shared 4-tap filter above spans a quarter of a chip, and on a recorded MP3-H1
    // it left about one data bit in ten wrong, against 64 of the 65 frames with this one.
    dsp::matched_filter::MatchedFilter mf_mrz{mrz_taps_38k4_16, 2};

    clock_recovery::ClockRecovery<clock_recovery::FixedErrorFilter> clock_recovery_fsk_2400{
        19200,
        2400,
        {0.0555f},
        [this](const float raw_symbol) {
            const uint_fast8_t sliced_symbol = (raw_symbol >= 0.0f) ? 1 : 0;
            this->packet_builder_fsk_2400_MRZ.execute(sliced_symbol);
        }};
    // Sync on the whole 44-chip header, "1001" x9 + "10101010", allowing one chip error: the
    // "1001" run alone also matches the AA AA that ends every frame, and a looser match
    // fires a chip early and loses the frame. 800 chips cover the rest of the 51-byte frame.
    // A shorter 752-chip payload, ending before the next frame's header, caught twice the
    // frames on a recording, but on a live sonde nothing was received with it any more.
    PacketBuilder<BitPattern, NeverMatch, FixedLength> packet_builder_fsk_2400_MRZ{
        {0b10011001100110011001100110011001100110101010ULL, 44, 1},
        {},
        {800},
        [this](const baseband::Packet& packet) {
            const SondePacketMessage message{sonde::Packet::Type::Meteoradiy_MRZ, packet};
            shared_memory.application_queue.push(message);
        }};

    // Meisei iMS-100 (after rs1729/RS demod/mod/meisei100mod.c): 1200 bit/s biphase-S, 2400 chips/s.
    dsp::matched_filter::MatchedFilter mf_ims100{ims100_taps_38k4_16, 2};

    clock_recovery::ClockRecovery<clock_recovery::FixedErrorFilter> clock_recovery_fsk_2400_iMS100{
        19200,
        2400,
        {0.0555f},
        [this](const float raw_symbol) {
            const uint_fast8_t sliced_symbol = (raw_symbol >= 0.0f) ? 1 : 0;
            this->packet_builder_fsk_2400_iMS100.execute(sliced_symbol);
        }};
    // Sync on the 48 chips of header 0x049DCE, sent inverted or not (biphase-S is differential),
    // allowing two chip errors; the 1152 chips after it are the rest of the 0.5 s frame:
    // 6 BCH blocks, header 0xFB6230, 6 more BCH blocks.
    PacketBuilder<BitPattern, NeverMatch, FixedLength> packet_builder_fsk_2400_iMS100{
        {0xAAB52B34CACDULL, 48, 2, true},
        {},
        {1152},
        [this](const baseband::Packet& packet) {
            const SondePacketMessage message{sonde::Packet::Type::Meisei_iMS100, packet};
            shared_memory.application_queue.push(message);
        }};

    // GRAW DFM-09 / DFM-17 (after rs1729/RS demod/mod/dfm09mod.c): 1250 bit/s Manchester, 2500 chips/s.
    // It shares the iMS-100 matched filter (one 2400/s chip long, +/-3600 Hz).
    dsp::matched_filter::MatchedFilter mf_dfm{dfm_taps_38k4_16, 2};

    clock_recovery::ClockRecovery<clock_recovery::FixedErrorFilter> clock_recovery_fsk_2500_DFM{
        19200,
        2500,
        {0.0555f},
        [this](const float raw_symbol) {
            const uint_fast8_t sliced_symbol = (raw_symbol >= 0.0f) ? 1 : 0;
            this->packet_builder_fsk_2500_DFM.execute(sliced_symbol);
            this->packet_builder_fsk_2500_DFM_inv.execute(sliced_symbol ^ 1);
        }};
    // Sync on the 32 chips of header 0x45CF, allowing two chip errors; the 528 chips after it are
    // the rest of the 280-bit frame. The polarity of the chips depends on the sonde and receiver,
    // and Manchester can't tell: a second builder takes the inverted chips, so every packet arrives
    // the right way up.
    PacketBuilder<BitPattern, NeverMatch, FixedLength> packet_builder_fsk_2500_DFM{
        {0b10011010100110010101101001010101, 32, 2},
        {},
        {528},
        [this](const baseband::Packet& packet) {
            const SondePacketMessage message{sonde::Packet::Type::Graw_DFM, packet};
            shared_memory.application_queue.push(message);
        }};
    PacketBuilder<BitPattern, NeverMatch, FixedLength> packet_builder_fsk_2500_DFM_inv{
        {0b10011010100110010101101001010101, 32, 2},
        {},
        {528},
        [this](const baseband::Packet& packet) {
            const SondePacketMessage message{sonde::Packet::Type::Graw_DFM, packet};
            shared_memory.application_queue.push(message);
        }};

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{
        baseband_fs, this, baseband::Direction::Receive, /*auto_start*/ false};
    RSSIThread rssi_thread{};

    void on_signal_message(const RequestSignalMessage& message);
    void on_beep_message(const AudioBeepMessage& message);
    void on_pitch_rssi_config(const PitchRSSIConfigureMessage& message);
};

#endif /*__PROC_ERT_H__*/
