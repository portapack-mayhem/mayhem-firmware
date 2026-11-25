/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#ifndef __CLOCK_MANAGER_H__
#define __CLOCK_MANAGER_H__

#include "string_format.hpp"
#include "ch.h"
#include "hal.h"

#include "i2c_pp.hpp"
#include "si5351.hpp"

#include "lpc43xx_cpp.hpp"
using namespace lpc43xx;

class ClockManager {
   public:
    enum ReferenceSource {
        Xtal,      /* 10 MHz crystal onboard the HackRF */
        PortaPack, /* 10 MHz TCXO on 20180820 and newer PortaPack revisions. */
        External,  /* HackRF external clock input SMA, or from PortaPack with TCXO feature. */
    };
    using ReferenceFrequency = uint32_t;

    typedef struct {
        ReferenceSource source;
        ReferenceFrequency frequency;
    } Reference;

    constexpr ClockManager(
        I2C& i2c0,
        si5351::Si5351& clock_generator)
        : i2c0(i2c0),
          clock_generator(clock_generator),
          reference({ReferenceSource::Xtal, 10000000}) {
    }

    void init_clock_generator();
    void shutdown();

    void start_audio_pll();
    void stop_audio_pll();

    void set_base_audio_clock_divider(const size_t divisor);

    void enable_codec_clocks();
    void disable_codec_clocks();

    void enable_if_clocks();
    void disable_if_clocks();

    void set_sampling_frequency(const uint32_t frequency);
#ifdef PRALINE
    // Select digital streaming timing independently of the analog RF direction.
    // If tx_timing is true, configure digital TX timing
    // without enabling analog RF transmission.
    void set_sampling_frequency(const uint32_t frequency, const bool tx_timing);
#endif

    uint32_t get_sampling_frequency() const {
        return _base_band_frequency;
    };

    void set_reference_ppb(const int32_t ppb);

#ifdef PRALINE

    enum class P1_Function {
        TriggerIn,     // CTRL2: L, CTRL1: L, CTRL0: L
        AuxClk1,       // CTRL2: L, CTRL1: L, CTRL0: H
        ClkIn,         // CTRL2: L, CTRL1: H, CTRL0: L
        TriggerOut,    // CTRL2: L, CTRL1: H, CTRL0: H
        P22_ClkIn,     // CTRL2: H, CTRL1: L, CTRL0: L
        P2_5,          // CTRL2: H, CTRL1: L, CTRL0: H
        NotConnected,  // CTRL2: H, CTRL1: H, CTRL0: L (NC)
        AuxClk2        // CTRL2: H, CTRL1: H, CTRL0: H
    };

    // Multiplexer 2 (P2) Functions - Based on P2_Control.csv
    enum class P2_Function {
        Clk3,       // CTRL1: L, CTRL0: X (Don't care)
        TriggerIn,  // CTRL1: H, CTRL0: L
        TriggerOut  // CTRL1: H, CTRL0: H
    };

    // Function declarations
    void set_p1_control(P1_Function func);
    void set_p2_control(P2_Function func);

    uint8_t get_resampling_n() const { return _resampling_n; }

    // Si5351 diagnostic methods
    uint8_t si5351_read_status() { return clock_generator.device_status(); }
    uint8_t si5351_read_register(uint8_t reg) { return clock_generator.read_register(reg); }
    void si5351_write_register(uint8_t reg, uint8_t value) { clock_generator.write_register(reg, value); }
#endif

    uint32_t get_frequency_monitor_measurement_in_hertz();

    Reference get_reference() const;
    std::string get_source();
    std::string get_freq();

    void enable_clock_output(bool enable);

    void portapack_tcxo_enable();
    void portapack_tcxo_disable();

#ifdef PRALINE
    /* What the codec is actually clocked at. BASE_AUDIO_CLK is IDIVD
     * (PLL0AUDIO divided as audio::set_rate() set it) and the I2S divides that
     * by 256, so fs = idivd * 25000 / 256; idivd/gp_clkin is immune to the
     * IRC's +-1.5%.
     *
     * Fields are raw FREQ_MON counts (cycles in 480 IRC cycles), so a ratio
     * quantises only once. The counter is in the CGU and needs no scheduling
     * or DMA memory. */
    struct AudioClockCounts {
        uint32_t gp_clkin;
        uint32_t pll0audio;
        uint32_t idivd;
        bool pll0audio_locked;
    };

    AudioClockCounts measure_audio_clock();
#endif

   private:
#ifdef PRALINE
    // CLKIN: datapath on A, system on B. XTAL: datapath on B, system on A.
    // Only the datapath PLL may be reset after a rate change.
    bool _datapath_pll_a{false};
#endif
    I2C& i2c0;
    si5351::Si5351& clock_generator;
    Reference reference;

    uint32_t _base_band_frequency{20000000};

    void set_gp_clkin_to_clkin_direct();

    void start_frequency_monitor_measurement(const cgu::CLK_SEL clk_sel);
    void wait_For_frequency_monitor_measurement_done();

    void set_m4_clock_to_irc();

    void set_m4_clock_to_pll1();

    uint32_t measure_gp_clkin_frequency();

    ReferenceSource detect_reference_source();
    Reference choose_reference();
    bool loss_of_signal();

#ifdef PRALINE
    uint8_t _resampling_n{0};  // Current decimation factor (log2)
#endif
};

#endif /*__CLOCK_MANAGER_H__*/
