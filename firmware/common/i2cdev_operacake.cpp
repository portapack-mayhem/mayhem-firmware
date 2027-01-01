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

#include "i2cdev_operacake.hpp"

namespace i2cdev {

uint32_t I2cDev_OperaCake::last_serial = 0;
std::atomic<bool> I2cDev_OperaCake::transmitting{false};

bool I2cDev_OperaCake::init(uint8_t addr_) {
    /* The codec would take the writes below as register writes. */
    if (addr_ < I2CDEV_OPERACAKE_ADDR_FIRST || addr_ > I2CDEV_OPERACAKE_ADDR_LAST || addr_ == I2CDEV_OPERACAKE_ADDR_CODEC)
        return false;

    addr = addr_;
    model = I2CDEVMDL_OPERACAKE;
    query_interval = 1;
    timeout = MS2ST(100);

    /* A board that is still set up keeps its antenna: it may be in use for a
     * transmission, when a scan missed it for instance. */
    uint8_t output = 0;
    uint8_t config = 0xFF;
    if (!read_register(reg_output, output) || !read_register(reg_config, config))
        return false;
    const bool is_set_up = config == 0x00 && (output & fixed_bits) == (default_output & fixed_bits);
    if (!is_set_up && transmitting) {
        got_error();  // the next scan tries again
        return false;
    }
    const uint8_t wanted = is_set_up ? output : default_output;

    /* A board reads both registers back, another device hardly would. */
    if (!write_output(wanted) ||
        !write8_1(reg_config, 0x00) ||    // all pins are outputs
        !write8_1(reg_polarity, 0x00) ||  // for read_pins()
        !read_register(reg_output, output) ||
        !read_register(reg_config, config) ||
        output != wanted || config != 0x00)
        return false;

    serial_ = ++last_serial;
    return true;
}

/* A board that is gone is dropped after the usual number of errors. One that lost
 * its power for a moment has inputs only: it is dropped too, and gets its ports
 * back when it is found again. */
void I2cDev_OperaCake::update() {
    /* The device list is not locked here, and another thread may use the board. */
    I2CDevManager::with_device<I2cDev_OperaCake>(addr, model, [](I2cDev_OperaCake& device) {
        uint8_t config = 0;
        if (!device.read_register(reg_config, config))
            return false;
        if (config != 0x00)
            device.need_del = true;
        return true;
    });
}

bool I2cDev_OperaCake::write_output(uint8_t value) {
    return write8_1(reg_output, value);
}

bool I2cDev_OperaCake::read_pins(uint8_t& output, uint8_t& input) {
    return read_register(reg_output, output) && read_register(reg_input, input);
}

bool I2cDev_OperaCake::read_register(uint8_t reg, uint8_t& value) {
    return i2c_read(&reg, 1, &value, 1);
}

} /* namespace i2cdev */
