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

bool I2cDev_OperaCake::init(uint8_t addr_) {
    /* The codec would take the writes below as register writes. */
    if (addr_ < I2CDEV_OPERACAKE_ADDR_FIRST || addr_ > I2CDEV_OPERACAKE_ADDR_LAST || addr_ == I2CDEV_OPERACAKE_ADDR_CODEC)
        return false;

    addr = addr_;
    model = I2CDEVMDL_OPERACAKE;
    query_interval = 0;  // nothing to poll
    timeout = MS2ST(100);

    /* A board reads both registers back, another device hardly would. */
    uint8_t output = 0;
    uint8_t config = 0xFF;
    if (!write_output(default_output) ||
        !write8_1(reg_config, 0x00) ||  // all pins are outputs
        !read_register(reg_output, output) ||
        !read_register(reg_config, config) ||
        output != default_output || config != 0x00)
        return false;

    write8_1(reg_polarity, 0x00);  // for read_pins()

    serial_ = ++last_serial;
    return true;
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
