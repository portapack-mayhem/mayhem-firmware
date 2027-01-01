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

#ifndef __I2CDEV_OPERACAKE_H__
#define __I2CDEV_OPERACAKE_H__

#include "i2cdevmanager.hpp"

#include <atomic>

namespace i2cdev {

/* The PCA9557 expander of an Opera Cake. Which antenna it selects, and when, is
 * up to operacake::OperaCakeManager. */
class I2cDev_OperaCake : public I2cDev {
   public:
    /* What a board is set to when it is found, unless it is set up already: OE
     * high, A0 on A1, B0 on B1. */
    static constexpr uint8_t default_output = 0x86;
    static constexpr uint8_t fixed_bits = 0x83;  // OE and the LEDs, the same for all antennas

    /* Set by the OperaCakeManager while the radio is sending. A board that has to be
     * set up is left alone then: default_output may be the receive antenna. */
    static std::atomic<bool> transmitting;

    /* One bit for each address where a board was set up since the start. */
    static std::atomic<uint8_t> known_boards;

    bool init(uint8_t addr_) override;

    /* Checks that the board is still there: nothing else talks to it as long as
     * the antenna stays the same. */
    void update() override;

    bool write_output(uint8_t value);

    /* The output register, and the levels its pins really have. */
    bool read_pins(uint8_t& output, uint8_t& input);

    /* False if the pins are inputs, as after a power loss, or on an I2C failure. */
    bool is_set_up();

    /* Differs each time a board is found, never 0. The antenna of a board found
     * again is not known. */
    uint32_t serial() const { return serial_; }

   private:
    static constexpr uint8_t reg_input = 0x00;
    static constexpr uint8_t reg_output = 0x01;
    static constexpr uint8_t reg_polarity = 0x02;
    static constexpr uint8_t reg_config = 0x03;

    static uint32_t last_serial;

    bool set_up(uint8_t wanted, bool& matches);

    bool read_register(uint8_t reg, uint8_t& value);

    uint32_t serial_ = 0;
};

} /* namespace i2cdev */

#endif /*__I2CDEV_OPERACAKE_H__*/
