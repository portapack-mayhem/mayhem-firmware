/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#include "ui_aprs_rx.hpp"

#include "audio.hpp"
#include "rtc_time.hpp"
#include "baseband_api.hpp"
#include "string_format.hpp"
#include "portapack_persistent_memory.hpp"
#include "file_path.hpp"

#include <cctype>
#include <cstdlib>

using namespace portapack;

namespace ui::external_app::aprs_rx {

namespace parser {

static float parse_lat_str_cmp(const std::string& lat_str) {
    return 90.0 - ((lat_str.at(0) - 33) * (91 * 91 * 91) + (lat_str.at(1) - 33) * (91 * 91) + (lat_str.at(2) - 33) * 91 + (lat_str.at(3))) / 380926.0;
}

static float parse_lng_str_cmp(const std::string& lng_str) {
    return -180.0 + ((lng_str.at(0) - 33) * (91 * 91 * 91) + (lng_str.at(1) - 33) * (91 * 91) + (lng_str.at(2) - 33) * 91 + (lng_str.at(3))) / 190463.0;
}

static bool is_digits(const std::string& str) {
    return str.find_last_not_of("0123456789") == std::string::npos;
}

static uint8_t parse_digits(const std::string& str) {
    if (str.at(0) == ' ') {
        return 0;
    }
    uint8_t end = str.find_last_not_of(' ') + 1;
    std::string sub = str.substr(0, end);

    if (!is_digits(sub)) {
        return 0;
    } else {
        return atoi(sub.c_str());
    }
}

static float parse_lat_str(const std::string& lat_str) {
    float lat = 0.0;

    std::string str_lat_deg = lat_str.substr(0, 2);
    std::string str_lat_min = lat_str.substr(2, 2);
    std::string str_lat_hund = lat_str.substr(5, 2);
    std::string dir = lat_str.substr(7, 1);

    uint8_t lat_deg = parse_digits(str_lat_deg);
    uint8_t lat_min = parse_digits(str_lat_min);
    uint8_t lat_hund = parse_digits(str_lat_hund);

    lat += lat_deg;
    lat += (lat_min + (lat_hund / 100.0)) / 60.0;

    if (dir.c_str()[0] == 'S') {
        lat = -lat;
    }

    return lat;
}

static float parse_lng_str(std::string& lng_str) {
    float lng = 0.0;

    std::string str_lng_deg = lng_str.substr(0, 3);
    std::string str_lng_min = lng_str.substr(3, 2);
    std::string str_lng_hund = lng_str.substr(6, 2);
    std::string dir = lng_str.substr(8, 1);

    uint8_t lng_deg = parse_digits(str_lng_deg);
    uint8_t lng_min = parse_digits(str_lng_min);
    uint8_t lng_hund = parse_digits(str_lng_hund);

    lng += lng_deg;
    lng += (lng_min + (lng_hund / 100.0)) / 60.0;

    if (dir.c_str()[0] == 'W') {
        lng = -lng;
    }

    return lng;
}

static uint8_t get_mic_e_lat_digit(uint8_t ascii) {
    if (ascii >= '0' && ascii <= '9') {
        return ascii;
    }
    if (ascii >= 'A' && ascii <= 'J') {
        return ascii - 17;
    }
    if (ascii >= 'P' && ascii <= 'Y') {
        return ascii - 32;
    }
    if (ascii == 'K' || ascii == 'L' || ascii == 'Z') {
        return ' ';
    }

    return '\0';
}

static bool is_mic_e_lat_N(uint8_t ascii) {
    return ascii >= 'P' && ascii <= 'Z';
}

static bool is_mic_e_lng_W(uint8_t ascii) {
    return ascii >= 'P' && ascii <= 'Z';
}

static uint8_t get_mic_e_lng_offset(uint8_t ascii) {
    return (ascii >= 'P' && ascii <= 'Z') ? 100 : 0;
}

static std::string get_digipeaters_formatted(aprs::APRSPacket& packet) {
    uint8_t position = aprs::APRSPacket::DIGIPEATER_START;
    bool has_more = packet.parse_address(aprs::APRSPacket::SOURCE_START, aprs::REPEATER);
    if (!has_more) {
        return "";
    }
    std::string repeaters = ",";
    while (has_more) {
        has_more = packet.parse_address(position, aprs::REPEATER);
        repeaters += std::string(packet.address_str());

        position += aprs::APRSPacket::ADDRESS_SIZE;

        if (has_more) {
            repeaters += ",";
        }
    }

    return repeaters;
}

static uint8_t get_number_of_digipeaters(aprs::APRSPacket& packet) {
    uint8_t position = aprs::APRSPacket::DIGIPEATER_START;
    bool has_more = packet.parse_address(aprs::APRSPacket::SOURCE_START, aprs::REPEATER);
    uint8_t repeaters = 0;
    while (has_more) {
        has_more = packet.parse_address(position, aprs::REPEATER);
        position += aprs::APRSPacket::ADDRESS_SIZE;
        repeaters++;
    }

    return repeaters;
}

static uint8_t get_information_start_index(aprs::APRSPacket& packet) {
    return aprs::APRSPacket::DIGIPEATER_START + (get_number_of_digipeaters(packet) * aprs::APRSPacket::ADDRESS_SIZE) + 2;
}

static std::string get_information_text_formatted(aprs::APRSPacket& packet) {
    std::string information_text = "";
    for (uint8_t i = get_information_start_index(packet); i < packet.size() - 2; i++) {
        information_text += static_cast<char>(packet[i]);
    }

    return information_text;
}

static std::string get_stream_text(aprs::APRSPacket& packet) {
    // get_digipeaters_formatted will add the "," to the beginning if there are digipeaters
    return packet.get_source_formatted() + ">" + packet.get_destination_formatted() + get_digipeaters_formatted(packet) + ":" + get_information_text_formatted(packet);
}

static char get_data_type_identifier(aprs::APRSPacket& packet) {
    char ident = '\0';
    for (uint8_t i = get_information_start_index(packet); i < packet.size() - 2; i++) {
        ident = static_cast<char>(packet[i]);
        break;
    }
    return ident;
}

static bool has_position(aprs::APRSPacket& packet) {
    char ident = get_data_type_identifier(packet);

    return ident == '!' ||
           ident == '=' ||
           ident == '/' ||
           ident == '@' ||
           ident == ';' ||
           ident == '`' ||
           ident == '\'' ||
           ident == 0x1d ||
           ident == 0x1c;
}

static void parse_mic_e_format(aprs::APRSPacket& packet, aprs_pos& pos) {
    std::string lat_str = "";

    bool is_north = false;
    bool is_west = false;
    uint8_t lng_offset = 0;
    for (uint8_t i = aprs::APRSPacket::DESTINATION_START; i < aprs::APRSPacket::DESTINATION_START + aprs::APRSPacket::ADDRESS_SIZE - 1; i++) {
        uint8_t ascii = static_cast<uint8_t>(packet[i]) >> 1;

        lat_str += get_mic_e_lat_digit(ascii);

        if (i - aprs::APRSPacket::DESTINATION_START == 3) {
            lat_str += ".";
            is_north = is_mic_e_lat_N(ascii);
        }
        if (i - aprs::APRSPacket::DESTINATION_START == 4) {
            lng_offset = get_mic_e_lng_offset(ascii);
        }
        if (i - aprs::APRSPacket::DESTINATION_START == 5) {
            is_west = is_mic_e_lng_W(ascii);
        }
    }
    if (is_north) {
        lat_str += "N";
    } else {
        lat_str += "S";
    }

    pos.latitude = parse_lat_str(lat_str);

    float lng = 0.0;
    uint8_t information_start = get_information_start_index(packet) + 1;
    for (uint8_t i = information_start; i < information_start + 3 && i < packet.size() - 2; i++) {
        uint8_t ascii = static_cast<uint8_t>(packet[i]);

        if (i - information_start == 0) {  // deg
            ascii -= 28;
            ascii += lng_offset;

            if (ascii >= 180 && ascii <= 189) {
                ascii -= 80;
            } else if (ascii >= 190 && ascii <= 199) {
                ascii -= 190;
            }

            lng += ascii;
        } else if (i - information_start == 1) {  // min
            ascii -= 28;
            if (ascii >= 60) {
                ascii -= 60;
            }
            lng += ascii / 60.0;
        } else if (i - information_start == 2) {  // hundredth minutes
            ascii -= 28;

            lng += (ascii / 100.0) / 60.0;
        }
    }

    if (is_west) {
        lng = -lng;
    }

    pos.longitude = lng;
}

static aprs_pos get_position(aprs::APRSPacket& packet) {
    aprs_pos pos{0, 0, 0, 0};

    char ident = get_data_type_identifier(packet);
    std::string info_text = get_information_text_formatted(packet);

    std::string lat_str, lng_str;
    char first;
    bool is_mic_e_format = false;
    std::string::size_type start = 0;

    switch (ident) {
        case '/':
        case '@':
            start = 8;
            break;
        case '=':
        case '!':
            start = 1;
            break;
        case ';':
            start = 18;
            break;
        case '`':
        case '\'':
        case 0x1c:
        case 0x1d:
            is_mic_e_format = true;
            break;
        default:
            return pos;
    }
    if (is_mic_e_format) {
        parse_mic_e_format(packet, pos);
    } else {
        if (start < info_text.size()) {
            first = info_text.at(start);

            if (std::isdigit(first)) {
                if (start + 18 < info_text.size()) {
                    lat_str = info_text.substr(start, 8);
                    pos.sym_table_id = info_text.at(start + 8);
                    lng_str = info_text.substr(start + 9, 9);
                    pos.symbol_code = info_text.at(start + 18);

                    pos.latitude = parse_lat_str(lat_str);
                    pos.longitude = parse_lng_str(lng_str);
                }

            } else {
                if (start + 9 < info_text.size()) {
                    pos.sym_table_id = info_text.at(start);
                    lat_str = info_text.substr(start + 1, 4);
                    lng_str = info_text.substr(start + 5, 4);
                    pos.symbol_code = info_text.at(start + 9);

                    pos.latitude = parse_lat_str_cmp(lat_str);
                    pos.longitude = parse_lng_str_cmp(lng_str);
                }
            }
        }
    }

    return pos;
}

}  // namespace parser

void APRSLogger::log_raw_data(const std::string& data) {
    log_file.write_entry(data);
}

}  // namespace ui::external_app::aprs_rx

namespace ui {

template <>
void RecentEntriesTable<external_app::aprs_rx::APRSRecentEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    using namespace external_app::aprs_rx;

    Color target_color;
    // auto entry_age = entry.age;

    target_color = Theme::getInstance()->fg_green->foreground;

    std::string entry_string = "";

    entry_string += entry.source_formatted;
    entry_string.resize(columns.at(0).second, ' ');
    entry_string += "        ";
    entry_string += (entry.hits <= 999 ? to_string_dec_uint(entry.hits, 4) : "999+");
    entry_string += " ";
    entry_string += entry.time_string;

    painter.draw_string(
        target_rect.location(),
        style,
        entry_string);

    if (entry.has_position) {
        painter.draw_bitmap(target_rect.location() + Point(12 * 8, 0), bitmap_target, target_color, style.background);
    }
}

}  // namespace ui

namespace ui::external_app::aprs_rx {

void APRSRxView::focus() {
    options_region.focus();
}

APRSRxView::APRSRxView(NavigationView& nav, Rect parent_rect)
    : View(parent_rect), nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_aprs_rx);

    add_children({&rssi,
                  &channel,
                  &field_rf_amp,
                  &field_lna,
                  &field_vga,
                  &field_volume,
                  &options_region,
                  &field_frequency,
                  &record_view,
                  &console});

    // DEBUG
    record_view.on_error = [&nav](std::string message) {
        nav.display_modal("Error", message);
    };

    record_view.set_sampling_rate(24000);

    options_region.on_change = [this](size_t, int32_t i) {
        field_frequency.on_change = [this](rf::Frequency f) { (void)f; };
        if (i == 0) {  // MAN Manual setting
            field_frequency.set_value(aprs_rx_freq);
        } else if (i == 1) {  // NA - North America - is also the default
            field_frequency.set_value(144390000);
        } else if (i == 2) {  // NZ
            field_frequency.set_value(144575000);
        } else if (i == 3) {  // JAP
            field_frequency.set_value(144640000);
        } else if (i == 4) {  // PHI
            field_frequency.set_value(144740000);
        } else if (i == 5) {  // EUR
            field_frequency.set_value(144800000);
        } else if (i == 6) {  // THA
            field_frequency.set_value(144900000);
        } else if (i == 7) {  // AUS
            field_frequency.set_value(145175000);
        } else if (i == 8) {  // BR
            field_frequency.set_value(145570000);
        } else if (i == 9) {  // ISS
            field_frequency.set_value(145825000);
        }
        options_region_id = i;
        receiver_model.set_target_frequency(field_frequency.value());  // Retune
        field_frequency.on_change = [this](rf::Frequency f) {
            aprs_rx_freq = f;
            options_region.set_selected_index(0, true);
        };
    };

    field_frequency.set_step(100);
    field_frequency.on_edit = [this]() {
        auto freq_view = nav_.push<FrequencyKeypadView>(field_frequency.value());
        freq_view->on_changed = [this](rf::Frequency f) {
            aprs_rx_freq = f;
            field_frequency.set_value(f);
        };
    };

    // Note: setting the region is also going to sef field_frequency.on_change
    options_region.set_selected_index(options_region_id, true);

    logger = std::make_unique<APRSLogger>();
    if (logger)
        logger->append(logs_dir / u"APRS.TXT");

    baseband::set_aprs(1200);

    audio::set_rate(audio::Rate::Hz_24000);
    audio::output::start();

    receiver_model.enable();
}

void APRSRxView::on_freqchg(int64_t freq) {
    field_frequency.set_value(freq);
    aprs_rx_freq = freq;
    options_region.set_selected_index(0, true);
}

void APRSRxView::on_packet(const APRSPacketMessage* message) {
    std::string str_console = "\x1B";

    aprs::APRSPacket packet = message->packet;

    std::string stream_text = parser::get_stream_text(packet);
    str_console += (char)((console_color++ & 3) + 9);
    str_console += stream_text;

    if (logger) {
        logger->log_raw_data(stream_text);
    }

    // if(reset_console){ //having more than one console causes issues when switching tabs where one is disabled, and the other enabled breaking the scoll setup.
    //	console.on_hide();
    //	console.on_show();
    //	reset_console = false;
    // }

    console.writeln(str_console);
}

void APRSRxView::on_data(uint32_t value, bool is_data) {
    std::string str_console = "\x1B";
    std::string str_byte = "";

    if (is_data) {
        // Colorize differently after message splits
        str_console += (char)((console_color & 3) + 9);

        if (value == '\n') {
            // Message split
            console.writeln("");
            console_color++;

            if (logger) {
                logger->log_raw_data(str_log);
                str_log = "";
            }
        } else {
            if ((value >= 32) && (value < 127)) {
                str_console += (char)value;  // Printable
                str_byte += (char)value;
            } else {
                str_console += "[" + to_string_hex(value, 2) + "]";  // Not printable
                str_byte += "[" + to_string_hex(value, 2) + "]";
            }

            console.write(str_console);

            if (logger) str_log += str_byte;
        }
    } else {
    }
}

void APRSRxView::on_show() {
    // some bug where the display scroll area is set to the entire screen when switching from the list tab with details showing back to the stream view.
    // reset_console = true;
}

APRSRxView::~APRSRxView() {
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
}

void APRSTableView::on_show_list() {
    details_view.hidden(true);
    recent_entries_view.hidden(false);
    send_updates = false;
    focus();
}

void APRSTableView::on_show_detail(const APRSRecentEntry& entry) {
    recent_entries_view.hidden(true);
    details_view.hidden(false);
    details_view.set_entry(entry);
    details_view.update();
    details_view.focus();
    detailed_entry_key = entry.key();
    send_updates = true;
}

APRSTableView::APRSTableView(NavigationView& nav, Rect parent_rec)
    : View(parent_rec), nav_{nav} {
    add_children({&recent_entries_view,
                  &details_view});

    hidden(true);

    details_view.hidden(true);

    recent_entries_view.set_parent_rect({0, 0, screen_width, screen_height - 40});
    details_view.set_parent_rect({0, 0, screen_width, screen_height - 40});

    recent_entries_view.on_select = [this](const APRSRecentEntry& entry) {
        this->on_show_detail(entry);
    };

    details_view.on_close = [this]() {
        this->on_show_list();
    };

    /*	for(size_t i = 0; i <32 ; i++){
                std::string id = "test" + i;
                auto& entry = ::on_packet(recent, i);
                entry.set_source_formatted(id);
        }

        recent_entries_view.set_dirty(); 	*/

    /*

        std::string str1 = "test1";
        std::string str12 = "test2";
        std::string str13 = "test2";

        auto& entry = ::on_packet(recent, 0x1);
        entry.set_source_formatted(str1);

        auto& entry2 = ::on_packet(recent, 0x2);
        entry2.set_source_formatted(str12);

        auto& entry3 = ::on_packet(recent, 0x2);
        entry2.set_source_formatted(str13);

        recent_entries_view.set_dirty();

        */
}

void APRSTableView::on_pkt(const APRSPacketMessage* message) {
    aprs::APRSPacket packet = message->packet;
    rtc::RTC datetime;
    std::string str_timestamp;
    std::string source_formatted = packet.get_source_formatted();
    std::string info_string = parser::get_stream_text(packet);

    rtc_time::now(datetime);
    auto& entry = ::on_packet(recent, packet.get_source());
    entry.reset_age();
    entry.inc_hit();
    str_timestamp = to_string_datetime(datetime, HMS);
    entry.set_time_string(str_timestamp);
    entry.set_info_string(info_string);

    entry.set_source_formatted(source_formatted);

    if (entry.has_position && !parser::has_position(packet)) {
        // maintain position info
    } else {
        entry.set_has_position(parser::has_position(packet));
        entry.set_pos(parser::get_position(packet));
    }

    if (entry.key() == details_view.entry().key()) {
        details_view.set_entry(entry);
        details_view.update();
    }

    recent_entries_view.set_dirty();
}

void APRSTableView::on_show() {
    on_show_list();
}

void APRSTableView::on_hide() {
    details_view.hidden(true);
}

void APRSTableView::focus() {
    recent_entries_view.focus();
}

APRSTableView::~APRSTableView() {
}

void APRSDetailsView::focus() {
    button_done.focus();
}

void APRSDetailsView::set_entry(const APRSRecentEntry& entry) {
    entry_copy = entry;
}

void APRSDetailsView::update() {
    if (!hidden()) {
        // uint32_t age = entry_copy.age;

        console.clear(true);
        console.write(entry_copy.info_string);

        button_see_map.hidden(!entry_copy.has_position);
    }

    if (send_updates)
        geomap_view->update_position(entry_copy.pos.latitude, entry_copy.pos.longitude, 0, 0, 0);
}

APRSDetailsView::~APRSDetailsView() {
}

APRSDetailsView::APRSDetailsView(
    NavigationView& nav) {
    add_children({&console,
                  &button_done,
                  &button_see_map});

    button_done.on_select = [this, &nav](Button&) {
        console.clear(true);
        this->on_close();
    };

    button_see_map.on_select = [this, &nav](Button&) {
        geomap_view = nav.push<GeoMapView>(
            entry_copy.source_formatted,
            0,  // entry_copy.pos.altitude,
            GeoPos::alt_unit::FEET,
            GeoPos::spd_unit::HIDDEN,
            entry_copy.pos.latitude,
            entry_copy.pos.longitude,
            0, /*entry_copy.velo.heading,*/
            [this]() {
                send_updates = false;
                hidden(false);
                update();
            });
        send_updates = true;
        hidden(true);
    };
};

APRSRXView::APRSRXView(NavigationView& nav)
    : nav_{nav} {
    add_children({&tab_view,
                  &view_stream,
                  &view_table});
}

void APRSRXView::focus() {
    tab_view.focus();
}

APRSRXView::~APRSRXView() {
}
}  // namespace ui::external_app::aprs_rx
