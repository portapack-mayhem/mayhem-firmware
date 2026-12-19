/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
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

#ifndef __SONDE_PACKET_H__
#define __SONDE_PACKET_H__

#include <cstdint>
#include <cstddef>

#include "field_reader.hpp"
#include "baseband_packet.hpp"
#include "manchester.hpp"

namespace sonde {

struct GPS_data {
    uint32_t alt{0};
    float lat{0};
    float lon{0};

    bool is_valid() const {
        if (lat >= -0.01 && lat <= 0.01 && lon >= -0.01 && lon <= 0.01)
            return false;
        if (lat < -90.0 || lat > 90.0)
            return false;
        if (lon < -180.0 || lon > 180.0)
            return false;
        return true;
    }
};

struct temp_humid {
    float temp{0};
    float humid{0};
};

struct State;

class Packet {
   public:
    enum class Type : uint32_t {
        Unknown = 0,
        Meteomodem_unknown = 1,
        Meteomodem_M10 = 2,
        Meteomodem_M2K2 = 3,
        Vaisala_RS41_SG = 4,
        Meteomodem_M20 = 5,
        Meteoradiy_MRZ = 6,  // MRZ-N1 / MP3-H1, 403 MHz (issue #3309)
        Meisei_iMS100 = 7,   // Meisei iMS-100, 400-406 MHz (Japan)
        Graw_DFM = 8,        // GRAW DFM-09 / DFM-17, 400-406 MHz
    };

    // Some sondes spread their serial, calibration or position over several frames: with a State
    // that lives from packet to packet, the getters below give the whole result for every type.
    Packet(const baseband::Packet& packet, const Type type, State* const state = nullptr);
    Packet(const Packet&) = delete;
    Packet& operator=(const Packet&) = delete;

    size_t length() const;

    Timestamp received_at() const;

    Type type() const;
    std::string type_string() const;

    // A value this frame (and the State) doesn't carry; the UI then keeps showing the last one it got.
    static constexpr uint32_t NO_VALUE = 0xFFFFFFFF;

    std::string serial_number() const;
    // The MRZ serial is two numbers, sent in config subframes 0xC and 0xD of different frames:
    // part 0 or 1 of it, or NO_VALUE when this frame doesn't carry that part. See State.
    uint32_t serial_part(const size_t part) const;
    uint32_t battery_voltage() const;  // mV, or NO_VALUE when this frame doesn't carry it
    GPS_data get_GPS_data() const;
    uint32_t frame() const;
    temp_humid get_temp_humid() const;
    float get_pressure() const;

    FormattedSymbols symbols_formatted() const;

    bool crc_ok() const;

    // iMS-100: 16-bit word i (0..23) of the frame, 12 per subframe as meisei100mod.c's get_w16(),
    // and whether the BCH blocks of subframe 0 decoded with at most one bit fixed in its config words.
    uint16_t ims100_word(const size_t i) const { return ims_w_[i]; }
    bool ims100_config_ok() const { return ims_cfg_ok_; }

    // DFM: nibble i of block b (0: config, 7 nibbles; 1, 2: data, 13 nibbles) after Hamming(8,4)
    // correction; whether the block has no uncorrectable codeword, and whether nothing was corrected.
    uint8_t dfm_nibble(const size_t b, const size_t i) const { return dfm_nib_[dfm_block_start(b) + i]; }
    uint32_t dfm_bits(const size_t b, const size_t first_nibble, const size_t nibbles) const;
    bool dfm_block_ok(const size_t b) const { return dfm_ok_[b]; }
    bool dfm_block_clean(const size_t b) const { return dfm_clean_[b]; }

   private:
    uint8_t getFwVerM20() const;
    static constexpr uint8_t vaisala_mask[64] = {
        0x96,
        0x83,
        0x3E,
        0x51,
        0xB1,
        0x49,
        0x08,
        0x98,
        0x32,
        0x05,
        0x59,
        0x0E,
        0xF9,
        0x44,
        0xC6,
        0x26,
        0x21,
        0x60,
        0xC2,
        0xEA,
        0x79,
        0x5D,
        0x6D,
        0xA1,
        0x54,
        0x69,
        0x47,
        0x0C,
        0xDC,
        0xE8,
        0x5C,
        0xF1,
        0xF7,
        0x76,
        0x82,
        0x7F,
        0x07,
        0x99,
        0xA2,
        0x2C,
        0x93,
        0x7C,
        0x30,
        0x63,
        0xF5,
        0x10,
        0x2E,
        0x61,
        0xD0,
        0xBC,
        0xB4,
        0xB6,
        0x06,
        0xAA,
        0xF4,
        0x23,
        0x78,
        0x6E,
        0x3B,
        0xAE,
        0xBF,
        0x7B,
        0x4C,
        0xC1};

    GPS_data ecef_to_gps() const;

    friend struct RS41State;
    void rs41_parse();
    uint8_t vaisala_descramble(uint32_t frame_pos) const;

    const baseband::Packet packet_;
    const BiphaseMDecoder decoder_;
    const FieldReader<BiphaseMDecoder, BitRemapNone> reader_bi_m;
    Type type_;

    using packetReader = FieldReader<baseband::Packet, BitRemapByteReverse>;  // baseband::Packet instead of BiphaseMDecoder

    bool crc_ok_M10() const;
    bool crc_ok_RS41() const;
    bool check_ok_M20() const;
    bool crc_ok_MRZ() const;
    uint8_t mrz_byte(size_t k) const;
    int32_t mrz_i32(size_t k) const;
    int16_t mrz_i16(size_t k) const;
    bool mrz_latlon() const;
    bool crc16rs41(uint32_t field_start) const;

    uint16_t rs41_status_pos_{0};
    uint16_t rs41_meas_pos_{0};
    uint16_t rs41_gps_pos_{0};
    bool rs41_status_ok_{false};
    bool rs41_meas_ok_{false};
    bool rs41_meas_short_{false};
    bool rs41_gps_ok_{false};
    bool rs41_encrypted_{false};

    void ims100_decode();
    uint16_t ims_w_[24]{};
    bool ims_ok_{false};      // every BCH block and parity right
    bool ims_gps_ok_{false};  // checksum over the GPS words right
    bool ims_cfg_ok_{false};

    State* state_;
    void collect();  // adds what this frame carries to state_

    void dfm_decode();
    GPS_data dfm_gps_{};  // a position the DFM State completed, see collect()
    static constexpr size_t dfm_block_start(const size_t b) { return b == 0 ? 0 : 7 + 13 * (b - 1); }
    uint8_t dfm_nib_[33]{};
    bool dfm_ok_[3]{};
    bool dfm_clean_[3]{};
};

// DFM spreads its data over frames: each frame has one config value (channel 0-15: sensor
// measurements, battery, serial number) and two GPS values (id 0-8: time, position, altitude),
// so a full position needs about a second and the serial and temperature a few seconds.
struct DFMState {
    // GPS: values of ids 0-8, taken together once id 8 arrives
    int8_t posmode{-1};
    uint16_t seen{0};  // ids received since the last id 8
    int32_t lat{0}, lon{0}, alt{0};
    uint16_t msec{0};
    uint8_t hour{0}, minute{0};
    GPS_data gps{};       // last complete position
    bool gps_new{false};  // gps was updated and no frame that passed the CRC check has taken it yet
    uint32_t seconds{0};  // time of day of the last complete position

    // config channels
    uint8_t nul_ch{0}, max_ch{0}, sn_ch{0}, chx_bits{0}, type{0};
    uint16_t chx[2]{};
    uint32_t sn_x{0}, serial{0};
    float meas[9]{};
    uint16_t meas_ok{0};
    uint32_t voltage_mv{0};

    void add(const Packet& packet);
    std::string type_string() const;
    float temperature() const;  // degrees C, or 0 before all sensor channels arrived

   private:
    void config(const Packet& packet);
    void data(const Packet& packet, size_t b);
    bool pressure_type() const;
    void reset();
};

// iMS-100 sends its calibration as 64 float32 values, one per frame (counter % 64): the serial
// number in 0, 16, 32 and 48, temperature in 17-28 / 33-44 / 53-56, humidity in 49-52.
// Collected across frames, temperature and humidity need about half a minute of reception.
struct IMS100Config {
    float cfg[64]{};
    uint64_t valid{0};
    uint16_t f_ref{0};
    uint32_t serial{0};

    void add(const Packet& packet);
    temp_humid ptu(const Packet& packet) const;
};

// Vaisala RS41 sends its 51 x 16-byte calibration/config table one subframe per frame (0x00..0x32):
// temp coefficients in 0x03..0x06, hum ref in 0x07, hum sensor temp in 0x12..0x13,
// model subtype string in 0x21..0x22, and RS41-SGP pressure coefficients in 0x25..0x2A.
struct RS41State {
    uint8_t calibytes[51 * 16]{};
    uint64_t calfrchk{0};
    char serial[9]{};
    bool encrypted{false};

    void add(const Packet& packet);
    std::string type_string() const;
    bool temperature(const uint32_t meas[3], bool hum_sensor, float& out) const;
    float humidity(const uint32_t meas[9], float Tc) const;
    float pressure(const uint32_t meas[3], int16_t fx) const;
};

// What a sonde sends over several frames; the UI keeps one and passes it to every Packet.
struct State {
    uint32_t mrz_serial[2]{};  // MRZ: the two halves of the serial
    RS41State rs41{};
    IMS100Config ims100{};
    DFMState dfm{};
};

} /* namespace sonde */

#endif /*__SONDE_PACKET_H__*/
