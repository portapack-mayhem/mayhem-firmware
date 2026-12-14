/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
 * Copyright (C) 2023 Kyle Reed
 * Copyright (C) 2024 Mark Thompson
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

#include <algorithm>

#include "ui_adsb_rx.hpp"
#include "ui_alphanum.hpp"

#include "baseband_api.hpp"
#include "portapack_persistent_memory.hpp"
#include "rtc_time.hpp"
#include "string_format.hpp"
#include "file_path.hpp"
#include "audio.hpp"

using namespace portapack;

namespace pmem = portapack::persistent_memory;

namespace ui::external_app::adsbrx {

static const char speed_type_msg[][6] = {" Spd:", " IAS:", " TAS:"};

static std::string get_map_tag(const AircraftRecentEntry& entry) {
    return trimr(entry.callsign.empty() ? entry.icao_str : entry.callsign);
}

}  // namespace ui::external_app::adsbrx

namespace ui {

template <>
void RecentEntriesTable<external_app::adsbrx::AircraftRecentEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    using namespace external_app::adsbrx;

    Color target_color;
    std::string entry_string;

    switch (entry.state) {
        case ADSBAgeState::Invalid:
        case ADSBAgeState::Current:
            entry_string = "";
            target_color = Theme::getInstance()->fg_green->foreground;
            break;
        case ADSBAgeState::Recent:
            entry_string = STR_COLOR_LIGHT_GREY;
            target_color = Theme::getInstance()->fg_light->foreground;
            break;
        default:
            entry_string = STR_COLOR_DARK_GREY;
            target_color = Theme::getInstance()->fg_medium->foreground;
    };

    std::string ipc = (entry.callsign.empty() ? entry.icao_str + "   " : entry.callsign + " ");
    uint8_t firstcolwidth = columns.at(0).second;
    ipc.resize(firstcolwidth, ' ');  // Make sure this is always match the first column's width that is dynamic.

    entry_string += ipc + to_string_dec_int((int32_t)(entry.pos.altitude / 100), 4);

    if (entry.velo.type == SPD_IAS && entry.pos.alt_valid) {  // IAS can be converted to TAS
        // It is generally accepted that for every thousand feet of altitude,
        // true airspeed is approximately 2% higher than indicated airspeed.
        // Since the application CPU has no floating point unit, we avoid floating point here
        // tas = entry.velo.speed + (float)entry.pos.altitude / 1000.0 * 0.02 * entry.velo.speed;
        unsigned int tas = entry.velo.speed + entry.pos.altitude * 2 * entry.velo.speed / 100000;

        entry_string +=
            to_string_dec_uint(tas, 4) + '*' +
            to_string_dec_uint((unsigned int)(entry.amp >> 9), 3);
    } else {
        entry_string +=
            to_string_dec_uint((unsigned int)entry.velo.speed, 4) +
            to_string_dec_uint((unsigned int)(entry.amp >> 9), 4);
    }

    entry_string += " " +
                    (entry.hits <= 999 ? to_string_dec_uint(entry.hits, 3) + " " : "1k+ ") +
                    to_string_dec_uint(entry.age, 4);

    painter.draw_string(
        target_rect.location(),
        style,
        entry_string);

    if (entry.pos.pos_valid)
        painter.draw_bitmap(target_rect.location() + Point(firstcolwidth * 8 - 8, 0),
                            bitmap_target, target_color, style.background);
}

}  // namespace ui

namespace ui::external_app::adsbrx {

/* ADSBLogger ********************************************/

void ADSBLogger::log(const ADSBLogEntry& log_entry) {
    std::string log_line;
    log_line.reserve(100);

    log_line = log_entry.raw_data;
    log_line += " ICAO:" + log_entry.icao;

    if (log_entry.sqwk)
        log_line += " Squawk:" + to_string_dec_uint(log_entry.sqwk, 4, '0');

    if (!log_entry.callsign.empty())
        log_line += " " + log_entry.callsign;

    if (log_entry.pos.alt_valid)
        log_line += " Alt:" + to_string_dec_int(log_entry.pos.altitude);

    if (log_entry.pos.pos_valid)
        log_line += " Lat:" + to_string_decimal(log_entry.pos.latitude, 7) +
                    " Lon:" + to_string_decimal(log_entry.pos.longitude, 7);

    if (log_entry.vel.valid)
        log_line += " Type:" + to_string_dec_uint(log_entry.vel_type) +
                    " Hdg:" + to_string_dec_uint(log_entry.vel.heading) +
                    speed_type_msg[log_entry.vel.type] +
                    to_string_dec_int(log_entry.vel.speed) +
                    " Vrate:" + to_string_dec_int(log_entry.vel.v_rate);

    if (log_entry.sil != 0)
        log_line += " Sil:" + to_string_dec_uint(log_entry.sil);

    log_file.write_entry(log_line);
}

/* ADSBRxAircraftDetailsView *****************************/

ADSBRxAircraftDetailsView::ADSBRxAircraftDetailsView(
    NavigationView& nav,
    const AircraftRecentEntry& entry) {
    add_children(
        {&labels,
         &text_icao_address,
         &text_registration,
         &text_manufacturer,
         &text_model,
         &text_type,
         &text_number_of_engines,
         &text_engine_type,
         &text_owner,
         &text_operator,
         &button_close});

    text_icao_address.set(entry.icao_str);

    // Try getting the aircraft information from icao24.db
    database db{};
    database::AircraftDBRecord aircraft_record;
    auto return_code = db.retrieve_aircraft_record(&aircraft_record, entry.icao_str);
    switch (return_code) {
        case DATABASE_RECORD_FOUND:
            text_registration.set(aircraft_record.aircraft_registration);
            text_manufacturer.set(aircraft_record.aircraft_manufacturer);
            text_model.set(aircraft_record.aircraft_model);
            text_owner.set(aircraft_record.aircraft_owner);
            text_operator.set(aircraft_record.aircraft_operator);

            // Check for ICAO type, e.g. L2J
            if (strlen(aircraft_record.icao_type) == 3) {
                switch (aircraft_record.icao_type[0]) {
                    case 'L':
                        text_type.set("Landplane");
                        break;
                    case 'S':
                        text_type.set("Seaplane");
                        break;
                    case 'A':
                        text_type.set("Amphibian");
                        break;
                    case 'H':
                        text_type.set("Helicopter");
                        break;
                    case 'G':
                        text_type.set("Gyrocopter");
                        break;
                    case 'T':
                        text_type.set("Tilt-wing aircraft");
                        break;
                }

                text_number_of_engines.set(std::string{1, aircraft_record.icao_type[1]});
                switch (aircraft_record.icao_type[2]) {
                    case 'P':
                        text_engine_type.set("Piston engine");
                        break;
                    case 'T':
                        text_engine_type.set("Turboprop/Turboshaft engine");
                        break;
                    case 'J':
                        text_engine_type.set("Jet engine");
                        break;
                    case 'E':
                        text_engine_type.set("Electric engine");
                        break;
                }
            }

            // Check for ICAO type designator
            else if (strlen(aircraft_record.icao_type) == 4) {
                if (strcmp(aircraft_record.icao_type, "SHIP") == 0)
                    text_type.set("Airship");
                else if (strcmp(aircraft_record.icao_type, "BALL") == 0)
                    text_type.set("Balloon");
                else if (strcmp(aircraft_record.icao_type, "GLID") == 0)
                    text_type.set("Glider / sailplane");
                else if (strcmp(aircraft_record.icao_type, "ULAC") == 0)
                    text_type.set("Micro/ultralight aircraft");
                else if (strcmp(aircraft_record.icao_type, "GYRO") == 0)
                    text_type.set("Micro/ultralight autogyro");
                else if (strcmp(aircraft_record.icao_type, "UHEL") == 0)
                    text_type.set("Micro/ultralight helicopter");
                else if (strcmp(aircraft_record.icao_type, "SHIP") == 0)
                    text_type.set("Airship");
                else if (strcmp(aircraft_record.icao_type, "PARA") == 0)
                    text_type.set("Powered parachute/paraplane");
            }
            break;

        case DATABASE_RECORD_NOT_FOUND:
            // Defaults should be filled by the constructor
            break;

        case DATABASE_NOT_FOUND:
            text_manufacturer.set("No icao24.db file");
            break;
    }

    button_close.on_select = [&nav](Button&) {
        nav.pop();
    };
}

void ADSBRxAircraftDetailsView::focus() {
    button_close.focus();
}

/* ADSBRxDetailsView *************************************/

ADSBRxDetailsView::ADSBRxDetailsView(
    NavigationView& nav,
    const AircraftRecentEntry& entry)
    : entry_(entry) {
    add_children(
        {&labels,
         &text_icao_address,
         &text_callsign,
         &text_last_seen,
         &text_airline,
         &text_country,
         &text_infos,
         &text_info2,
         &text_frame_pos_even,
         &text_frame_pos_odd,
         &button_aircraft_details,
         &button_see_map,
         &check_log,
         &opt_map_list});

    text_icao_address.set(entry_.icao_str);

    check_log.on_select = [this](Checkbox&, bool v) {
        ac_logging_ = v;
        if (v) {
            ensure_directory(adsb_dir / u"Logs");
            ac_header_written_ = false;
            ac_log_file_.append(adsb_dir / u"Logs" / ("AC_" + entry_.icao_str + ".TXT"));
        }
    };

    opt_map_list.on_change = [this](size_t, uint32_t mf) {
        map_filter = mf;
        clear_map_markers();  // reset them
        pos_history.clear();  // erase the trail
    };

    button_aircraft_details.on_select = [this, &nav](Button&) {
        aircraft_details_view_ = nav.push<ADSBRxAircraftDetailsView>(entry_);
        nav.set_on_pop([this]() {
            aircraft_details_view_ = nullptr;
            refresh_ui();
        });
    };

    button_see_map.on_select = [this, &nav](Button&) {
        geomap_view_ = nav.push<GeoMapView>(
            get_map_tag(entry_),
            entry_.pos.altitude,
            GeoPos::alt_unit::FEET,
            GeoPos::spd_unit::KNOTS,
            entry_.pos.latitude,
            entry_.pos.longitude,
            entry_.velo.heading);
        nav.set_on_pop([this]() {
            geomap_view_ = nullptr;
            refresh_ui();
        });
    };

    refresh_ui();
};

void ADSBRxDetailsView::focus() {
    button_see_map.focus();
}

void ADSBRxDetailsView::update(const AircraftRecentEntry& entry) {
    entry_ = entry;

    if (ac_logging_)
        write_log(entry);

    if (aircraft_details_view_) {
        // AC Details view is showing, nothing to update.
    } else if (geomap_view_) {
        // Map is showing, update the current item.
        if (map_filter == 1) {
            // add to map trail history
            add_map_trail(entry);
        }
        geomap_view_->update_tag(get_map_tag(entry_));
        geomap_view_->update_position(entry.pos.latitude, entry.pos.longitude, entry.velo.heading, entry.pos.altitude, entry.get_ground_speed());
    } else {
        // Details is showing, update details.
        refresh_ui();
    }
}

void ADSBRxDetailsView::write_log(const AircraftRecentEntry& entry) {
    // One-time header with the static identity; keeps the telemetry lines compact.
    if (!ac_header_written_) {
        std::string header = "ICAO:" + entry.icao_str;
        if (!entry.callsign.empty())
            header += " Callsign:" + entry.callsign;
        if (!entry.info_string.empty())
            header += " " + entry.info_string;
        ac_log_file_.write_entry(rtc_time::now(), header);
        ac_header_written_ = true;
    }

    std::string line;
    if (entry.pos.alt_valid)
        line += " Alt:" + to_string_dec_int(entry.pos.altitude);
    if (entry.pos.pos_valid)
        line += " Lat:" + to_string_decimal(entry.pos.latitude, 5) +
                " Lon:" + to_string_decimal(entry.pos.longitude, 5);
    if (entry.velo.valid)
        line += " Spd:" + to_string_dec_int(entry.get_ground_speed()) +
                " Hdg:" + to_string_dec_uint(entry.velo.heading) +
                " Vrate:" + to_string_dec_int(entry.velo.v_rate);
    if (entry.sqwk)
        line += " Sqwk:" + to_string_dec_uint(entry.sqwk, 4, '0');

    // Skip ticks that carry no new telemetry (keeps the file useful, not a heartbeat).
    if (line.empty())
        return;
    ac_log_file_.write_entry(rtc_time::now(), line.substr(1));
}

void ADSBRxDetailsView::get_altitude_color(int32_t alt_ft, uint8_t* r, uint8_t* g, uint8_t* b) {
    static const struct {
        int32_t alt;
        uint8_t r, g, b;
    } stops[] = {
        {0, 220, 220, 220},    // 0 ft:     White/Grey (Ground)
        {2000, 255, 255, 0},   // 2k ft:    Yellow
        {10000, 0, 255, 0},    // 10k ft:   Green
        {20000, 0, 255, 255},  // 20k ft:   Cyan
        {30000, 60, 60, 255},  // 30k ft:   Blue (Lightened for visibility on Black)
        {40000, 255, 0, 255}   // 40k+ ft:  Magenta
    };
    if (alt_ft <= stops[0].alt) {
        *r = stops[0].r;
        *g = stops[0].g;
        *b = stops[0].b;
        return;
    }
    const int count = sizeof(stops) / sizeof(stops[0]);
    if (alt_ft >= stops[count - 1].alt) {
        *r = stops[count - 1].r;
        *g = stops[count - 1].g;
        *b = stops[count - 1].b;
        return;
    }
    for (int i = 0; i < count - 1; i++) {
        if (alt_ft < stops[i + 1].alt) {
            float t = (float)(alt_ft - stops[i].alt) / (stops[i + 1].alt - stops[i].alt);

            *r = (uint8_t)(stops[i].r + (stops[i + 1].r - stops[i].r) * t);
            *g = (uint8_t)(stops[i].g + (stops[i + 1].g - stops[i].g) * t);
            *b = (uint8_t)(stops[i].b + (stops[i + 1].b - stops[i].b) * t);
            return;
        }
    }
    // Fallback: in case no interval matched, default to ground color.
    *r = stops[0].r;
    *g = stops[0].g;
    *b = stops[0].b;
}

void ADSBRxDetailsView::clear_map_markers() {
    if (geomap_view_)
        geomap_view_->clear_markers();
    if (map_filter == 1)
        refresh_trail_markers();  // re add trail
}

void ADSBRxDetailsView::refresh_trail_markers() {
    if (!geomap_view_)
        return;

    geomap_view_->clear_markers();
    for (const auto& pos : pos_history) {
        GeoMarker marker{};
        marker.lon = pos.lon;
        marker.lat = pos.lat;
        marker.angle = pos.heading;
        marker.tag = "";  // No tag for trail points
        uint8_t r, g, b;
        get_altitude_color(pos.altitude, &r, &g, &b);
        marker.color = Color(r, g, b);
        geomap_view_->store_marker(marker);
    }
}

void ADSBRxDetailsView::add_map_trail(const AircraftRecentEntry& entry) {
    if (!geomap_view_)
        return;
    if (entry.pos.pos_valid == false)
        return;

    if (!pos_history.empty()) {
        const auto& last_pos = pos_history.back();
        const float THRESH_DEG = 0.009f;
        const float THRESH_SQ = THRESH_DEG * THRESH_DEG;  // 0.00002025f

        float d_lat = entry.pos.latitude - last_pos.lat;
        float d_lon = entry.pos.longitude - last_pos.lon;
        if ((d_lat * d_lat) + (d_lon * d_lon) < THRESH_SQ) {
            return;  // Moved less than ~1000m, skip (rough estimate, varies with latitude but good enough for our purposes). This prevents adding too many points when the plane is circling or taxiing.
        }
    }

    // Only keep the last 30 positions in the trail.
    if (pos_history.size() >= 30)
        pos_history.erase(pos_history.begin());
    pos_history.push_back({entry.pos.latitude, entry.pos.longitude, entry.velo.heading, entry.pos.altitude});
    refresh_trail_markers();
}

bool ADSBRxDetailsView::add_map_marker(const AircraftRecentEntry& entry) {
    // Map not shown, can't add markers.
    if (!geomap_view_)
        return false;

    if (map_filter == 1) return false;  // this is the 'only me' option, so skip all others

    GeoMarker marker{};
    marker.lon = entry.pos.longitude;
    marker.lat = entry.pos.latitude;
    marker.angle = entry.velo.heading;
    marker.tag = get_map_tag(entry);
    uint8_t r, g, b;
    get_altitude_color(entry.pos.altitude, &r, &g, &b);
    marker.color = Color(r, g, b);

    auto markerStored = geomap_view_->store_marker(marker);
    return markerStored == MARKER_STORED;
}

void ADSBRxDetailsView::on_gps(const GPSPosDataMessage* msg) {
    if (!geomap_view_)
        return;
    geomap_view_->update_my_position(msg->lat, msg->lon, msg->altitude);
}
void ADSBRxDetailsView::on_orientation(const OrientationDataMessage* msg) {
    if (!geomap_view_)
        return;
    geomap_view_->update_my_orientation(msg->angle);
}

void ADSBRxDetailsView::refresh_ui() {
    // The following won't change for a given airborne aircraft.
    // Try getting the airline's name from airlines.db.
    if (!airline_checked && !entry_.callsign.empty()) {
        airline_checked = true;

        database db;
        database::AirlinesDBRecord airline_record;
        std::string airline_code = entry_.callsign.substr(0, 3);
        auto return_code = db.retrieve_airline_record(&airline_record, airline_code);

        switch (return_code) {
            case DATABASE_RECORD_FOUND:
                text_airline.set(airline_record.airline);
                text_country.set(airline_record.country);
                break;
            case DATABASE_RECORD_NOT_FOUND:
                // text_airline.set("-"); // It's what it is constructed with
                // text_country.set("-"); // It's what it is constructed with
                break;
            case DATABASE_NOT_FOUND:
                text_airline.set("No airlines.db file");
                break;
        }
    }

    auto age = entry_.age;
    if (age < 60)
        text_last_seen.set(to_string_dec_uint(age) + " seconds ago");
    else
        text_last_seen.set(to_string_dec_uint(age / 60) + " minutes ago");

    text_callsign.set(entry_.callsign);
    text_infos.set(entry_.info_string);
    std::string str_sil = (entry_.sil > 0) ? " Sil:" + to_string_dec_uint(entry_.sil) : "";
    std::string str_sqw = (entry_.sqwk > 0) ? " Sqw:" + to_string_dec_uint(entry_.sqwk) : "";
    if (entry_.velo.heading < 360 && entry_.velo.speed >= 0)
        text_info2.set("Hdg:" + to_string_dec_uint(entry_.velo.heading) +
                       speed_type_msg[entry_.velo.type] + to_string_dec_int(entry_.velo.speed) + str_sil + str_sqw);
    else
        text_info2.set(str_sil + str_sqw);

    text_frame_pos_even.set(to_string_hex_array(entry_.frame_pos_even.get_raw_data(), 14));
    text_frame_pos_odd.set(to_string_hex_array(entry_.frame_pos_odd.get_raw_data(), 14));
}

/* ADSBRxView ********************************************/

ADSBRxView::ADSBRxView(NavigationView& nav) {
    baseband::run_image(portapack::spi_flash::image_tag_adsb_rx);
    add_children(
        {&labels,
         &field_lna,
         &field_vga,
         &field_rf_amp,
         &rssi,
         &recent_entries_view,
         &status_frame,
         &status_good_frame,
         &field_volume});

    recent_entries_view.set_parent_rect({0, 16, screen_width, UI_POS_HEIGHT_REMAINING(2)});
    recent_entries_view.on_select = [this, &nav](const AircraftRecentEntry& entry) {
        detail_key = entry.key();
        details_view = nav.push<ADSBRxDetailsView>(entry);

        nav.set_on_pop([this]() {
            detail_key = AircraftRecentEntry::invalid_key;
            details_view = nullptr;
        });
    };

    signal_token_tick_second = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };

    logger = std::make_unique<ADSBLogger>();
    logger->append(logs_dir / u"ADSB.TXT");

    /* First run only: start from the configuration that is known to receive
     * ADS-B on this hardware -- LNA 32, VGA 32, RF amp ON. The first two are
     * already ReceiverModel's defaults; the amp is not, and running without it
     * costs about 14 dB, which is the difference between a busy list and an
     * empty one. Once the user has saved settings for this app their choice
     * wins, so this only sets the starting point.
     * Going through the field rather than receiver_model keeps the displayed
     * value in step: RFAmpField snapshots rf_amp() in its own constructor,
     * which has already run by the time we get here. */
    if (!settings_.loaded())
        field_rf_amp.set_value(1);

    receiver_model.enable();
    baseband::set_adsb();

    if (pmem::beep_on_packets()) {
        audio::set_rate(audio::Rate::Hz_24000);
        audio::output::start();
    }
}

ADSBRxView::~ADSBRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second;
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
}

void ADSBRxView::focus() {
    field_vga.focus();
}

void ADSBRxView::on_frame(const ADSBFrameMessage* message) {
    auto frame = message->frame;
    status_frame.toggle();

    uint32_t ICAO_address;
    uint32_t crc = frame.check_CRC();

    if (crc != 0) {
        if (find(recent, crc) != recent.end())
            ICAO_address = crc;
        else
            return;  // Bad frame, skip it.
    } else {
        ICAO_address = frame.get_ICAO_address();
        if (ICAO_address == 0)
            return;  // Bad frame, skip it.
    }

    status_good_frame.toggle();

    rtc::RTC datetime;
    rtcGetTime(&RTCD1, &datetime);  // Reading RTC directly to avoid DST transitions when calculating delta
    frame.set_rx_timestamp(datetime.minute() * 60 + datetime.second());

    // NB: Reference to update entry in-place.
    auto& entry = find_or_create_entry(ICAO_address);
    entry.inc_hit();
    entry.reset_age();

    if (pmem::beep_on_packets()) {
        baseband::request_audio_beep(1000, 24000, 60);
    }

    // Store smoothed amplitude on updates.
    entry.amp = entry.hits == 0
                    ? message->amp
                    : ((entry.amp * 15) + message->amp) >> 4;

    uint8_t df = frame.get_DF();

    if (df == 11)  // do not log DF11, because messages arrive too frequently
        return;

    ADSBLogEntry log_entry;
    uint8_t* raw_data = frame.get_raw_data();

    if (df & 0x10)  // 112 bits
        log_entry.raw_data = to_string_hex_array(raw_data, 14);
    else {  // 56 bits
        log_entry.raw_data = to_string_hex_array(raw_data, 7);
        log_entry.raw_data.append(14, ' ');
    }

    log_entry.icao = entry.icao_str;

    // 17: // Extended squitter
    // 18: // Extended squitter/non-transponder
    if (df == DF_ADSB) {
        uint8_t msg_type = frame.get_msg_type();
        uint8_t msg_sub = frame.get_msg_sub();

        // transmitted when horizontal position information is not available but altitude information is available
        if (msg_type == 0) {
            // Q-bit must be present
            if (raw_data[5] & 1) {
                int altitude = ((((raw_data[5] & 0xFE) << 3) | ((raw_data[6] & 0xF0) >> 4)) * 25) - 1000;

                log_entry.pos.altitude = entry.pos.altitude = altitude;
                log_entry.pos.alt_valid = entry.pos.alt_valid = true;
            }
        }
        // 1-4: Aircraft identification
        else if ((msg_type >= AIRCRAFT_ID_L) && (msg_type <= AIRCRAFT_ID_H)) {
            entry.set_callsign(decode_frame_id(frame));
            log_entry.callsign = entry.callsign;
        }
        // 9-18: Airborne position (w/Baro Altitude)
        // 20-22: Airborne position (w/GNSS Height)
        else if (((msg_type >= AIRBORNE_POS_BARO_L) && (msg_type <= AIRBORNE_POS_BARO_H)) ||
                 ((msg_type >= AIRBORNE_POS_GPS_L) && (msg_type <= AIRBORNE_POS_GPS_H))) {
            entry.set_frame_pos(frame, raw_data[6] & 4);
            log_entry.pos = entry.pos;

            if (entry.pos.pos_valid) {
                std::string str_info =
                    "Alt:" + to_string_dec_int(entry.pos.altitude) +
                    " Lat:" + to_string_decimal(entry.pos.latitude, 2) +
                    " Lon:" + to_string_decimal(entry.pos.longitude, 2);
                entry.set_info_string(std::move(str_info));
            }
            // 19: Airborne velocities
        } else if (msg_type == AIRBORNE_VEL && msg_sub >= VEL_GND_SUBSONIC && msg_sub <= VEL_AIR_SUPERSONIC) {
            entry.set_frame_velo(frame);
            log_entry.vel = entry.velo;
            log_entry.vel_type = msg_sub;
        } else if (msg_type == AIRBORNE_OP_STATUS) {  // for ver 1
            entry.sil = frame.get_sil_value();
        }
    }

    // 4: // surveillance, altitude reply
    // 20: // Comm-B, altitude reply
    // 21: // Comm-B, identity reply
    if (df == 0 || df == 4 || df == 20) {  // Decode the 13 bit AC altitude field
        uint8_t m_bit = raw_data[3] & (1 << 6);
        uint8_t q_bit = raw_data[3] & (1 << 4);
        int altitude = 0;

        if (!m_bit) {     // units -> FEET
            if (q_bit) {  // N is the 11 bit integer resulting from the removal of bit Q and M
                int n = ((raw_data[2] & 31) << 6) |
                        ((raw_data[3] & 0x80) >> 2) |
                        ((raw_data[3] & 0x20) >> 1) |
                        (raw_data[3] & 15);

                // The final altitude is due to the resulting number multiplied by 25, minus 1000.
                // altitude = 25N - 1000 (ft); minimum is -1000 ft when N=0 (Q=1, M=0 per ICAO Annex 10).
                altitude = 25 * n - 1000;
            }  // else N is an 11 bit Gillham coded altitude
        }

        log_entry.pos.altitude = entry.pos.altitude = altitude;
        log_entry.pos.alt_valid = entry.pos.alt_valid = true;
    }

    if (df == 5 || df == 21 ||
        (df == 17 && frame.get_msg_type() == 28 && frame.get_msg_sub() == 1)) {  // Decode the squawk code
        uint8_t* s = (df == 17) ? raw_data + 5 : raw_data + 2;                   // calc start of the code
        uint16_t sqwk{0};

        sqwk = ((s[1] & 0x80) >> 5) | ((s[0] & 0x02) >> 0) | ((s[0] & 0x08) >> 3);  // A
        sqwk *= 10;
        sqwk += ((s[1] & 0x02) << 1) | ((s[1] & 0x08) >> 2) | ((s[1] & 0x20) >> 5);  // B
        sqwk *= 10;
        sqwk += ((s[0] & 0x01) << 2) | ((s[0] & 0x04) >> 1) | ((s[0] & 0x10) >> 4);  // C
        sqwk *= 10;
        sqwk += ((s[1] & 0x01) << 2) | ((s[1] & 0x04) >> 1) | ((s[1] & 0x10) >> 4);  // D

        log_entry.sqwk = entry.sqwk = sqwk;
    }

    if (df == 20 || df == 21) {
        if (raw_data[4] == 0x20) {  // try decode as BDS20
            std::string callsign = decode_frame_id(frame);
            if (callsign.find('#') == std::string::npos) {  // all chars OK
                entry.set_callsign(callsign);
                log_entry.callsign = callsign;
            }
        }
    }

    logger->log(log_entry);
}

void ADSBRxView::on_tick_second() {
    status_frame.reset();
    status_good_frame.reset();

    ++tick_count;
    ++ticks_since_marker_refresh;

    // Small list, update all at once.
    if (recent.size() <= max_update_entries) {
        update_recent_entries(/*age_delta*/ 1);
        refresh_ui();
        return;
    }

    // Too many items, split update work into two phases:
    // Entry maintenance and UI update.
    if ((tick_count & 1) == 0)
        update_recent_entries(/*age_delta*/ 2);
    else
        refresh_ui();
}

void ADSBRxView::refresh_ui() {
    // There's only one ticks handler, but 3 UIs that need to be updated.
    // This code will dispatch updates to the currently active view.

    if (details_view) {
        // The details view is showing, forward updates to that UI.
        bool current_updated = false;
        bool map_needs_update = false;

        if (details_view->map_active()) {
            // Is it time to clear and refresh the map's markers?
            if (ticks_since_marker_refresh >= (details_view->get_map_type() == MAP_TYPE_OSM ? MARKER_UPDATE_SECONDS_OSM : MARKER_UPDATE_SECONDS_BIN)) {
                map_needs_update = true;
                ticks_since_marker_refresh = 0;
                details_view->clear_map_markers();
            }
        } else {
            // Refresh map immediately once active.
            ticks_since_marker_refresh = MARKER_UPDATE_SECONDS_OSM;  // this is the bigger, so set it to force
        }

        // Process the entries list.
        for (const auto& entry : recent) {
            // Found the entry being shown in details view. Update it.
            if (entry.key() == detail_key) {  // we don't add it to the markers, since this is the currently selected and shown in the middle one. This eliminates the "shadow" marker, and saves ram
                details_view->update(entry);
                current_updated = true;
            } else {
                // Add others only
                // NB: current entry also gets a marker so it shows up if map is panned.
                if (map_needs_update && entry.pos.pos_valid && entry.state <= ADSBAgeState::Recent) {
                    map_needs_update = details_view->add_map_marker(entry);
                }
            }

            // Any work left to do?
            if (current_updated && !map_needs_update)
                break;
        }
    } else {
        // Main page is the top view. Redraw the entries view.
        recent_entries_view.set_dirty();
    }
}

void ADSBRxView::update_recent_entries(int age_delta) {
    for (auto& entry : recent)
        entry.inc_age(age_delta);

    // Sort and truncate the entries, grouped by state, newest first.
    sort_entries_by_state();
    truncate_entries(recent);
    remove_expired_entries();
}

AircraftRecentEntry& ADSBRxView::find_or_create_entry(uint32_t ICAO_address) {
    // Find ...
    auto it = find(recent, ICAO_address);
    if (it != recent.end())
        return *it;

    // ... or Create.
    return recent.emplace_front(ICAO_address);
}

void ADSBRxView::sort_entries_by_state() {
    recent.sort([](const auto& left, const auto& right) {
        return (left.state < right.state);
    });
}

void ADSBRxView::remove_expired_entries() {
    // NB: Assumes entried are sorted with oldest last.
    auto it = recent.rbegin();
    auto end = recent.rend();

    // Find the first !expired entry from the back.
    while (it != end) {
        if (it->state != ADSBAgeState::Expired)
            break;

        std::advance(it, 1);
    }

    // Remove the range of expired items.
    recent.erase(it.base(), recent.end());
}

}  // namespace ui::external_app::adsbrx
