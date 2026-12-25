/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#ifndef __APRS_PACKET_H__
#define __APRS_PACKET_H__

#include <cstdint>
#include <cstddef>
#include <cctype>

#include "baseband.hpp"

namespace aprs {

const int APRS_MIN_LENGTH = 18;  // 14 bytes address, control byte and pid. 2 CRC.

enum ADDRESS_TYPE {
    SOURCE,
    DESTINATION,
    REPEATER
};

class APRSPacket {
   public:
    static constexpr uint8_t DIGIPEATER_START = 14;
    static constexpr uint8_t SOURCE_START = 7;
    static constexpr uint8_t DESTINATION_START = 0;
    static constexpr uint8_t ADDRESS_SIZE = 7;
    void set_timestamp(const Timestamp& value) {
        timestamp_ = value;
    }

    Timestamp timestamp() const {
        return timestamp_;
    }

    void set(const size_t index, const uint8_t data) {
        payload[index] = data;

        if (index + 1 > payload_size) {
            payload_size = index + 1;
        }
    }

    uint32_t operator[](const size_t index) const {
        return payload[index];
    }

    uint8_t size() const {
        return payload_size;
    }

    void set_valid_checksum(const bool valid) {
        valid_checksum = valid;
    }

    bool is_valid_checksum() const {
        return valid_checksum;
    }

    uint64_t get_source() {
        uint64_t source = 0x0;

        for (uint8_t i = SOURCE_START; i < SOURCE_START + ADDRESS_SIZE; i++) {
            source |= (((uint64_t)payload[i]) << ((i - SOURCE_START) * 8));
        }

        return source;
    }

    std::string get_source_formatted() {
        parse_address(SOURCE_START, SOURCE);
        return std::string(address_buffer);
    }

    std::string get_destination_formatted() {
        parse_address(DESTINATION_START, DESTINATION);
        return std::string(address_buffer);
    }

    const char* address_str() const {
        return address_buffer;
    }

    bool parse_address(uint8_t start, ADDRESS_TYPE address_type) {
        uint8_t byte = 0;
        uint8_t has_more = false;
        uint8_t ssid = 0;
        uint8_t buffer_index = 0;

        for (uint8_t i = start; i < start + ADDRESS_SIZE && i < payload_size - 2; i++) {
            byte = payload[i];

            if (i - start == 6) {
                has_more = (byte & 0x1) == 0;
                ssid = (byte >> 1) & 0x0F;

                if (ssid != 0 || address_type == REPEATER) {
                    address_buffer[buffer_index++] = '-';

                    if (ssid < 10) {
                        address_buffer[buffer_index++] = '0' + ssid;
                        address_buffer[buffer_index++] = '\0';
                    } else {
                        address_buffer[buffer_index++] = '1';
                        address_buffer[buffer_index++] = '0' + ssid - 10;
                        address_buffer[buffer_index++] = '\0';
                    }
                } else {
                    address_buffer[buffer_index++] = '\0';
                }
            } else {
                byte >>= 1;

                if (byte != ' ') {
                    address_buffer[buffer_index++] = byte;
                }
            }
        }

        return has_more;
    }

    void clear() {
        payload_size = 0;
    }

   private:
    bool valid_checksum = false;
    uint8_t payload[256];
    char address_buffer[15];
    uint8_t payload_size = 0;
    Timestamp timestamp_{};
};

} /* namespace aprs */

#endif /*__APRS_PACKET_H__*/
