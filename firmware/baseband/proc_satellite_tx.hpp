/*
 * Copyright (C) 2026 radon
 *
 * This file is part of PortaPack.
 * GPL-3.0-or-later
 *
 * Satellite TX modulator: FSK/MSK, GFSK/GMSK, AFSK, BPSK, QPSK, OQPSK and CW from
 * a bit buffer, at 2.28 Msps.
 *
 * The app puts up to 4096 bits (MSB first) into shared_memory.bb_data and sends
 * a SatelliteTxConfigureMessage. The bits go out `repeat` times, with TXProgress
 * on the way and silence after the end.
 *
 * Symbol timing comes from a 32-bit accumulator rather than a samples-per-bit
 * counter, so 9600 Bd is 9600 and not 2280000/237.
 *
 * PSK and CW move between symbols on a half cosine. GFSK/GMSK use a Gaussian
 * pulse from a table, plain FSK and MSK have no shaping.
 */

#ifndef __PROC_SATELLITE_TX_HPP__
#define __PROC_SATELLITE_TX_HPP__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "message.hpp"

#include <cstdint>

#define SATELLITE_TX_SAMPLERATE 2280000U

class SatelliteTxProcessor : public BasebandProcessor {
   public:
    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr uint32_t max_bits = 4096;  // bb_data is 512 bytes
    static constexpr int32_t amplitude = 120;
    static constexpr int32_t amplitude_iq = 85;  // per axis for QPSK: |I + jQ| = 120

    void configure(const SatelliteTxConfigureMessage& message);
    int8_t read_bit(uint32_t index) const;  // +1 / -1, or 0 after the end
    bool next_symbol();
    void finish();

    bool active{false};
    using Mod = SatelliteTxConfigureMessage::Mod;
    Mod mod{Mod::FSK};
    uint8_t bits_per_symbol{1};
    const int16_t* gauss{nullptr};

    uint32_t stream_length_bits{0};
    uint32_t progress_notice{0};
    uint32_t progress_count{0};
    uint32_t bit_index{0};     // index of the next bit to load
    uint16_t repeats_left{0};  // passes still to play after this one

    uint32_t symbol_clock{0};  // one symbol = 2^32
    uint32_t symbol_step{0};

    // +1/-1 for everything except CW, which uses 1/0
    int8_t level{1}, prev_level{1}, next_level{1};
    int8_t q_level{1}, q_prev{1}, q_next{1};
    bool q_switched{true};

    uint32_t phase{0};          // carrier phase, 2 pi = 2^32
    int32_t deviation_step{0};  // phase step per sample for +deviation

    uint32_t audio_phase{0};  // AFSK tone phase
    uint32_t mark_step{0};
    uint32_t space_step{0};

    TXProgressMessage txprogress_message{};

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{
        SATELLITE_TX_SAMPLERATE, this, baseband::Direction::Transmit};
};

#endif /*__PROC_SATELLITE_TX_HPP__*/
