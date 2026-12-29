/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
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

#include "portapack_shared_memory.hpp"
#include "proc_acars.hpp"
#include "dsp_fir_taps.hpp"
#include "audio_dma.hpp"

#include "event_m4.hpp"

#include <cmath>
#include <cstring>

#define SYN 0x16
#define SOH 0x01
#define STX 0x02
#define ETX 0x83
#define ETB 0x97
#define DLE 0x7f

static constexpr float kThreePiHalf = 4.71238898038f;  // 3*pi/2
static constexpr float kTwoPi = 6.28318530718f;

ACARSProcessor::ACARSProcessor() {
    audio::dma::init_audio_out();

    decim_0.configure(taps_11k0_decim_0.taps);
    decim_1.configure(taps_11k0_decim_1.taps);
    audio_output.configure(false);

    base_s = kTwoPi * CARRIER_HZ / INTRATE;
    build_matched_filter();
    update_nco_step();
    reset_acars();

    baseband_thread.start();
}

void ACARSProcessor::build_matched_filter() {
    // Half-cosine matched filter for the 600 Hz tone offset, one bit wide;
    // negatives clamped to zero (acarsdec msk.c). At exactly 16 samples/bit the
    // oversampled filter phase is constant, so the decimated taps are fixed.
    const float c = kTwoPi * HALF_SPACING_HZ / INTRATE;
    const float centre = (FLEN - 1) / 2.0f;
    for (int i = 0; i < FLEN; i++) {
        float t = std::cos(c * (i - centre));
        mf_taps[i] = (t < 0.0f) ? 0.0f : t;
    }
}

void ACARSProcessor::update_nco_step() {
    // Carrier NCO rotates by -(base_s + MskDf) per sample.
    const float w = base_s + MskDf;
    nco_step = std::complex<float>(std::cos(w), -std::sin(w));
}

void ACARSProcessor::execute(const buffer_c8_t& buffer) {
    /* 2.4576 MHz, 2048 samples */

    const auto decim_0_out = decim_0.execute(buffer, dst_buffer);
    const auto decim_1_out = decim_1.execute(decim_0_out, dst_buffer);
    const auto decimator_out = decim_1_out;

    /* 38.4 kHz, 32 samples */
    feed_channel_stats(decimator_out);

    auto audio = demod.execute(decimator_out, audio_buffer);
    audio_output.write(audio);

    for (size_t i = 0; i < audio.count; i++) {
        consume_sample(audio.p[i]);
    }
}

void ACARSProcessor::consume_sample(float in) {
    // DC blocker on the AM envelope.
    const float y = in - dc_x1 + 0.9995f * dc_y1;
    dc_x1 = in;
    dc_y1 = y;

    // Mix down to baseband with the carrier NCO (avoid libgcc __mulsc3).
    nco = {nco.real() * nco_step.real() - nco.imag() * nco_step.imag(),
           nco.real() * nco_step.imag() + nco.imag() * nco_step.real()};
    if (++renorm >= 1024) {
        renorm = 0;
        const float m = std::abs(nco);
        if (m > 0.0f) nco /= m;
    }
    inb[inb_idx] = y * nco;
    inb_idx = (inb_idx + 1) % FLEN;

    const float s_eff = base_s + MskDf;
    MskClk += s_eff;

    if (MskClk >= kThreePiHalf - s_eff * 0.5f) {
        // Matched filter over one bit of history.
        std::complex<float> v{0.0f, 0.0f};
        for (int j = 0; j < FLEN; j++) {
            v += mf_taps[j] * inb[(inb_idx + j) % FLEN];
        }

        const float lvl = std::abs(v);
        v /= (lvl + 1e-8f);
        MskLvlSum += lvl * lvl * 0.25f;

        // Phase-differential bit decision (acarsdec msk.c).
        MskS++;
        float vo, dphi;
        if (MskS & 1) {
            vo = v.imag();
            dphi = (vo >= 0.0f) ? -v.real() : v.real();
        } else {
            vo = v.real();
            dphi = (vo >= 0.0f) ? v.imag() : -v.imag();
        }
        const float bitval = (MskS & 2) ? -vo : vo;
        put_bit(bitval > 0.0f);

        // Carrier PLL.
        MskDf = PLLC * MskDf + (1.0f - PLLC) * PLLG * dphi;
        update_nco_step();

        MskClk -= kThreePiHalf;
    }
}

void ACARSProcessor::put_bit(bool bit) {
    outbits = (outbits >> 1) | (bit ? 0x80 : 0x00);
    if (--nbits <= 0) {
        process_byte(outbits);
    }
}

void ACARSProcessor::reset_acars() {
    curr_state = WSYN;
    nbits = 1;
    MskDf = 0.0f;
    message.msg_len = 0;
    parity_errors = 0;
}

void ACARSProcessor::push_frame() {
    message.state = 255;  // real payload, not a debug packet
    shared_memory.application_queue.push(message);
}

void ACARSProcessor::process_byte(uint8_t r) {
    switch (curr_state) {
        case WSYN:
            if (r == SYN) {
                curr_state = SYN2;
                nbits = 8;
            } else if (r == (uint8_t)~SYN) {
                MskS ^= 2;  // inverted signal, flip polarity
                curr_state = SYN2;
                nbits = 8;
            } else {
                nbits = 1;  // keep sliding one bit at a time
            }
            break;

        case SYN2:
            if (r == SYN) {
                curr_state = SOH1;
                nbits = 8;
            } else if (r == (uint8_t)~SYN) {
                MskS ^= 2;
                curr_state = SOH1;
                nbits = 8;
            } else {
                reset_acars();
            }
            break;

        case SOH1:
            if (r == SOH) {
                curr_state = TXT;
                message.msg_len = 0;
                parity_errors = 0;
                nbits = 8;
            } else {
                reset_acars();
            }
            break;

        case TXT:
            nbits = 8;
            message.message[message.msg_len++] = r;
            if (!ParityCheck::parity_check(r)) {
                parity_errors++;
                if (parity_errors > MAXPERR + 1) {
                    reset_acars();
                    break;
                }
            }
            if (r == ETX || r == ETB) {
                curr_state = CRC1;
                break;
            }
            if (message.msg_len > 240) {
                reset_acars();
                break;
            }
            if (message.msg_len > 20 && r == DLE) {
                // Fallback: no ETX seen, last bytes before DLE are the CRC.
                message.msg_len -= 3;
                message.crc[0] = message.message[message.msg_len];
                message.crc[1] = message.message[message.msg_len + 1];
                push_frame();
                reset_acars();
            }
            break;

        case CRC1:
            message.crc[0] = r;
            curr_state = CRC2;
            nbits = 8;
            break;

        case CRC2:
            message.crc[1] = r;
            push_frame();
            curr_state = ACARS_END;
            nbits = 8;
            break;

        case ACARS_END:
        default:
            reset_acars();
            break;
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<ACARSProcessor>()};
    event_dispatcher.run();
    return 0;
}
