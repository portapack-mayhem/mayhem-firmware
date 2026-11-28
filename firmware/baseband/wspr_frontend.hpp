/*
 * Copyright (C) 2026 Ivan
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

#ifndef __WSPR_FRONTEND_H__
#define __WSPR_FRONTEND_H__

#include "dsp_decimate.hpp"
#include "dsp_demodulate.hpp"
#include "dsp_fir_taps.hpp"
#include "dsp_types.hpp"

// WSPR RX frontend, 3.072 MHz c8 to 24 kHz real audio.
//
// This is the EXACT production chain, extracted from WSPRRxProcessor so the
// host harness executes the same code and taps the firmware runs. The chain:
//
//   decim_0  FIRC8xR16x24FS4Decim8  3.072 M -> 384 k, includes the fs/4 shift
//   decim_1  FIRC16xR16x32Decim8    384 k   -> 48 k
//   channel  FIRAndDecimateComplex   48 k   -> 24 k, real taps (anti-alias)
//   usb      FIRAndDecimateComplex   24 k   -> 24 k, complex USB taps
//   demod    demodulate::SSB         24 k   -> 24 k real (Re{z} / 32768)
//
namespace wspr {

// WSPR RX USB channel //////////////////////////////////////////////
//
// Complex USB filter for the WSPR RX frontend, applied at 24 kHz after the
// real 11k0 channel filter and before demodulate::SSB (real-part extraction).
// It makes the decoder path sideband-selective: the LSB image of a signal at
// -f is rejected instead of being folded onto +f by Re{}.
//
// Filter design:
//   fs = 24000, N = 64, real prototype low-pass fc = (1500+1800)/2 = 1650 Hz,
//   Hamming window, shifted by +1500 Hz -> complex passband 0..3000 Hz,
//   transition 300 Hz; taps normalized to passband gain 1.0 in Q16
//   (passband |H| = 65532/65536 = -0.001 dB), quantized to int16.
// Measured response (DFT of these exact int16 taps):
//   1400/1500/1600 Hz: 0.00 dB; image band -1400/-1500/-1600 Hz:
//   -60.8 / -67.5 / -55.9 dB; +3000 Hz: -3.0 dB, +3300 Hz: -10.6 dB,
//   +4000 Hz: -60.4 dB. The lower (negative) transition is wider: -500 Hz is
//   -20 dB and -1000 Hz is -61 dB; the WSPR LSB image (-1400..-1600) is in
//   the deep stopband. Peak tap 8770 (< 32767).
constexpr fir_taps_complex<64> taps_wspr_usb_24k{
    .low_frequency_normalized = 0,
    .high_frequency_normalized = 3000.0f / 24000.0f,
    .transition_normalized = 300.0f / 24000.0f,
    .taps = {{
        {45, 9},
        {27, 18},
        {6, 9},
        {-4, -18},
        {11, -55},
        {54, -80},
        {109, -73},
        {144, -29},
        {127, 25},
        {57, 38},
        {-21, -32},
        {-35, -178},
        {65, -329},
        {258, -386},
        {437, -292},
        {469, -93},
        {292, 58},
        {-14, -9},
        {-241, -360},
        {-173, -869},
        {250, -1256},
        {837, -1253},
        {1212, -810},
        {1028, -205},
        {235, 47},
        {-793, -530},
        {-1363, -2039},
        {-804, -4043},
        {1129, -5677},
        {4033, -6035},
        {6947, -4642},
        {8770, -1744},
        {8770, 1744},
        {6947, 4642},
        {4033, 6035},
        {1129, 5677},
        {-804, 4043},
        {-1363, 2039},
        {-793, 530},
        {235, -47},
        {1028, 205},
        {1212, 810},
        {837, 1253},
        {250, 1256},
        {-173, 869},
        {-241, 360},
        {-14, 9},
        {292, -58},
        {469, 93},
        {437, 292},
        {258, 386},
        {65, 329},
        {-35, 178},
        {-21, 32},
        {57, -38},
        {127, -25},
        {144, 29},
        {109, 73},
        {54, 80},
        {11, 55},
        {-4, 18},
        {6, -9},
        {27, -18},
        {45, -9},
}},
};

struct FrontendOutput {
    // 24 kHz real audio (headphone path, before the *2 gain/clip stage).
    buffer_f32_t audio;
    // 24 kHz complex channel after the USB filter, used for RSSI stats.
    // NOTE (T07): this is the POST-USB channel, so the M4 channel statistics
    // now see the sideband-selected signal instead of the pre-USB real-filter
    // output. The decoder path does not read these stats.
    buffer_c16_t channel;
};

class Frontend {
   public:

    /* Configure every stage once (constructor-time in firmware). Allocates
     * only inside FIRAndDecimateComplex::configure(), never per buffer. */
    void configure() {
        decim_0_.configure(taps_11k0_decim_0.taps);
        decim_1_.configure(taps_11k0_decim_1.taps);
        channel_filter_.configure(taps_11k0_channel.taps, 2);
        usb_filter_.configure(taps_wspr_usb_24k.taps, 1);
    }

    /* Drop the streaming history at a capture-session boundary. Taps are
     * kept; no allocation. */
    void reset() {
        decim_0_ = {};
        decim_0_.configure(taps_11k0_decim_0.taps);
        decim_1_ = {};
        decim_1_.configure(taps_11k0_decim_1.taps);

        // Replace the entire FIR history using the existing streaming API.
        // Keep input and output separate so the next flush still feeds zeros.
        alignas(uint32_t) complex16_t zeros[32]{};
        alignas(uint32_t) complex16_t discard[32];
        channel_filter_.execute({zeros, 32, 48000}, {discard, 32, 24000});
        usb_filter_.execute({zeros, 32, 24000}, {discard, 32, 24000});
        usb_filter_.execute({zeros, 32, 24000}, {discard, 32, 24000});
    }

    /* Process one production DMA block. `dst` is the shared in-place work
     * buffer the firmware already used; `audio_out` receives 24 kHz real
     * samples. The returned `channel` view points into `dst`. */
    FrontendOutput execute(
        const buffer_c8_t& in,
        const buffer_c16_t& dst,
        const buffer_f32_t& audio_out) {
        const auto decim_0_out = decim_0_.execute(in, dst);
        const auto decim_1_out = decim_1_.execute(decim_0_out, dst);
        const auto channel_out = channel_filter_.execute(decim_1_out, dst);
        const auto usb_out = usb_filter_.execute(channel_out, dst);
        const auto audio = demod_ssb_.execute(usb_out, audio_out);
        return {audio, usb_out};
    }

   private:
    dsp::decimate::FIRC8xR16x24FS4Decim8 decim_0_{};
    dsp::decimate::FIRC16xR16x32Decim8 decim_1_{};
    dsp::decimate::FIRAndDecimateComplex channel_filter_{};
    dsp::decimate::FIRAndDecimateComplex usb_filter_{};
    dsp::demodulate::SSB demod_ssb_{};
};

}  // namespace wspr

#endif  // __WSPR_FRONTEND_H__
