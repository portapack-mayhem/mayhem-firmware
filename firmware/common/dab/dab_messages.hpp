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

/* The DAB receiver's messages. Their IDs are in message.hpp with every other
 * image's; the structs live here, with the only two sides that use them. */

#ifndef __DAB_MESSAGES_H__
#define __DAB_MESSAGES_H__

#include "message.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

/* DAB/DAB+ receiver messages. The M4 runs demodulation, FEC and the codec; the
 * M0 runs FIG parsing, the service database and the UI. Only control, FIB and
 * PAD bytes and status cross; PCM stays on the M4. Over the 2 KB queue, FIBs
 * are 12 x 32 bytes per 96 ms frame (~4 kB/s) and PAD a few kB/s. */

/* size_cu 0 means FIC only: acquire and decode the ensemble, no audio. */
struct DabConfigureMessage : public Message {
    constexpr DabConfigureMessage(
        uint16_t start_cu,
        uint16_t size_cu,
        uint8_t protection_level,
        bool protection_option_b,
        bool is_dab_plus,
        uint32_t carrier_hz,
        bool restart = false)
        : Message(Message::ID::DabConfigure),
          start_cu(start_cu),
          size_cu(size_cu),
          protection_level(protection_level),
          protection_option_b(protection_option_b),
          is_dab_plus(is_dab_plus),
          restart(restart),
          carrier_hz(carrier_hz) {
    }

    uint16_t start_cu;
    uint16_t size_cu;
    uint8_t protection_level;
    bool protection_option_b;
    bool is_dab_plus;
    /* Re-acquire from a null hunt: the block was retuned or the lock is lost. */
    bool restart;
    /* Block centre, 0 if unknown. One crystal clocks tuner and sampler, so the
     * measured carrier offset as a fraction of this is the sample clock's. */
    uint32_t carrier_hz;
};

/* A FIB that passed its CRC. */
struct DabFibMessage : public Message {
    constexpr DabFibMessage(const uint8_t* bytes)
        : Message(Message::ID::DabFib),
          payload{} {
        for (size_t i = 0; i < 32; i++)
            payload[i] = bytes[i];
    }

    std::array<uint8_t, 32> payload;
};

/* Lifted out before decoding, so DLS and slideshow survive when the codec
 * tier cannot play the audio. */
struct DabPadMessage : public Message {
    static constexpr size_t max_payload = 128;

    constexpr DabPadMessage(const uint8_t* bytes, uint8_t length)
        : Message(Message::ID::DabPad),
          length(length),
          payload{} {
        for (size_t i = 0; i < length && i < max_payload; i++)
            payload[i] = bytes[i];
    }

    uint8_t length;
    std::array<uint8_t, max_payload> payload;
};

/* Once per 96 ms frame, and once a frame's worth of samples while hunting. */
struct DabStatusMessage : public Message {
    enum class Sync : uint8_t {
        Searching = 0,
        Locked = 2,
    };

    constexpr DabStatusMessage(
        Sync sync,
        uint8_t fib_errors,
        uint16_t constellation_r4,
        uint16_t null_dip_ratio,
        uint16_t msc_state,
        uint8_t units_decoded,
        uint8_t audio_dry)
        : Message(Message::ID::DabStatus),
          sync(sync),
          fib_errors(fib_errors),
          constellation_r4(constellation_r4),
          null_dip_ratio(null_dip_ratio),
          msc_state(msc_state),
          units_decoded(units_decoded),
          audio_dry(audio_dry) {}

    Sync sync;
    uint8_t fib_errors;         // failed FIBs out of the 12 in this frame
    uint16_t constellation_r4;  // FIC DQPSK tightness, thousandths: noise ~20, good 600+
    uint16_t null_dip_ratio;    // reference power over null power, (S+N)/N
    /* Bit 0 a subchannel runs, bit 1 DAB+, bit 2 its audio is a format the
     * decoder cannot play, bits 4-10 its size in CU, bits 11-15 its start /
     * 32: a change means a new station. */
    uint16_t msc_state;
    uint8_t units_decoded;  // audio units decoded since the last report
    uint8_t audio_dry;      // audio DMA transfers concealed since the last report
};

#endif /*__DAB_MESSAGES_H__*/
