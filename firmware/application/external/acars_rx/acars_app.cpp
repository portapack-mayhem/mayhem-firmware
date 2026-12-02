/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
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

#include "baseband_api.hpp"
#include "portapack_persistent_memory.hpp"
#include "file_path.hpp"
#include "audio.hpp"

#include "acars_app.hpp"
using namespace portapack;

#include "string_format.hpp"
#include "utility.hpp"

namespace ui::external_app::acars_rx {

// ACARS frame field layout (0-based byte offsets):
//   [0]          SOH framing byte   (skipped)
//   [1..7]       Aircraft registration (7 chars)
//   [8]          STX framing byte   (skipped)
//   [9..10]      Label              (2 chars)
//   [11]         Block ID           (1 char)
//   [12..14]     Message number     (3 chars)
//   [15..20]     Flight ID          (6 chars)
//   [21..N-3]    Free-text payload  (variable)
//   [N-2..N-1]   CRC-16/CCITT      (2 bytes, MSB first, NOT part of payload)
//
// Minimum valid frame: 21-byte fixed header + 2 CRC bytes = 23 bytes.
// (A zero-length payload is legal per spec; we require at least 23 bytes.)
// Minimum frame text length (fixed header) before the CRC bytes.
static constexpr std::string::size_type kAcarsHeaderLen = 13;

// Reflected CRC-16/CCITT (poly 0x8408), as used by ACARS. Fed over the frame
// text and the two CRC bytes; a zero residue means the frame is good.
static uint16_t acars_crc_update(uint16_t crc, uint8_t b) {
    crc ^= b;
    for (int i = 0; i < 8; ++i)
        crc = (crc & 1) ? static_cast<uint16_t>((crc >> 1) ^ 0x8408) : static_cast<uint16_t>(crc >> 1);
    return crc;
}

AcarsDecoded acars_decode(const std::string& raw, uint8_t crc0, uint8_t crc1) {
    AcarsDecoded result;
    if (raw.size() < kAcarsHeaderLen) {
        result.txt = "ACARS message too short (" + std::to_string(raw.size()) +
                     " bytes, need " + std::to_string(kAcarsHeaderLen) + ")";
        return result;
    }

    // Verify CRC over the frame text plus both received CRC bytes (residue 0).
    uint16_t crc = 0x0000;
    for (char c : raw)
        crc = acars_crc_update(crc, static_cast<uint8_t>(c));
    crc = acars_crc_update(crc, crc0);
    crc = acars_crc_update(crc, crc1);
    result.crc_ok = (crc == 0);

    // Strip the odd-parity bit for display of the 7-bit text fields.
    std::string t = raw;
    for (auto& c : t)
        c = static_cast<char>(static_cast<uint8_t>(c) & 0x7f);

    result.reg = t.substr(1, 7);
    result.label = t.substr(9, 2);
    result.block_id = t[11];
    if (t.size() >= 15) result.msg_num = t.substr(12, 3);
    if (t.size() >= 21) result.flight_id = t.substr(15, 6);
    // Free-text payload follows the fixed header.
    if (t.size() > kAcarsHeaderLen)
        result.txt = t.substr(kAcarsHeaderLen);
    return result;
}

std::string acars_format(const AcarsDecoded& msg) {
    return std::string("ACARS Decoded Result\nCRC: ") + (msg.crc_ok ? "OK" : "FAIL") +
           "\nRegistration: " + msg.reg +
           "\nLabel: " + msg.label +
           "\nBlockID: " + msg.block_id +
           "\nMsgNum: " + msg.msg_num +
           "\nFlightID: " + msg.flight_id +
           "\nMessage: " + msg.txt;
}

void ACARSLogger::log_str(std::string msg) {
    log_file.write_entry(msg);
}

ACARSAppView::ACARSAppView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_acars);

    add_children({&rssi,
                  &channel,
                  &field_rf_amp,
                  &field_lna,
                  &field_vga,
                  &field_frequency,
                  &field_volume,
                  &check_log,
                  &console});

    receiver_model.enable();

    check_log.set_value(logging);
    check_log.on_select = [this](Checkbox&, bool v) {
        logging = v;
    };

    logger = std::make_unique<ACARSLogger>();
    if (logger)
        logger->append(logs_dir / u"ACARS.TXT");

    audio::set_rate(audio::Rate::Hz_24000);
    audio::output::start();
}

ACARSAppView::~ACARSAppView() {
    receiver_model.disable();
    baseband::shutdown();
}

void ACARSAppView::focus() {
    field_frequency.focus();
}

void ACARSAppView::on_packet(const ACARSPacketMessage* packet) {
    std::string console_info;
    if (packet->state == 255) {
        // got a packet, parse it, and display
        rtc::RTC datetime;
        rtc_time::now(datetime);
        console_info = to_string_datetime(datetime, HMS);
        console_info += ": ";
        std::string message{packet->message, packet->message + packet->msg_len};
        AcarsDecoded decoded = acars_decode(message, packet->crc[0], packet->crc[1]);
        console_info += acars_format(decoded);
        console.writeln(console_info);
        if (logger && logging)
            logger->log_str(console_info);
    } else {
        // debug message arrived
        console_info = "State: ";
        console_info += to_string_dec_int(packet->state);
        console_info += " lastbyte: ";
        console_info += to_string_dec_uint(packet->message[0]);
        console.writeln(console_info);
        if (logger && logging)
            logger->log_str(console_info);
    }
}

}  // namespace ui::external_app::acars_rx