/*
 * Copyright (C) 2026 radon
 *
 * This file is part of PortaPack.
 * GPL-3.0-or-later
 *
 * Satellite TX modulator at 2.28 Msps: FSK/MSK, GFSK/GMSK, AFSK,
 * BPSK, QPSK, DQPSK, OQPSK, 8PSK, 16APSK, 16QAM, PCM/PM and CW, with an
 * optional Doppler offset and drift, or a LEO pass in continuous mode.
 *
 * Bits come from shared_memory.bb_data (up to 4096, MSB first) or from a
 * PRBS generator, and go through
 *   source -> convolutional code -> NRZ-M -> Manchester -> symbol mapper
 * with each stage optional. The stream goes out `repeat` times, with
 * TXProgress on the way and silence after the end. In continuous mode the
 * same stream goes out until a stop message or 15 minutes.
 *
 * Symbol timing comes from a 32-bit accumulator rather than a samples-per-bit
 * counter, so 9600 Bd is 9600 and not 2280000/237.
 *
 * Shaping: half-cosine transitions between symbols for PSK, QAM, PM and CW,
 * a Gaussian frequency pulse for GFSK, or root raised cosine for the linear
 * modulations. The RRC filter runs at a quarter of the output rate, the
 * samples in between are a straight line.
 *
 * Constellations (index = symbol bits, first bit is the MSB):
 *   BPSK    1 = +I
 *   QPSK    first bit on I, second on Q, 1 = positive
 *   DQPSK   phase step 00 = 0, 01 = +90, 11 = 180, 10 = -90 degrees
 *   8PSK, 16APSK  DVB-S2 (EN 302 307-1 figures 10 and 11)
 *   16QAM   Gray per axis, bits 0-1 on I, bits 2-3 on Q, see the points header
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
    using Mod = satellite_tx::Mod;
    using Shape = satellite_tx::Shape;

    struct Symbol {
        int8_t i;  // level for FSK, AFSK, PM and CW
        int8_t q;
    };

    // one sample loop per kind of output
    enum class Path : uint8_t {
        Fsk,
        Gauss,
        Afsk,
        Smooth,        // half-cosine on I and Q
        SmoothOffset,  // OQPSK, Q half a symbol late
        Rrc,
        Pm,
    };

    static constexpr uint32_t history_size = 7;  // RRC span + 1 for the OQPSK offset

    void configure(const SatelliteTxConfigureMessage& message);
    bool accept(const SatelliteTxConfigureMessage& message) const;
    int source_bit();  // 0/1, -1 at the end of the last pass
    int coded_bit();
    int line_bit();
    int error_bit();
    bool fetch(Symbol& symbol);
    bool next_symbol();
    void finish();
    bool push_progress();
    void doppler_buffer(size_t count);

    size_t run_fsk(const buffer_c8_t& buffer, size_t i);
    size_t run_gauss(const buffer_c8_t& buffer, size_t i);
    size_t run_afsk(const buffer_c8_t& buffer, size_t i);
    size_t run_smooth(const buffer_c8_t& buffer, size_t i);
    size_t run_smooth_offset(const buffer_c8_t& buffer, size_t i);
    size_t run_rrc(const buffer_c8_t& buffer, size_t i);
    size_t run_pm(const buffer_c8_t& buffer, size_t i);

    bool active{false};
    bool done_pending{false};  // a TXProgress to send: the start, or one the queue had no room for
    bool continuous{false};
    uint32_t samples_sent{0};  // continuous: for the 15 min cap and the pass
    Mod mod{Mod::FSK};
    Path path{Path::Fsk};
    uint8_t bits_per_symbol{1};
    const int8_t (*points)[2]{nullptr};
    const int16_t* gauss{nullptr};
    const int16_t* rrc{nullptr};

    // bit pipeline
    uint32_t stream_length_bits{0};
    uint32_t bit_index{0};     // next source bit in the stream
    uint32_t repeat_from{0};   // where the passes after the first start
    uint16_t repeats_left{0};  // passes still to play after this one
    uint32_t prbs_state{0};
    uint8_t prbs_top{0};  // x^top + x^tap + 1, 0 = read the buffer
    uint8_t prbs_tap{0};
    bool conv{false};
    bool nrzm{false};
    bool manchester{false};
    bool dqpsk{false};
    uint8_t conv_register{0};
    int8_t conv_second{-1};        // second coded bit, waiting
    uint8_t conv_tail_left{0};     // flush bits still to send after the stream
    int8_t manchester_second{-1};  // second half of the bi-phase bit
    uint8_t nrzm_level{0};
    uint8_t dqpsk_phase{0};  // index into ang8

    // channel bit errors, see satellite_tx::ErrorMode
    bool invert{false};
    satellite_tx::ErrorMode error_mode{satellite_tx::ErrorMode::Off};
    uint8_t error_count{0};
    uint32_t error_threshold{0};
    uint32_t error_rand{1};    // xorshift32
    uint32_t protect_bits{0};  // source bits per pass
    uint32_t error_span{0};    // channel bits of the first pass that may get errors
    uint32_t error_seen{0};
    uint32_t error_left{0};
    uint32_t error_start{0};  // burst
    uint32_t error_flips{0};

    uint32_t progress_notice{0};
    uint32_t progress_count{0};

    // symbols
    Symbol prev{}, cur{}, next{};
    bool next_valid{false};
    uint8_t tail_left{0};
    uint32_t symbol_clock{0};  // one symbol = 2^32
    uint32_t symbol_step{0};

    // OQPSK, half-cosine
    int8_t q_level{0}, q_prev{0}, q_next{0};
    bool q_switched{true};

    // RRC
    int8_t hist_i[history_size]{};
    int8_t hist_q[history_size]{};
    bool offset_q{false};
    uint8_t sub_sample{0};
    int32_t acc_i{0}, acc_q{0};  // 4 x the last output
    int32_t step_i{0}, step_q{0};

    // FSK, AFSK, PM
    uint32_t phase{0};          // carrier phase, 2 pi = 2^32
    int32_t deviation_step{0};  // phase step per sample for one unit of level
    uint32_t audio_phase{0};
    uint32_t mark_step{0};
    uint32_t space_step{0};
    int32_t pm_step{0};  // phase per unit of the modulating signal

    // Doppler: phase step per sample with 24 more bits below it, what it
    // moves by per sample, and the step used for the current buffer
    bool doppler{false};
    int64_t doppler_freq{0};
    int32_t doppler_rate{0};
    uint32_t doppler_step{0};
    // continuous: Doppler over a pass, 2^52 = the whole pass
    uint32_t pass_rate{0};  // per sample, 0 = no pass
    int32_t pass_peak{0};   // phase step at the peak offset

    TXProgressMessage txprogress_message{};

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{
        SATELLITE_TX_SAMPLERATE, this, baseband::Direction::Transmit};
};

#endif /*__PROC_SATELLITE_TX_HPP__*/
