/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
 * Early 2023 joyel24 added meteomodem M20 support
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

#include "sonde_packet.hpp"
#include "string_format.hpp"
#include <cstring>
// #include <complex>

namespace sonde {

// Defines for Vaisala RS41, from https://github.com/rs1729/RS/blob/master/rs41/rs41sg.c
#define MASK_LEN 64
#define RS41_HDR_LEN 8  // 8-byte header consumed by PacketBuilder; frame offsets are canonical (0x08..0x13F)

// MRZ-N1 / MP3-H1 (Meteo-Radiy, 403 MHz), after rs1729/RS demod/mod/mp3h1mod.c. The
// 51-byte frame has two layouts: LATLON (bytes 30-31 = 0xFFFF; position as lat/lon x1e-6
// and altitude x1e-2 m, CRC over 42 bytes, the PTU and config fields 3 bytes earlier) and
// ECEF (position as ECEF x1e-2 m, CRC over 45 bytes). The CRC (reversed poly 0xA001,
// init 0xFFFF) starts at the counter in byte 3 and is stored little-endian right after.
#define MRZ_pos_CNT1 3   // low nibble: config subframe index
#define MRZ_pos_TIME 4   // hh mm ss
#define MRZ_pos_lat 7    // LATLON: int32 x1e-6 deg
#define MRZ_pos_lon 11   // int32 x1e-6 deg
#define MRZ_pos_alt 15   // int32 x1e-2 m
#define MRZ_pos_ecefX 8  // ECEF: 3x int32 x1e-2 m
#define MRZ_pos_T16 29   // int16 x1e-2 degC
#define MRZ_pos_H16 31   // int16 x1e-2 %RH
#define MRZ_pos_CFG 44   // uint32 config subframe data
#define MRZ_crclen_ECEF 45
#define MRZ_crclen_LATLON 42

// Meisei iMS-100, after rs1729/RS demod/mod/meisei100mod.c. A 0.5 s frame is two 300-bit
// subframes, header 0x049DCE or 0xFB6230 and six 46-bit blocks, sent as biphase-S: two chips
// per bit, equal = 1. Each block is 16 data bits, a parity bit, 16 data bits, a parity bit
// (1 when the 16 bits before it hold an even number of ones), then 12 check bits of BCH(63,51)
// shortened to (46,34), which corrects up to two bit errors. The packet starts after the
// first header, so subframe 1 starts at bit 300 - 24.
#define IMS_sub1 276
#define IMS_bch_poly 0x1539  // x^12+x^10+x^8+x^5+x^4+x^3+1
#define IMS_w_counter 0      // 0.5 s frame counter
#define IMS_w_cfg 2          // words 2,3: config value counter % 64, float32
#define IMS_w_type 7         // 0x30C1 even / 0x31C1 odd frames: low byte >= 0xC0 is iMS-100, else RS-11G
#define IMS_w_t_raw 5        // even frames: temperature sensor frequency
#define IMS_w_u_raw 6        // even frames: humidity sensor frequency
#define IMS_w_lat 13         // even frames, subframe 1: lat, lon as NMEA DDMM.mmmm x1e4
#define IMS_w_lon 15
#define IMS_w_alt 17  // 24 bit x1e-2 m

#include "mathdef.hpp"

Packet::Packet(
    const baseband::Packet& packet,
    const Type type,
    State* const state)
    : packet_{packet},
      decoder_{packet_},
      reader_bi_m{decoder_},
      type_{type},
      state_{state} {
    if (type_ == Type::Meteomodem_unknown) {
        // Right now we're just sure that the sync is from a Meteomodem sonde, differentiate between models now
        const uint32_t id_byte = reader_bi_m.read(0 * 8, 16);

        if (id_byte == 0x649F)
            type_ = Type::Meteomodem_M10;
        else if (id_byte == 0x648F)
            type_ = Type::Meteomodem_M2K2;
        else if (id_byte == 0x4520 || id_byte == 0x4320)  // https://raw.githubusercontent.com/projecthorus/radiosonde_auto_rx/master/demod/mod/m20mod.c
            type_ = Type::Meteomodem_M20;
    } else if (type_ == Type::Vaisala_RS41_SG) {
        rs41_parse();
    } else if (type_ == Type::Meisei_iMS100) {
        ims100_decode();
    } else if (type_ == Type::Graw_DFM) {
        dfm_decode();
    }
    if (state_)
        collect();
}

void Packet::collect() {
    if (type_ == Type::Vaisala_RS41_SG) {
        state_->rs41.add(*this);
    } else if (type_ == Type::Meteoradiy_MRZ) {
        if (!crc_ok())
            return;
        for (size_t i = 0; i < 2; i++) {
            const uint32_t part = serial_part(i);
            if (part == NO_VALUE)
                continue;
            if (state_->mrz_serial[i] && part != state_->mrz_serial[i])
                state_->mrz_serial[1 - i] = 0;  // another sonde: drop the other half
            state_->mrz_serial[i] = part;
        }
    } else if (type_ == Type::Meisei_iMS100) {
        state_->ims100.add(*this);  // checks its own BCH blocks: also from frames failing crc_ok()
    } else if (type_ == Type::Graw_DFM) {
        DFMState& dfm = state_->dfm;
        dfm.add(*this);  // takes each Hamming-decoded block on its own
        if (dfm.gps_new) {
            dfm_gps_ = dfm.gps;
            if (crc_ok())
                dfm.gps_new = false;  // else keep it for the next frame, in case the UI drops this one
        }
    }
}

// GRAW DFM-09 / DFM-17, after rs1729/RS demod/mod/dfm09mod.c. 2500 chips/s Manchester, a bit is the
// second chip of its pair. A frame is 280 bits: header 0x45CF, then a config block (7 Hamming(8,4)
// codewords) and two data blocks (13 codewords each), each block interleaved. The packet starts
// after the header: chips 2 * (bit - 16) and 2 * (bit - 16) + 1.
#define DFM_bits_conf 0
#define DFM_bits_dat1 56
#define DFM_bits_dat2 160

void Packet::dfm_decode() {
    static constexpr uint8_t H[4] = {0x78, 0xB4, 0xD2, 0xE1};                            // parity checks, bit 7 = codeword bit 0
    static constexpr uint8_t syndrome_of[8] = {0x7, 0xB, 0xD, 0xE, 0x8, 0x4, 0x2, 0x1};  // error in codeword bit i
    for (size_t b = 0; b < 3; b++) {
        const size_t L = b == 0 ? 7 : 13;
        const size_t bit0 = b == 0 ? DFM_bits_conf : (b == 1 ? DFM_bits_dat1 : DFM_bits_dat2);
        dfm_ok_[b] = dfm_clean_[b] = true;
        for (size_t i = 0; i < L; i++) {
            // deinterleave: bit j of codeword i was sent as bit L * j + i of the block
            uint8_t cw = 0;
            for (size_t j = 0; j < 8; j++)
                cw = (cw << 1) | (packet_[2 * (bit0 + L * j + i) + 1] ? 1 : 0);
            uint8_t syn = 0;
            for (size_t k = 0; k < 4; k++)
                syn = (syn << 1) | (__builtin_popcount(cw & H[k]) & 1);
            if (syn) {
                dfm_clean_[b] = false;
                size_t j = 0;
                while (j < 8 && syndrome_of[j] != syn) j++;
                if (j < 8)
                    cw ^= 0x80 >> j;
                else
                    dfm_ok_[b] = false;  // two bits wrong
            }
            dfm_nib_[dfm_block_start(b) + i] = cw >> 4;
        }
    }
}

uint32_t Packet::dfm_bits(const size_t b, const size_t first_nibble, const size_t nibbles) const {
    uint32_t v = 0;
    for (size_t i = 0; i < nibbles; i++)
        v = (v << 4) | dfm_nibble(b, first_nibble + i);
    return v;
}

void DFMState::reset() {
    sn_ch = chx_bits = type = 0;
    sn_x = serial = 0;
    meas_ok = 0;
    voltage_mv = 0;
}

void DFMState::add(const Packet& packet) {
    if (packet.dfm_block_ok(0))
        config(packet);
    for (size_t b = 1; b < 3; b++)
        if (packet.dfm_block_ok(b))
            data(packet, b);
}

void DFMState::config(const Packet& packet) {
    const uint8_t conf_id = packet.dfm_nibble(0, 0);
    const bool clean = packet.dfm_block_clean(0);
    const uint8_t byte0 = packet.dfm_bits(0, 0, 2);
    const uint32_t val20 = packet.dfm_bits(0, 2, 5);

    if (conf_id > 4 && val20 == 0) nul_ch = byte0;  // the empty channel after the last one

    if (conf_id > 5 && conf_id > max_ch && clean && (byte0 & 0xF) == 0xC) max_ch = conf_id;

    // serial number: in the last channel, 0xsCaaaab or 0xs0aaaab, s = channel = type, b = which half
    if (conf_id > 5 && (conf_id == (nul_ch >> 4) + 1 || conf_id == max_ch) &&
        (nul_ch & 0x58) != 0x58 && ((byte0 & 0xF) == 0xC || (byte0 & 0xF) == 0x0)) {
        const uint8_t half = val20 & 0xF;
        if (half < 2) {
            if (sn_ch != conf_id) {
                reset();
                chx[0] = chx[1] = 0;
            }
            sn_ch = conf_id;
            chx[half] = (val20 >> 4) & 0xFFFF;
            chx_bits |= 1 << half;
            if (chx_bits == 3) {
                const uint32_t sn = ((uint32_t)chx[0] << 16) | chx[1];
                if (sn == sn_x || sn_x == 0) {
                    type = sn_ch;
                    serial = sn;
                } else {
                    reset();
                }
                sn_x = sn;
                chx_bits = 0;
            }
        }
    }

    // channels 0-8: sensor measurements as float24 (4 bit exponent, 20 bit mantissa)
    if (conf_id <= 8 && clean) {
        const uint32_t v = packet.dfm_bits(0, 1, 6);
        meas[conf_id] = (float)(v & 0xFFFFF) / (float)(1 << ((v >> 20) & 0xF));
        meas_ok |= 1 << conf_id;
    }

    // DFM-09 and later: battery in channel 5 (7 with a pressure sensor). Only from a block that
    // needed no correction, as the measurements above: a wrongly corrected one gave e.g. 49.1 V.
    if (type >= 0xA && clean && (meas_ok & 0x1FF) == 0x1FF && conf_id == (pressure_type() ? 7 : 5))
        voltage_mv = packet.dfm_bits(0, 2, 4);
}

bool DFMState::pressure_type() const {
    return type >= 0xD || (type == 0xC && meas[6] < 220e3f);
}

void DFMState::data(const Packet& packet, const size_t b) {
    const uint8_t id = packet.dfm_nibble(b, 12);
    if (id > 8) return;
    const uint32_t w0 = packet.dfm_bits(b, 0, 8);  // bits 0-31
    const uint16_t w1 = packet.dfm_bits(b, 8, 4);  // bits 32-47
    if (id == 0) {
        const uint8_t mode = packet.dfm_bits(b, 4, 2);  // bits 16-23
        posmode = (mode > 1 && mode < 5) ? mode : -1;
    }
    seen |= 1 << id;
    if (posmode <= 2) {  // lat, lon, alt (ellipsoid) in ids 2-4, time in 1
        if (id == 1) msec = w1;
        if (id == 2) lat = (int32_t)w0;
        if (id == 3) lon = (int32_t)w0;
        if (id == 4) alt = (int32_t)w0;
    } else {  // mode 3, 4: time in 0, lat, lon, alt (MSL) in 1-3
        if (id == 0) msec = w0 >> 16;
        if (id == 1) lat = (int32_t)w0;
        if (id == 2) lon = (int32_t)w0;
        if (id == 3) alt = (int32_t)w0;
    }
    if (id == 8) {
        hour = (w0 >> 6) & 0x1F;
        minute = w0 & 0x3F;
        const uint16_t pos_ids = posmode <= 2 ? 0x1E : 0x0F;  // time and position of this cycle
        if ((seen & pos_ids) == pos_ids && msec < 60000) {
            gps.lat = lat / 1e7f;
            gps.lon = lon / 1e7f;
            gps.alt = alt > 0 ? alt / 100 : 0;
            seconds = hour * 3600 + minute * 60 + msec / 1000;
            gps_new = gps.is_valid();
        }
        seen = 0;
    }
}

std::string DFMState::type_string() const {
    switch (type) {
        case 0xA:
            return serial >= 23000000 ? "GRAW DFM-17" : "GRAW DFM-09";
        case 0xB:
            return "GRAW DFM-17";
        case 0xC:
            return pressure_type() ? "GRAW DFM-09P" : "GRAW DFM-17";
        case 0xD:
            return "GRAW DFM-17P";
        default:
            return "GRAW DFM";
    }
}

float DFMState::temperature() const {
    // NTC thermistor: measurements 0 = g*(R+Rs), 3 = g*Rs, 4 = g*Rf; Steinhart-Hart fit of the
    // EPCOS B57540G0502 table, as dfm09mod.c's get_Temp().
    if (type < 0xA || (meas_ok & 0x1FF) != 0x1FF) return 0;
    const bool p = pressure_type();
    const float f = meas[p ? 1 : 0], f1 = meas[p ? 5 : 3], f2 = meas[p ? 6 : 4];
    const bool dfm17 = (type == 0xA && serial >= 23000000) || ((type == 0xB || type == 0xC) && !p) || type >= 0xD;
    const float Rf = dfm17 ? 332e3f : 220e3f;
    if (f * f1 * f2 == 0) return 0;
    const float R = (f - f1) / (f2 / Rf);
    if (R <= 0) return 0;
    const float l = static_cast<float>(log(R));
    const float T = 1.0f / (1.09698417e-03f + 2.39564629e-04f * l + 2.48821437e-06f * l * l + 5.84354921e-08f * l * l * l);
    return T - 273.15f;
}

static uint16_t ims100_parity(const uint16_t w) {
    return 1 ^ (__builtin_popcount(w) & 1);
}

void Packet::ims100_decode() {
    // syndrome of an error in bit i of a block (bit 45 is sent first)
    uint16_t syndrome_of[46];
    uint16_t syn = 1;
    for (size_t i = 0; i < 46; i++) {
        syndrome_of[i] = syn;
        syn <<= 1;
        if (syn & 0x1000) syn ^= IMS_bch_poly;
    }

    ims_ok_ = true;
    ims_cfg_ok_ = true;
    for (size_t b = 0; b < 12; b++) {
        const size_t bit0 = (b < 6) ? b * 46 : IMS_sub1 + 24 + (b - 6) * 46;
        uint64_t cw = 0;
        syn = 0;
        for (size_t j = 0; j < 46; j++) {
            const uint64_t bit = packet_[2 * (bit0 + j)] == packet_[2 * (bit0 + j) + 1];
            cw = (cw << 1) | bit;
            if (bit) syn ^= syndrome_of[45 - j];
        }

        size_t fixed = 0;
        if (syn) {
            for (size_t i = 0; i < 46 && !fixed; i++) {
                if (syndrome_of[i] == syn) {
                    cw ^= 1ULL << i;
                    fixed = 1;
                }
                for (size_t k = i + 1; k < 46 && !fixed; k++) {
                    if ((syndrome_of[i] ^ syndrome_of[k]) == syn) {
                        cw ^= (1ULL << i) | (1ULL << k);
                        fixed = 2;
                    }
                }
            }
        }

        const uint16_t w0 = (cw >> 30) & 0xFFFF;
        const uint16_t w1 = (cw >> 13) & 0xFFFF;
        ims_w_[2 * b] = w0;
        ims_w_[2 * b + 1] = w1;
        const bool ok = (!syn || fixed) &&
                        ((cw >> 29) & 1) == ims100_parity(w0) &&
                        ((cw >> 12) & 1) == ims100_parity(w1);
        if (!ok) ims_ok_ = false;
        if (b < 6 && !ok) ims_cfg_ok_ = false;
        if (b < 2 && fixed > 1) ims_cfg_ok_ = false;  // as meisei100mod.c: config words with one fix at most
    }

    uint16_t sum = 0;
    for (size_t i = 10; i < 23; i++)
        sum += ims_w_[i];
    ims_gps_ok_ = (sum == ims_w_[23]);

    // RS-11G (low byte < 0xC0) is not decoded. The high byte, 0x30 or 0x31, follows the counter's
    // parity: a frame where they disagree had its counter block wrongly corrected.
    if ((ims_w_[IMS_w_type] & 0xFF) < 0xC0 || (ims_w_[IMS_w_type] >> 8) != 0x30 + (ims_w_[IMS_w_counter] & 1))
        ims_ok_ = ims_cfg_ok_ = false;
}

void IMS100Config::add(const Packet& packet) {
    if (!packet.ims100_config_ok())
        return;
    const uint32_t counter = packet.ims100_word(IMS_w_counter);
    const uint32_t bits = ((uint32_t)packet.ims100_word(IMS_w_cfg + 1) << 16) | packet.ims100_word(IMS_w_cfg);
    float value;
    memcpy(&value, &bits, 4);  // plain float32, high word second
    if (counter % 16 == 0 && value > 0.0f && value < 1e9f) {
        const uint32_t sn = (uint32_t)(value + 0.5f);
        if (serial && sn != serial) {  // another sonde: drop what came from the last one
            valid = 0;
            f_ref = 0;
        }
        serial = sn;
    }
    cfg[counter % 64] = value;
    valid |= 1ULL << (counter % 64);

    if (counter % 4 == 0)
        f_ref = packet.ims100_word(1);
    else if (counter % 4 == 3)
        f_ref = packet.ims100_word(6);
}

temp_humid IMS100Config::ptu(const Packet& packet) const {
    temp_humid result{0, 0};
    const uint32_t counter = packet.ims100_word(IMS_w_counter);
    if (counter % 2 || f_ref == 0 || !packet.crc_ok())
        return result;

    // Temperature: sensor frequency -> resistance (kOhm, cfg 53-56), then log-interpolated in
    // the table of 12 resistances (cfg 33-44, increasing) at 12 temperatures (cfg 17-28).
    const uint64_t t_cfg = 0x01E01FFE1FFE0000ULL;
    bool table_ok = (valid & t_cfg) == t_cfg;
    for (size_t i = 0; i < 11 && table_ok; i++)
        table_ok = cfg[33 + i] > 0.0f && cfg[34 + i] > cfg[33 + i] && cfg[18 + i] < cfg[17 + i];
    float f = (float)packet.ims100_word(IMS_w_t_raw) / f_ref * 4.0f;
    if (table_ok && f > 1.0f) {
        f = 1.0f / (f - 1.0f);
        const float R = cfg[53] + cfg[54] * f + cfg[55] * f * f - cfg[56];
        if (R <= cfg[33]) {
            result.temp = cfg[17];
        } else if (R >= cfg[44]) {
            result.temp = cfg[28];
        } else {
            for (size_t j = 0; j < 11; j++) {
                if (R < cfg[34 + j]) {
                    const float x = static_cast<float>(log(R / cfg[33 + j]) / log(cfg[34 + j] / cfg[33 + j]));
                    result.temp = cfg[17 + j] - x * (cfg[17 + j] - cfg[18 + j]);
                    break;
                }
            }
        }
    }

    // Humidity: a cubic in the sensor frequency (cfg 49-52), limited to 0-100 %.
    const uint64_t u_cfg = 0x001E000000000000ULL;
    if ((valid & u_cfg) == u_cfg) {
        f = (float)packet.ims100_word(IMS_w_u_raw) / f_ref * 4.0f;
        float rh = cfg[49] + cfg[50] * f + cfg[51] * f * f + cfg[52] * f * f * f;
        result.humid = rh < 0.0f ? 0.0f : (rh > 100.0f ? 100.0f : rh);
    }
    return result;
}

size_t Packet::length() const {
    return decoder_.symbols_count();
}

Timestamp Packet::received_at() const {
    return packet_.timestamp();
}

Packet::Type Packet::type() const {
    return type_;
}

// Vaisala RS41: 320-byte standard frame (or 518-byte extended), XOR-whitened with the 64-byte
// vaisala_mask. The first 8 bytes (header) are consumed by PacketBuilder; frame_pos is the
// canonical RS41 byte offset (0x08..0x13F).
uint8_t Packet::vaisala_descramble(const uint32_t frame_pos) const {
    if (frame_pos < RS41_HDR_LEN)
        return 0;
    const uint32_t pos = frame_pos - RS41_HDR_LEN;
    if ((pos + 1) * 8 > packet_.size())
        return 0;
    uint8_t value = 0;
    for (uint8_t i = 0; i < 8; i++)
        value = (value << 1) | packet_[(pos * 8) + (7 - i)];
    return value ^ vaisala_mask[frame_pos % MASK_LEN];
}

// Walk the RS41 TLV sub-blocks starting at 0x39 (after 48-byte RS parity and 1-byte frame type).
// Supports classic GPSPOS (0x7B), newer RSM415 multi-GNSS POSDATETIME (0x82), PTU MEAS (0x7A),
// RS41-SGM MEASSHORT (0x7F), and RS41-SGM ENCRYPT (0x80).
void Packet::rs41_parse() {
    const uint32_t frame_end = RS41_HDR_LEN + packet_.size() / 8;
    uint32_t pos = 0x39;
    while (pos + 4 <= frame_end) {
        const uint8_t id = vaisala_descramble(pos);
        const uint8_t len = vaisala_descramble(pos + 1);
        if (id == 0x00 || id == 0xFF || pos + 4 + len > frame_end)
            break;
        const bool ok = crc16rs41(pos);
        if (id == 0x79 && len >= 0x28) {
            rs41_status_pos_ = pos;
            rs41_status_ok_ = ok;
        } else if (id == 0x7A && len >= 0x2A) {
            rs41_meas_pos_ = pos;
            rs41_meas_ok_ = ok;
            rs41_meas_short_ = false;
        } else if (id == 0x7F && len >= 0x1B) {
            rs41_meas_pos_ = pos;
            rs41_meas_ok_ = ok;
            rs41_meas_short_ = true;
        } else if ((id == 0x7B && len >= 0x15) || (id == 0x82 && len >= 0x12)) {
            rs41_gps_pos_ = pos;
            rs41_gps_ok_ = ok;
        } else if (id == 0x80) {
            rs41_encrypted_ = true;
        }
        pos += 4 + len;
    }
    // Fallback for classic frames if an intermediate unused block had a corrupted length byte.
    if (!rs41_gps_ok_ && 0x112 + 4 + 0x15 <= frame_end &&
        vaisala_descramble(0x112) == 0x7B && vaisala_descramble(0x113) >= 0x15 &&
        crc16rs41(0x112)) {
        rs41_gps_pos_ = 0x112;
        rs41_gps_ok_ = true;
    }
}

void RS41State::add(const Packet& packet) {
    if (!packet.rs41_status_ok_)
        return;

    char sn[9];
    for (uint8_t i = 0; i < 8; i++) {
        const uint8_t c = packet.vaisala_descramble(packet.rs41_status_pos_ + 4 + i);
        sn[i] = (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
    }
    sn[8] = '\0';

    if (strncmp(serial, sn, 8) != 0) {
        calfrchk = 0;
        encrypted = false;
        memcpy(serial, sn, sizeof(serial));
    }
    if (packet.rs41_encrypted_)
        encrypted = true;

    const uint8_t calfr = packet.vaisala_descramble(packet.rs41_status_pos_ + 0x19);
    if (calfr < 51) {
        for (uint8_t i = 0; i < 16; i++)
            calibytes[calfr * 16 + i] = packet.vaisala_descramble(packet.rs41_status_pos_ + 0x1A + i);
        calfrchk |= 1ULL << calfr;
    }
}

std::string RS41State::type_string() const {
    if (calfrchk & (1ULL << 0x21)) {
        const size_t max_len = (calfrchk & (1ULL << 0x22)) ? 10 : 8;
        std::string subtype;
        for (size_t i = 0; i < max_len; i++) {
            const uint8_t c = calibytes[0x218 + i];
            if (c < 33 || c > 126)
                break;
            subtype += static_cast<char>(c);
        }
        if (subtype.size() >= 4 && subtype.compare(0, 4, "RS41") == 0)
            return "Vaisala " + subtype;
    }
    return encrypted ? "Vaisala RS41-SGM" : "Vaisala RS41";
}

bool RS41State::temperature(const uint32_t meas[3], const bool hum_sensor, float& out) const {
    const uint64_t req = hum_sensor
                             ? ((1ULL << 0x03) | (1ULL << 0x04) | (1ULL << 0x12) | (1ULL << 0x13))
                             : (0xFULL << 0x03);
    if ((calfrchk & req) != req)
        return false;

    float Rf1, Rf2, p[3], c[3];
    memcpy(&Rf1, calibytes + 61, 4);
    memcpy(&Rf2, calibytes + 65, 4);
    const size_t co_ofs = hum_sensor ? 293 : 77;
    const size_t cal_ofs = hum_sensor ? 305 : 89;
    for (size_t i = 0; i < 3; i++) {
        memcpy(p + i, calibytes + co_ofs + 4 * i, 4);
        memcpy(c + i, calibytes + cal_ofs + 4 * i, 4);
    }

    const int32_t df = static_cast<int32_t>(meas[2]) - static_cast<int32_t>(meas[1]);
    if (df == 0 || Rf2 == Rf1)
        return false;
    const float g = static_cast<float>(df) / (Rf2 - Rf1);
    if (g == 0.0f)
        return false;
    const float Rb = (meas[1] * Rf2 - meas[2] * Rf1) / static_cast<float>(df);
    const float Rc = meas[0] / g - Rb;
    const float R = Rc * c[0];
    out = (p[0] + p[1] * R + p[2] * R * R + c[1]) * (1.0f + c[2]);
    return (out > -120.0f && out < 150.0f);
}

float RS41State::humidity(const uint32_t meas[9], const float Tc) const {
    if (!(calfrchk & (1ULL << 0x07)) || Tc <= -120.0f || Tc >= 100.0f)
        return 0.0f;

    float calH0;
    memcpy(&calH0, calibytes + 117, 4);
    if (calH0 <= 0.0f)
        return 0.0f;

    const int32_t df = static_cast<int32_t>(meas[5]) - static_cast<int32_t>(meas[4]);
    if (df == 0)
        return 0.0f;

    // Humidity sensor is heated (Th > Tc); use Th for sensor response and convert to ambient Tc.
    float Th = Tc;
    temperature(meas + 6, true, Th);

    const float fh = static_cast<float>(static_cast<int32_t>(meas[3]) - static_cast<int32_t>(meas[4])) / static_cast<float>(df);
    float rh = 100.0f * ((350.0f / calH0) * fh - 7.5f);
    rh -= Th / 5.5f;
    if (Th < -20.0f) rh *= 1.0f + (-20.0f - Th) / 100.0f;
    if (Th < -40.0f) rh *= 1.0f + (-40.0f - Th) / 100.0f;

    if (Th != Tc) {
        const double es_exp = (17.625 * Th) / (243.04 + Th) - (17.625 * Tc) / (243.04 + Tc);
        rh *= static_cast<float>(exp(es_exp));
    }
    if (rh < 0.0f) rh = 0.0f;
    if (rh > 100.0f) rh = 100.0f;
    return rh;
}

float RS41State::pressure(const uint32_t meas_p[3], const int16_t fx) const {
    constexpr uint64_t req = (1ULL << 0x21) | (0x3FULL << 0x25);  // 0x21 and 0x25..0x2A
    if ((calfrchk & req) != req || calibytes[0x21F] != 'P')
        return 0.0f;
    if (meas_p[1] == meas_p[2] || meas_p[1] == meas_p[0])
        return 0.0f;

    float calP[25]{};
    for (size_t j = 0; j < 6; j++)
        memcpy(calP + j * 4, calibytes + 606 + 4 * j, 4);
    memcpy(calP + 24, calibytes + 630, 4);
    for (size_t j = 0; j < 4; j++) {
        memcpy(calP + j * 4 + 1, calibytes + 634 + 4 * j, 4);
        memcpy(calP + j * 4 + 2, calibytes + 650 + 4 * j, 4);
    }
    for (size_t j = 0; j < 3; j++)
        memcpy(calP + j * 4 + 3, calibytes + 666 + 4 * j, 4);

    const double a0 = calP[24] / (static_cast<double>(static_cast<int32_t>(meas_p[0] - meas_p[1])) /
                                  static_cast<double>(static_cast<int32_t>(meas_p[2] - meas_p[1])));
    const double a1 = fx * 0.01;
    double p = 0.0;
    double a0j = 1.0;
    for (size_t j = 0; j < 6; j++) {
        double a1k = 1.0;
        for (size_t k = 0; k < 4; k++) {
            p += a0j * a1k * calP[j * 4 + k];
            a1k *= a1;
        }
        a0j *= a0;
    }
    return (p > 0.0 && p < 1500.0) ? static_cast<float>(p) : 0.0f;
}

static void ecef_to_lla(const double_t X[3], GPS_data& result) {
    constexpr double_t a = 6378137.0;
    constexpr double_t b = 6356752.31424518;
    constexpr double_t e2 = (a * a - b * b) / (a * a);
    constexpr double_t ee2 = (a * a - b * b) / (b * b);

    const double_t lam = atan2(X[1], X[0]);
    const double_t p = sqrt(X[0] * X[0] + X[1] * X[1]);
    const double_t t = atan2(X[2] * a, p * b);
    const double_t st = sin(t);
    const double_t ct = cos(t);
    const double_t phi = atan2(X[2] + ee2 * b * st * st * st,
                               p - e2 * a * ct * ct * ct);

    const double_t sp = sin(phi);
    const double_t R = a / sqrt(1 - e2 * sp * sp);

    result.alt = p / cos(phi) - R;
    result.lat = phi * 180 / PI;
    result.lon = lam * 180 / PI;
}

GPS_data Packet::get_GPS_data() const {
    GPS_data result;
    if ((type_ == Type::Meteomodem_M10) || (type_ == Type::Meteomodem_M2K2)) {
        result.alt = (reader_bi_m.read(22 * 8, 32) / 1000) - 48;
        result.lat = reader_bi_m.read(14 * 8, 32) / ((1ULL << 32) / 360.0);
        result.lon = reader_bi_m.read(18 * 8, 32) / ((1ULL << 32) / 360.0);
    } else if (type_ == Type::Meteomodem_M20) {
        result.alt = reader_bi_m.read(8 * 8, 24) / 100.0;       // <|
        result.lat = reader_bi_m.read(28 * 8, 32) / 1000000.0;  // <| Inspired by https://raw.githubusercontent.com/projecthorus/radiosonde_auto_rx/master/demod/mod/m20mod.c
        result.lon = reader_bi_m.read(32 * 8, 32) / 1000000.0;  // <|
    } else if (type_ == Type::Vaisala_RS41_SG && rs41_gps_ok_) {
        uint8_t XYZ_bytes[4];
        int32_t XYZ;  // 32bit
        double_t X[3];
        for (int32_t k = 0; k < 3; k++) {    // Get X,Y,Z ECEF position from GPS (0x7B or 0x82)
            for (int32_t i = 0; i < 4; i++)  // each one is 4 bytes (32 bits)
                XYZ_bytes[i] = vaisala_descramble(rs41_gps_pos_ + 2 + (4 * k) + i);
            memcpy(&XYZ, XYZ_bytes, 4);
            X[k] = XYZ / 100.0;
        }
        ecef_to_lla(X, result);
    } else if (type_ == Type::Meisei_iMS100) {
        // Only even frames carry the position; NMEA DDMM.mmmm x1e4 for lat and lon.
        if (crc_ok() && (ims_w_[IMS_w_counter] % 2) == 0) {
            const int32_t lat = ((uint32_t)ims_w_[IMS_w_lat] << 16) | ims_w_[IMS_w_lat + 1];
            const int32_t lon = ((uint32_t)ims_w_[IMS_w_lon] << 16) | ims_w_[IMS_w_lon + 1];
            result.lat = lat / 1000000 + (lat % 1000000) / 600000.0f;
            result.lon = lon / 1000000 + (lon % 1000000) / 600000.0f;
            result.alt = ((ims_w_[IMS_w_alt] << 8) | (ims_w_[IMS_w_alt + 1] >> 8)) / 100;
        }
    } else if (type_ == Type::Graw_DFM) {
        result = dfm_gps_;  // most frames complete no position, see collect()
    } else if (type_ == Type::Meteoradiy_MRZ) {
        if (mrz_latlon()) {
            result.lat = mrz_i32(MRZ_pos_lat) / 1e6;
            result.lon = mrz_i32(MRZ_pos_lon) / 1e6;
            result.alt = mrz_i32(MRZ_pos_alt) / 100.0;
        } else {
            double_t X[3];
            for (int32_t k = 0; k < 3; k++)
                X[k] = mrz_i32(MRZ_pos_ecefX + 4 * k) / 100.0;
            ecef_to_lla(X, result);
        }
    }
    return result;
}

uint32_t Packet::battery_voltage() const {
    if (type_ == Type::Meteomodem_M10)
        return (reader_bi_m.read(69 * 8, 8) + (reader_bi_m.read(70 * 8, 8) << 8)) * 1000 / 150;
    else if (type_ == Type::Meteomodem_M20) {
        return reader_bi_m.read(0x26 * 8, 8) * (3.3f / 255.0) * 1000;  // based on https://raw.githubusercontent.com/projecthorus/radiosonde_auto_rx/master/demod/mod/m20mod.c
    } else if (type_ == Type::Meteomodem_M2K2)
        return reader_bi_m.read(69 * 8, 8) * 66;  // Actually 65.8
    else if (type_ == Type::Vaisala_RS41_SG) {
        if (!rs41_status_ok_)
            return NO_VALUE;
        return vaisala_descramble(rs41_status_pos_ + 0x0C) * 100;  // voltage x 10 (e.g. 26 = 2.6V)
    } else if (type_ == Type::Meteoradiy_MRZ) {
        // Config subframe 0x9 carries the battery as a 12-bit ADC reading; it comes round once
        // every 16 frames. Scale fitted to a reference decoder on a flight recording
        // (raw 2340..2344 -> 3.87..3.88 V), ratiometric, so no offset.
        if ((mrz_byte(MRZ_pos_CNT1) & 0x0F) == 0x9)
            return (uint32_t)mrz_i32(MRZ_pos_CFG + (mrz_latlon() ? -3 : 0)) * 6776 / 4096;
        return NO_VALUE;
    } else if (type_ == Type::Meisei_iMS100) {
        return NO_VALUE;  // not decoded
    } else if (type_ == Type::Graw_DFM) {
        return (state_ && state_->dfm.voltage_mv) ? state_->dfm.voltage_mv : NO_VALUE;
    } else {
        return 0;  // Unknown
    }
}

uint32_t Packet::frame() const {
    if (type_ == Type::Vaisala_RS41_SG) {
        if (!rs41_status_pos_)
            return 0;
        return vaisala_descramble(rs41_status_pos_ + 2) | (vaisala_descramble(rs41_status_pos_ + 3) << 8);
    } else if (type_ == Type::Meteomodem_M20) {
        return reader_bi_m.read(0x15 * 8, 8);
    } else if (type_ == Type::Meteoradiy_MRZ) {
        // No running frame counter: the GPS time of day in seconds stands in for one.
        return mrz_byte(MRZ_pos_TIME) * 3600 + mrz_byte(MRZ_pos_TIME + 1) * 60 + mrz_byte(MRZ_pos_TIME + 2);
    } else if (type_ == Type::Meisei_iMS100) {
        return ims_w_[IMS_w_counter];
    } else if (type_ == Type::Graw_DFM) {
        return state_ ? state_->dfm.seconds : 0;  // time of day of the last complete position
    } else {
        return 0;  // Unknown
    }
}
uint8_t Packet::getFwVerM20() const {
    size_t pos_fw = 0x43;
    int flen = reader_bi_m.read(0, 8);
    if (flen != 0x45) {
        int auxLen = flen - 0x45;
        if (auxLen < 0) {
            pos_fw = flen - 2;
        }
    }
    return reader_bi_m.read(pos_fw, 8);
}

float Packet::get_pressure() const {
    float pressure = 0.0f;
    if (type_ == Type::Meteomodem_M20) {
        float hPa = 0.0f;
        uint32_t val = ((uint32_t)reader_bi_m.read(0x25 * 8, 8) << 8) | (uint32_t)reader_bi_m.read(0x24 * 8, 8);  // cf. DF9DQ
        uint8_t p0 = 0x00;
        uint8_t fwVer = getFwVerM20();
        if (fwVer >= 0x07) {  // SPI1_P[0]
            p0 = reader_bi_m.read(0x16 * 8, 8);
        }
        val = (val << 8) | p0;

        if (val > 0) {
            hPa = val / (float)(16 * 256);  // 4096=0x1000
        }
        if (hPa > 2560.0f) {  // val > 0xA00000
            hPa = -1.0f;
        }
        pressure = hPa;
    } else if (type_ == Type::Vaisala_RS41_SG && rs41_meas_ok_ && !rs41_meas_short_ && state_) {
        uint32_t meas_p[3];
        for (size_t i = 0; i < 3; i++) {
            const uint32_t p = rs41_meas_pos_ + 2 + 3 * (9 + i);
            meas_p[i] = vaisala_descramble(p) |
                        (vaisala_descramble(p + 1) << 8) |
                        (vaisala_descramble(p + 2) << 16);
        }
        const int16_t fx = static_cast<int16_t>(
            vaisala_descramble(rs41_meas_pos_ + 2 + 38) |
            (vaisala_descramble(rs41_meas_pos_ + 2 + 39) << 8));
        pressure = state_->rs41.pressure(meas_p, fx);
    }
    return pressure;
}

temp_humid Packet::get_temp_humid() const {
    temp_humid result;
    result.humid = 0;
    result.temp = 0;

    if (type_ == Type::Meteomodem_M10) {
        // https://github.com/projecthorus/radiosonde_auto_rx/blob/master/demod/mod/m10mod.c
        //  temp:
        uint16_t ADC_Ti_raw = (reader_bi_m.read(0x49 * 8, 8) << 8) | reader_bi_m.read(0x48 * 8, 8) << 8;  // int.temp.diode, ref: 4095->1.5V
        if (ADC_Ti_raw != 0) {
            // internal
            float vti, ti;
            // INCH1A (temp.diode), slau144
            vti = ADC_Ti_raw / 4095.0 * 1.5;  // V_REF+ = 1.5V, no calibration
            ti = (vti - 0.986) / 0.00355;     // 0.986/0.00355=277.75, 1.5/4095/0.00355=0.1032
            result.temp = ti;
        }
        // NTC - Thermistor Shibaura PB5 - 41E
        float p0 = 1.07303516e-03,
              p1 = 2.41296733e-04,
              p2 = 2.26744154e-06,
              p3 = 6.52855181e-08;
        // T/K = 1/( p0 + p1*ln(R) + p2*ln(R)^2 + p3*ln(R)^3 )

        // range/scale 0, 1, 2:                        // M10-pcb
        float Rs_T[3] = {12.1e3, 36.5e3, 475.0e3};  // bias/series
        float Rp[3] = {1e20, 330.0e3, 2000.0e3};    // parallel, Rp[0]=inf

        uint8_t scT;      // {0,1,2}, range/scale voltage divider
        uint16_t ADC_RT;  // ADC12 P6.7(A7) , adr_0377h,adr_0376h
        // uint16_t Tcal[2];  // adr_1000h[scT*4]

        float adc_max = 4095.0;  // ADC12
        float x, R;
        float T = 0;  // T/Kelvin

        scT = reader_bi_m.read(0x3E * 8, 8);  // adr_0455h
        ADC_RT = (reader_bi_m.read(0x40 * 8, 8) << 8) | reader_bi_m.read(0x3F * 8, 8);
        if (ADC_RT != 0) {
            ADC_RT -= 0xA000;
            // Tcal[0] = (reader_bi_m.read(0x42 * 8, 8) << 8) | reader_bi_m.read(0x41 * 8, 8);
            // Tcal[1] = (reader_bi_m.read(0x44 * 8, 8) << 8) | reader_bi_m.read(0x43 * 8, 8);

            x = (adc_max - ADC_RT) / ADC_RT;  // (Vcc-Vout)/Vout
            if (scT < 3)
                R = Rs_T[scT] / (x - Rs_T[scT] / Rp[scT]);
            else
                R = -1;

            if (R > 0) T = 1 / (p0 + p1 * log(R) + p2 * log(R) * log(R) + p3 * log(R) * log(R) * log(R));
            result.temp = T - 273.15;
        }

        // humidity:
        // get count rh:
        float TBCCR1 = (reader_bi_m.read(0x35 * 8, 8) | (reader_bi_m.read(0x36 * 8, 8) << 8) | (reader_bi_m.read(0x37 * 8, 8) << 16)) / 1000.0;
        // get count 55:
        float TBCREF = (reader_bi_m.read(0x32 * 8, 8) | (reader_bi_m.read(0x33 * 8, 8) << 8) | (reader_bi_m.read(0x34 * 8, 8) << 16)) / 1000.0;
        if (TBCREF != 0) {
            float cRHc55 = TBCCR1 / TBCREF;  //;get_count_RH(gpx) / get_count_55(gpx);  // CalRef 55%RH , T=20C ?
            // get_Tntc2: --unused.
            // float Rs = 22.1e3;  // P5.6=Vcc
            // float R25 = 2.2e3;
            // float b = 3650.0;           // B/Kelvin
            // float T25 = 25.0 + 273.15;  // T0=25C, R0=R25=5k
            // -> Steinhart-Hart coefficients (polyfit):

            // cRHc55_RH:
            // float TH = get_Tntc2(gpx); --unused
            float rh = (cRHc55 - 0.8955) / 0.002;  // UPSI linear transfer function
            // temperature compensation
            float T0 = 0.0, T1 = -30.0;                                   // T/C
            if (result.temp < T0) rh += T0 - result.temp / 5.5;           // approx/empirical
            if (result.temp < T1) rh *= 1.0 + (T1 - result.temp) / 75.0;  // approx/empirical
            if (rh < 0.0) rh = 0.0;
            if (rh > 100.0) rh = 100.0;
            result.humid = rh;
        }
    }

    if (type_ == Type::Vaisala_RS41_SG && rs41_meas_ok_ && state_) {
        uint32_t meas[9];
        for (size_t i = 0; i < 9; i++) {
            const uint32_t p = rs41_meas_pos_ + 2 + (3 * i);
            meas[i] = vaisala_descramble(p) |
                      (vaisala_descramble(p + 1) << 8) |
                      (vaisala_descramble(p + 2) << 16);
        }
        float Tc = 0.0f;
        if (state_->rs41.temperature(meas, false, Tc)) {
            result.temp = Tc;
            result.humid = state_->rs41.humidity(meas, Tc);
        }
    }

    if (type_ == Type::Meteomodem_M20) {
        float p0 = 1.07303516e-03,
              p1 = 2.41296733e-04,
              p2 = 2.26744154e-06,
              p3 = 6.52855181e-08;
        float Rs[3] = {12.1e3, 36.5e3, 475.0e3};  // bias/series
        float Rp[3] = {1e20, 330.0e3, 2000.0e3};  // parallel, Rp[0]=inf
        uint8_t scT = 0;                          // {0,1,2}, range/scale voltage divider
        uint16_t ADC_RT;                          // ADC12
        // ui16_t Tcal[2];

        float x, R;
        float T = 0;  // T/Kelvin
        uint32_t b2 = reader_bi_m.read(0x5 * 8, 8);
        uint32_t b1 = reader_bi_m.read(0x4 * 8, 8);
        ADC_RT = (b2 << 8) | b1;
        if (ADC_RT > 8191) {
            scT = 2;
            ADC_RT -= 8192;
        } else if (ADC_RT > 4095) {
            scT = 1;
            ADC_RT -= 4096;
        } else {
            scT = 0;
        }  // also if (ADC_RT>>12)&3 == 3
        // ADC12 , 4096 = 1<<12, max: 4095
        x = (4095.0 - ADC_RT) / ADC_RT;  // (Vcc-Vout)/Vout = Vcc/Vout - 1
        R = Rs[scT] / (x - Rs[scT] / Rp[scT]);
        if (R > 0) T = 1.0 / (p0 + p1 * log(R) + p2 * log(R) * log(R) + p3 * log(R) * log(R) * log(R));
        if (T - 273.15 < -120.0 || T - 273.15 > 60.0) T = 0;  // T < -120C, T > 60C invalid
        result.temp = T - 273.15;                             // celsius

        // humidity
        // humi helper tntc2:
        float Rsq = 22.1e3;         // P5.6=Vcc
        float R25 = 2.2e3;          // 0.119e3; //2.2e3;
        float b = 3650.0;           // B/Kelvin
        float T25 = 25.0 + 273.15;  // T0=25C, R0=R25=5k
        // -> Steinhart-Hart coefficients (polyfit):
        T = 0.0;            // T/Kelvin
        uint16_t ADC_ntc0;  // M10: ADC12 P6.4(A4)
        float xq, Rq;
        uint32_t bq2 = reader_bi_m.read(0x7 * 8, 8);
        uint32_t bq1 = reader_bi_m.read(0x6 * 8, 8);
        ADC_ntc0 = (bq2 << 8) | bq1;          // M10: 0x40,0x3F
        xq = (4095.0 - ADC_ntc0) / ADC_ntc0;  // (Vcc-Vout)/Vout
        Rq = Rsq / xq;
        if (Rq > 0) T = 1.0 / (1.0 / T25 + 1.0 / b * log(Rq / R25));

        // really the humidity
        float TU = T - 273.15;
        float RH = -1.0f;
        float xqq;

        uint16_t humval = ((uint32_t)reader_bi_m.read(0x03 * 8, 8) << 8) | (uint32_t)reader_bi_m.read(0x02 * 8, 8);
        uint16_t rh_cal = ((uint32_t)reader_bi_m.read(0x30 * 8, 8) << 8) | (uint32_t)reader_bi_m.read(0x2F * 8, 8);
        float humidityCalibration = 6.4e8f / (rh_cal + 80000.0f);
        xqq = (humval + 80000.0f) * humidityCalibration * (1.0f - 5.8e-4f * (TU - 25.0f));
        xqq = 4.16e9f / xqq;
        xqq = 10.087f * xqq * xqq * xqq - 211.62f * xqq * xqq + 1388.2f * xqq - 2797.0f;
        RH = -1.0f;
        if (humval < 48000) {
            if (xqq > -20.0f && xqq < 120.f) {
                RH = xqq;
                if (RH < 0.0f) RH = 0.0f;
                if (RH > 100.0f) RH = 100.0f;
            }
        }
        result.humid = RH;
    }

    if (type_ == Type::Meteoradiy_MRZ) {
        const int ofs = mrz_latlon() ? -3 : 0;
        result.temp = mrz_i16(MRZ_pos_T16 + ofs) / 100.0f;
        result.humid = mrz_i16(MRZ_pos_H16 + ofs) / 100.0f;
    }

    if (type_ == Type::Meisei_iMS100 && state_)
        result = state_->ims100.ptu(*this);  // needs the calibration from earlier frames

    if (type_ == Type::Graw_DFM && state_)
        result.temp = state_->dfm.temperature();  // from the config channels of earlier frames

    return result;
}

std::string Packet::type_string() const {
    switch (type_) {
        case Type::Unknown:
            return "Unknown";
        case Type::Meteomodem_unknown:
            return "Meteomodem ???";
        case Type::Meteomodem_M10:
            return "Meteomodem M10";
        case Type::Meteomodem_M20:
            return "Meteomodem M20";
        case Type::Meteomodem_M2K2:
            return "Meteomodem M2K2";
        case Type::Vaisala_RS41_SG:
            if (state_)
                return state_->rs41.type_string();
            return rs41_encrypted_ ? "Vaisala RS41-SGM" : "Vaisala RS41";
        case Type::Meteoradiy_MRZ:
            return "Meteo-Radiy MRZ";
        case Type::Meisei_iMS100:
            return "Meisei iMS-100";
        case Type::Graw_DFM:
            return state_ ? state_->dfm.type_string() : "GRAW DFM";
        default:
            return "? 0x" + symbols_formatted().data.substr(0, 6);
    }
}

std::string Packet::serial_number() const {
    if (type_ == Type::Meteomodem_M10) {
        // See https://github.com/rs1729/RS/blob/master/m10/m10x.c line 606
        // Starting at byte #93: 00000000 11111111 22222222 33333333 44444444
        //                           CCCC          AAAABBBB
        //                                                  44444444 33333333
        //                                                  DDDEEEEE EEEEEEEE

        return to_string_hex(reader_bi_m.read(93 * 8 + 16, 4), 1) +
               to_string_dec_uint(reader_bi_m.read(93 * 8 + 20, 4), 2, '0') + " " +
               to_string_hex(reader_bi_m.read(93 * 8 + 4, 4), 1) + " " +
               to_string_dec_uint(reader_bi_m.read(93 * 8 + 24, 3), 1) +
               to_string_dec_uint(reader_bi_m.read(93 * 8 + 27, 13), 4, '0');
    } else if (type_ == Type::Vaisala_RS41_SG) {
        if (!rs41_status_ok_ && state_ && state_->rs41.serial[0])
            return state_->rs41.serial;
        if (!rs41_status_pos_)
            return "?";
        std::string serial_id;
        for (uint8_t i = 0; i < 8; i++) {
            const uint8_t achar = vaisala_descramble(rs41_status_pos_ + 4 + i);
            serial_id += (achar >= 32 && achar <= 126) ? static_cast<char>(achar) : '?';
        }
        return serial_id;
    } else if (type_ == Type::Meteomodem_M20) {
        // Inspired by https://raw.githubusercontent.com/projecthorus/radiosonde_auto_rx/master/demod/mod/m20mod.c
        uint32_t sn = reader_bi_m.read(0x12 * 8, 8) | (reader_bi_m.read(0x13 * 8, 8) << 8) | (reader_bi_m.read(0x14 * 8, 8) << 16);
        return to_string_dec_uint(sn);  // Serial is 3 bytes at byte #12
    } else if (type_ == Type::Meteoradiy_MRZ) {
        // no frame carries the whole serial, see serial_part()
        if (state_ && state_->mrz_serial[0] && state_->mrz_serial[1])
            return "MRZ-" + to_string_dec_uint(state_->mrz_serial[0]) + "-" + to_string_dec_uint(state_->mrz_serial[1]);
        return "MRZ";
    } else if (type_ == Type::Meisei_iMS100) {
        // the serial comes in the config values, see IMS100Config
        return (state_ && state_->ims100.serial) ? "IMS100-" + to_string_dec_uint(state_->ims100.serial) : "IMS100";
    } else if (type_ == Type::Graw_DFM) {
        // the serial comes in the config channels, see DFMState
        return (state_ && state_->dfm.serial) ? "DFM-" + to_string_dec_uint(state_->dfm.serial) : "DFM";
    } else {
        return "?";
    }
}

uint32_t Packet::serial_part(const size_t part) const {
    if (type_ == Type::Meteoradiy_MRZ && part < 2 &&
        (mrz_byte(MRZ_pos_CNT1) & 0x0F) == 0xC + part)
        return (uint32_t)mrz_i32(MRZ_pos_CFG + (mrz_latlon() ? -3 : 0));
    return NO_VALUE;
}

FormattedSymbols Packet::symbols_formatted() const {
    if (type_ == Type::Vaisala_RS41_SG) {
        const uint32_t frame_end = RS41_HDR_LEN + packet_.size() / 8;
        std::string hex_data{"8635F44093DF1A60"};  // 8-byte descrambled RS41 header
        hex_data.reserve(frame_end * 2);
        for (uint32_t i = RS41_HDR_LEN; i < frame_end; i++)
            hex_data += to_string_hex(vaisala_descramble(i), 2);
        return {hex_data, {}};
    } else if (type_ == Type::Meteoradiy_MRZ) {
        // MRZ is plain Manchester, which the biphase-mark view below turns into all-ones:
        // log the frame bytes instead, AA BF 35 ... up to and including the CRC.
        const size_t frame_bytes = (mrz_latlon() ? MRZ_crclen_LATLON : MRZ_crclen_ECEF) + 3;
        std::string hex_data;
        hex_data.reserve(frame_bytes * 2);
        for (size_t k = 0; k < frame_bytes; k++)
            hex_data += to_string_hex(mrz_byte(k), 2);
        return {hex_data, {}};
    } else if (type_ == Type::Meisei_iMS100) {
        // the 24 words after BCH decoding, laid out as meisei100mod.c -r prints them
        std::string hex_data{"049DCE"};
        hex_data.reserve(6 * 2 + 24 * 5 + 2);
        for (size_t i = 0; i < 24; i++) {
            if (i == 12) hex_data += " FB6230";
            hex_data += " " + to_string_hex(ims_w_[i], 4);
        }
        return {hex_data, {}};
    } else if (type_ == Type::Graw_DFM) {
        // config and data nibbles after Hamming decoding, as dfm09mod.c --ecc -r prints them
        std::string hex_data;
        hex_data.reserve(33 + 4);
        for (size_t b = 0; b < 3; b++) {
            if (b) hex_data += "  ";
            for (size_t i = 0; i < (b ? 13u : 7u); i++)
                hex_data += to_string_hex(dfm_nibble(b, i), 1);
        }
        return {hex_data, {}};
    } else {
        return format_symbols(decoder_);
    }
}

bool Packet::crc_ok() const {
    switch (type_) {
        case Type::Meteomodem_M10:
            return crc_ok_M10();
        case Type::Vaisala_RS41_SG:
            return crc_ok_RS41();
        case Type::Meteomodem_M20:
            return check_ok_M20();
        case Type::Meteoradiy_MRZ:
            return crc_ok_MRZ();
        case Type::Meisei_iMS100:
            return ims_ok_ && ims_gps_ok_;
        case Type::Graw_DFM:
            return dfm_ok_[0] && dfm_ok_[1] && dfm_ok_[2];
        default:
            return true;  // euquiq: it was false, but if no crc routine, then no way to check
    }
}

bool Packet::check_ok_M20() const {
    uint8_t b1 = reader_bi_m.read(0, 8);
    uint8_t b2 = reader_bi_m.read(8, 8);
    if ((b1 != 0x45 && b1 != 0x43) || b2 != 0x20)
        return false;
    if (packet_.size() / 8 < b1)
        return false;
    return true;
}

bool Packet::crc_ok_MRZ() const {
    const size_t crclen = mrz_latlon() ? MRZ_crclen_LATLON : MRZ_crclen_ECEF;
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < crclen; i++) {
        crc ^= mrz_byte(MRZ_pos_CNT1 + i);
        for (int j = 0; j < 8; j++)
            crc = (crc & 0x0001) ? ((crc >> 1) ^ 0xA001) : (crc >> 1);
    }
    return crc == (uint16_t)mrz_i16(MRZ_pos_CNT1 + crclen);
}

// MRZ frame byte k, read straight from the chips: MRZ is plain Manchester, not the
// biphase-mark of reader_bi_m. The packet starts right after the 44-chip header, which
// already carries frame byte 0 (0xAA) and the top six bits of byte 1 (101111); from there
// every data bit is a chip pair, "10" = 1 and "01" = 0, so its value is the first chip.
// Bits are sent most significant first.
uint8_t Packet::mrz_byte(const size_t k) const {
    if (k == 0)
        return 0xAA;
    uint8_t value = 0;
    for (int i = 0; i < 8; i++) {
        const int bit = 8 * (int)k - 14 + i;
        const uint8_t b = (bit < 0) ? ((0xBC >> (7 - i)) & 1) : packet_[2 * bit];
        value = (value << 1) | b;
    }
    return value;
}

int32_t Packet::mrz_i32(const size_t k) const {  // little-endian
    return (int32_t)(mrz_byte(k) | (mrz_byte(k + 1) << 8) | (mrz_byte(k + 2) << 16) | ((uint32_t)mrz_byte(k + 3) << 24));
}

int16_t Packet::mrz_i16(const size_t k) const {  // little-endian
    return (int16_t)(mrz_byte(k) | (mrz_byte(k + 1) << 8));
}

bool Packet::mrz_latlon() const {
    return mrz_byte(30) == 0xFF && mrz_byte(31) == 0xFF;
}

// each data block has a 2 byte header, data, and 2 byte tail:
//  1st byte: block ID
//  2nd byte: data length (without header or tail)
//  <data>
//  2 bytes CRC16 over the data.
bool Packet::crc_ok_RS41() const  // check CRC for the data blocks we need
{
    if (!rs41_status_ok_) return false;
    if (rs41_encrypted_) return true;  // RS41-SGM encrypted: status block is plaintext, rest is 0x80 ciphertext
    return rs41_meas_ok_ && rs41_gps_ok_;
}

// Checks CRC16 on an RS41 field at canonical frame byte offset field_start:
bool Packet::crc16rs41(uint32_t field_start) const {
    const uint32_t frame_end = RS41_HDR_LEN + packet_.size() / 8;
    if (field_start < RS41_HDR_LEN || field_start + 4 > frame_end)
        return false;

    const uint8_t length = vaisala_descramble(field_start + 1);
    if (field_start + 4 + length > frame_end)
        return false;  // Out of packet!

    int crc16poly = 0x1021;
    int rem = 0xFFFF;
    for (uint32_t b = 0; b < length; b++) {
        const int xbyte = vaisala_descramble(field_start + 2 + b);
        rem ^= (xbyte << 8);
        for (int j = 0; j < 8; j++) {
            if (rem & 0x8000) {
                rem = (rem << 1) ^ crc16poly;
            } else {
                rem = (rem << 1);
            }
            rem &= 0xFFFF;
        }
    }
    const int crcok = vaisala_descramble(field_start + 2 + length) |
                      (vaisala_descramble(field_start + 2 + length + 1) << 8);
    return crcok == rem;
}

bool Packet::crc_ok_M10() const {
    uint16_t cs{0};
    uint32_t c0, c1, t, t6, t7, s, b;

    for (size_t i = 0; i < packet_.size(); i++) {
        b = packet_[i];
        c1 = cs & 0xFF;

        // B
        b = (b >> 1) | ((b & 1) << 7);
        b ^= (b >> 2) & 0xFF;

        // A1
        t6 = (cs & 1) ^ ((cs >> 2) & 1) ^ ((cs >> 4) & 1);
        t7 = ((cs >> 1) & 1) ^ ((cs >> 3) & 1) ^ ((cs >> 5) & 1);
        t = (cs & 0x3F) | (t6 << 6) | (t7 << 7);

        // A2
        s = (cs >> 7) & 0xFF;
        s ^= (s >> 2) & 0xFF;

        c0 = b ^ t ^ s;

        cs = ((c1 << 8) | c0) & 0xFFFF;
    }

    return ((cs & 0xFFFF) == ((packet_[0x63] << 8) | (packet_[0x63 + 1])));
}

} /* namespace sonde */
