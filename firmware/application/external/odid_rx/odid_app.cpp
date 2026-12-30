/*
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

#include "odid_app.hpp"

#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "string_format.hpp"
#include "rtc_time.hpp"
#include "audio.hpp"
#include "file.hpp"
#include "file_path.hpp"

#include <algorithm>
#include <cstring>

using namespace portapack;
namespace pmem = portapack::persistent_memory;

namespace {

// Open Drone ID message types (ASTM F3411).
enum ODIDMessageType : uint8_t {
    ODID_BASIC_ID = 0x0,
    ODID_LOCATION = 0x1,
    ODID_SYSTEM = 0x4,
    ODID_OPERATOR_ID = 0x5,
    ODID_MESSAGE_PACK = 0xF,
};

constexpr size_t ODID_MESSAGE_SIZE = 25;

uint64_t mac_to_key(const uint8_t* mac) {
    uint64_t key = 0;
    for (int i = 0; i < 6; i++)
        key = (key << 8) | mac[i];
    return key;
}

int32_t read_i32le(const uint8_t* p) {
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

uint16_t read_u16le(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

// 20-byte NUL-padded ID field (UAS ID, Operator ID); keeps printable ASCII only.
std::string read_id20(const uint8_t* p) {
    std::string id{};
    for (size_t i = 0; i < 20 && p[i] != 0; i++) {
        if (p[i] >= 0x20 && p[i] < 0x7F)
            id += (char)p[i];
    }
    return id;
}

// 0/0 is the ODID "unknown" position (e.g. no GNSS fix yet); out-of-range values are corrupt.
bool valid_latlon(int32_t lat_e7, int32_t lon_e7) {
    if (lat_e7 == 0 && lon_e7 == 0)
        return false;
    return lat_e7 >= -900000000 && lat_e7 <= 900000000 &&
           lon_e7 >= -1800000000 && lon_e7 <= 1800000000;
}

// Parse one 25-byte ODID message (header byte + 24-byte body) into the entry.
void parse_odid_message(const uint8_t* msg, size_t len, ui::external_app::odid_rx::ODIDRecentEntry& entry) {
    if (len < ODID_MESSAGE_SIZE)
        return;

    const uint8_t msg_type = msg[0] >> 4;
    const uint8_t* body = msg + 1;  // 24-byte type-specific body

    switch (msg_type) {
        case ODID_BASIC_ID: {
            entry.id_type = body[0] >> 4;
            entry.ua_type = body[0] & 0x0F;
            auto id = read_id20(body + 1);
            if (!id.empty())
                entry.uas_id = std::move(id);
            break;
        }
        case ODID_OPERATOR_ID: {
            // body[0] = OperatorIdType (0 = operator ID; 201-255 private use), then the 20-byte ID.
            auto id = read_id20(body + 1);
            if (!id.empty())
                entry.operator_id = std::move(id);
            break;
        }
        case ODID_LOCATION: {
            const int32_t lat = read_i32le(body + 4);
            const int32_t lon = read_i32le(body + 8);
            if (!valid_latlon(lat, lon))
                break;  // keep the last known position instead of plotting 0/0

            auto& pos = entry.position;
            const uint8_t flags = body[0];  // bit0 SpeedMult, bit1 EWDirection, bits4-7 Status
            pos.op_status = flags >> 4;
            pos.latitude_e7 = lat;
            pos.longitude_e7 = lon;
            pos.valid = true;

            // Direction 0..359 (+180 when EWDirection is set); the "unknown" value decodes to 361.
            const uint16_t track = body[1] + ((flags & 0x02) ? 180 : 0);
            pos.heading_valid = track < 360;
            pos.heading_deg = pos.heading_valid ? track : 0;

            // Horizontal speed: 0.25 m/s steps, or the high range when SpeedMult is set; 255 m/s = unknown.
            const float speed_ms = (flags & 0x01) ? (body[2] * 0.75f + 63.75f) : (body[2] * 0.25f);
            pos.speed_valid = speed_ms < 254.9f;
            pos.speed_dm_s = pos.speed_valid ? (int16_t)(speed_ms * 10.0f) : 0;

            // Altitude: 0.5 m steps, -1000 m offset; encoded 0 (-1000 m) = unknown.
            // Prefer geodetic, fall back to barometric.
            uint16_t alt_raw = read_u16le(body + 14);
            if (alt_raw == 0)
                alt_raw = read_u16le(body + 12);
            pos.altitude_valid = alt_raw != 0;
            pos.altitude_m = pos.altitude_valid ? (int16_t)(alt_raw / 2 - 1000) : 0;
            break;
        }
        case ODID_SYSTEM: {
            const int32_t lat = read_i32le(body + 1);
            const int32_t lon = read_i32le(body + 5);
            if (!valid_latlon(lat, lon))
                break;
            entry.op.latitude_e7 = lat;
            entry.op.longitude_e7 = lon;
            entry.op.valid = true;
            break;
        }
        default:
            break;
    }
}

// Returns true when the advertisement carried an Open Drone ID payload.
// BT4 legacy frame: [0x1E][0x16][0xFA 0xFF][0x0D][counter][25-byte message].
bool parse_odid(const BlePacketData* packet, ui::external_app::odid_rx::ODIDRecentEntry& entry) {
    const uint8_t* data = packet->data;
    const size_t len = std::min<size_t>(packet->dataLen, sizeof(packet->data));
    bool found = false;

    size_t i = 0;
    while (i + 1 < len) {
        const size_t ad_len = data[i];
        if (ad_len == 0 || i + 1 + ad_len > len)
            break;  // end of data, or a malformed/truncated AD structure

        const uint8_t ad_type = data[i + 1];
        const uint8_t* value = &data[i + 2];
        const size_t value_len = ad_len - 1;

        // Service Data, 16-bit UUID 0xFFFA (ASTM), application code 0x0D (Open Drone ID).
        if (ad_type == 0x16 && value_len >= 4 + ODID_MESSAGE_SIZE &&
            value[0] == 0xFA && value[1] == 0xFF && value[2] == 0x0D) {
            const uint8_t* odid = value + 4;  // skip UUID (2), app code (1) and message counter (1)
            const size_t odid_len = value_len - 4;

            if ((odid[0] >> 4) == ODID_MESSAGE_PACK) {
                // Header, message size, count, then messages; rarely fits a legacy advertisement.
                const uint8_t count = odid[2];
                const uint8_t* m = odid + 3;
                size_t remaining = odid_len - 3;
                for (uint8_t n = 0; n < count && remaining >= ODID_MESSAGE_SIZE; n++) {
                    parse_odid_message(m, ODID_MESSAGE_SIZE, entry);
                    m += ODID_MESSAGE_SIZE;
                    remaining -= ODID_MESSAGE_SIZE;
                }
            } else {
                parse_odid_message(odid, odid_len, entry);
            }
            found = true;
        }

        i += 1 + ad_len;
    }

    return found;
}

std::uint64_t get_freq_by_channel_number(uint8_t channel_number) {
    switch (channel_number) {
        case 37:
            return 2'402'000'000ull;
        case 38:
            return 2'426'000'000ull;
        case 39:
            return 2'480'000'000ull;
        default:
            return 2'402'000'000ull;
    }
}

}  // namespace

namespace ui {

template <>
void RecentEntriesTable<external_app::odid_rx::ODIDRecentEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    std::string id = entry.uas_id.empty() ? to_string_mac_address(entry.mac, 6, true) : entry.uas_id;
    if (id.size() > 17)
        id.resize(17);

    std::string line = id;
    line.resize(18, ' ');
    line += to_string_dec_uint(entry.received_count);
    line.resize(24, ' ');
    line += to_string_dec_int(entry.max_dB);

    line.resize(target_rect.width() / 8, ' ');
    painter.draw_string(target_rect.location(), style, line);
}

}  // namespace ui

namespace ui::external_app::odid_rx {

// ---------------------------------------------------------------------------
// Detail view
// ---------------------------------------------------------------------------

// Exact decimal degrees from the 1e-7 integer (a float only holds ~7 significant digits).
static std::string latlon_str(int32_t e7, uint8_t decimals = 6) {
    const bool negative = e7 < 0;
    const uint32_t v = negative ? (uint32_t)(-(int64_t)e7) : (uint32_t)e7;
    uint32_t frac = v % 10000000;
    for (uint8_t i = decimals; i < 7; i++)
        frac /= 10;
    return (negative ? "-" : "") + to_string_dec_uint(v / 10000000) + "." + to_string_dec_uint(frac, decimals, '0');
}

static const char* id_type_str(uint8_t id_type) {
    switch (id_type) {
        case 1:
            return "serial number";
        case 2:
            return "CAA registration";
        case 3:
            return "UTM UUID";
        case 4:
            return "specific session";
        default:
            return "none";
    }
}

// File name from the UAS ID (or the MAC when no Basic ID was received): keep [A-Za-z0-9_-].
static std::string file_id(const ODIDRecentEntry& entry) {
    std::string id = entry.uas_id.empty() ? to_string_mac_address(entry.mac, 6, true) : entry.uas_id;
    std::string name{};
    for (char c : id) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_';
        name += ok ? c : '_';
    }
    if (name.size() > 32)
        name.resize(32);
    return name;
}

ODIDRecentEntryDetailView::ODIDRecentEntryDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &button_save,
        &button_see_map,
        &button_done,
    });

    button_save.on_select = [this](const ui::Button&) {
        on_save();
    };

    button_done.on_select = [this](const ui::Button&) {
        if (on_close)
            on_close();
    };

    button_see_map.on_select = [this](Button&) {
        if (!entry_.position.valid)
            return;
        geomap_view = nav_.push<GeoMapView>(
            entry_.uas_id.empty() ? to_string_mac_address(entry_.mac, 6, true) : entry_.uas_id,
            entry_.position.altitude_valid ? (int32_t)entry_.position.altitude_m : 0,
            GeoPos::alt_unit::METERS,
            GeoPos::spd_unit::KMPH,
            entry_.position.latitude_e7 / 1e7f,
            entry_.position.longitude_e7 / 1e7f,
            entry_.position.heading_valid ? entry_.position.heading_deg : 0,
            [this]() {
                send_updates = false;
            });
        send_updates = true;
    };
}

ODIDRecentEntryDetailView::ODIDRecentEntryDetailView(const ODIDRecentEntryDetailView& Entry)
    : View(), nav_{Entry.nav_} {
}

ODIDRecentEntryDetailView& ODIDRecentEntryDetailView::operator=(const ODIDRecentEntryDetailView& Entry) {
    (void)Entry;
    return *this;
}

// Appends a timestamped snapshot of this drone to BLERX/DRONE/<ID>.TXT.
void ODIDRecentEntryDetailView::on_save() {
    const std::filesystem::path drone_dir = blerx_dir / u"DRONE";
    const std::string file_name = file_id(entry_) + ".TXT";
    ensure_directory(drone_dir);

    File f;
    if (f.append(drone_dir / file_name).is_valid()) {
        nav_.display_modal("Error", "Failed to save\n" + file_name);
        return;
    }

    const auto& pos = entry_.position;
    std::string s = "[" + to_string_datetime(rtc_time::now()) + "]\n";
    s += "MAC: " + to_string_mac_address(entry_.mac, 6, false) + "\n";
    s += "UAS ID: " + (entry_.uas_id.empty() ? std::string{"-"} : entry_.uas_id) + " (" + id_type_str(entry_.id_type) + ")\n";
    s += "UA type: " + to_string_dec_uint(entry_.ua_type) + "\n";
    s += "Operator ID: " + (entry_.operator_id.empty() ? std::string{"-"} : entry_.operator_id) + "\n";
    if (pos.valid) {
        const std::string lat = latlon_str(pos.latitude_e7, 7), lon = latlon_str(pos.longitude_e7, 7);
        s += "Drone: " + lat + ", " + lon + "\n";
        s += "Altitude: " + (pos.altitude_valid ? to_string_dec_int(pos.altitude_m) + " m" : std::string{"n/a"}) + "\n";
        s += "Speed: " + (pos.speed_valid ? to_string_decimal(pos.speed_dm_s / 10.0f, 1) + " m/s" : std::string{"n/a"}) + "\n";
        s += "Heading: " + (pos.heading_valid ? to_string_dec_uint(pos.heading_deg) + " deg" : std::string{"n/a"}) + "\n";
        s += "Status: " + to_string_dec_uint(pos.op_status) + "\n";
        s += "Map: https://maps.google.com/?q=" + lat + "," + lon + "\n";
    } else {
        s += "Drone: n/a\n";
    }
    if (entry_.op.valid)
        s += "Operator: " + latlon_str(entry_.op.latitude_e7, 7) + ", " + latlon_str(entry_.op.longitude_e7, 7) + "\n";
    s += "Channel: " + to_string_dec_uint(entry_.channel) + "  RSSI: " + to_string_dec_int(entry_.max_dB) + " dBm  Hits: " + to_string_dec_uint(entry_.received_count) + "\n\n";

    if (f.write(s.data(), s.size()).is_error()) {
        nav_.display_modal("Error", "Failed to save\n" + file_name);
        return;
    }
    nav_.display_modal("Saved", "BLERX/DRONE/\n" + file_name);
}

void ODIDRecentEntryDetailView::set_entry(const ODIDRecentEntry& entry) {
    entry_ = entry;
    set_dirty();
}

void ODIDRecentEntryDetailView::update_position() {
    if (geomap_view && send_updates && entry_.position.valid) {
        const auto& pos = entry_.position;
        geomap_view->update_position(
            pos.latitude_e7 / 1e7f,
            pos.longitude_e7 / 1e7f,
            pos.heading_valid ? pos.heading_deg : 0,
            pos.altitude_valid ? (int32_t)pos.altitude_m : 0,
            pos.speed_valid ? (int32_t)(pos.speed_dm_s * 0.36f) : 0);  // 0.1 m/s steps -> km/h
    }
}

bool ODIDRecentEntryDetailView::add_map_marker(const ODIDRecentEntry& entry) {
    if (geomap_view && send_updates) {
        bool stored = false;
        if (entry.position.valid) {
            GeoMarker marker{};
            marker.lon = entry.position.longitude_e7 / 1e7f;
            marker.lat = entry.position.latitude_e7 / 1e7f;
            marker.angle = entry.position.heading_valid ? entry.position.heading_deg : 0;
            marker.tag = entry.uas_id.empty() ? to_string_mac_address(entry.mac, 6, true) : entry.uas_id;
            stored = (geomap_view->store_marker(marker) == MARKER_STORED);
        }
        if (entry.op.valid) {
            GeoMarker op_marker{};
            op_marker.lon = entry.op.longitude_e7 / 1e7f;
            op_marker.lat = entry.op.latitude_e7 / 1e7f;
            op_marker.angle = 0;
            op_marker.tag = "OP";
            geomap_view->store_marker(op_marker);
        }
        return stored;
    }
    return false;
}

void ODIDRecentEntryDetailView::update_map_markers(ODIDRecentEntries& entries) {
    if (geomap_view && send_updates) {
        geomap_view->clear_markers();
        for (const auto& entry : entries) {
            add_map_marker(entry);
        }
        update_position();  // recentre on the selected aircraft
    }
}

void ODIDRecentEntryDetailView::focus() {
    button_done.focus();
}

Rect ODIDRecentEntryDetailView::draw_field(
    Painter& painter,
    const Rect& draw_rect,
    const Style& style,
    const std::string& label,
    const std::string& value) {
    const int label_length_max = 9;

    painter.draw_string(Point{draw_rect.left(), draw_rect.top()}, style, label);
    painter.draw_string(Point{draw_rect.left() + (label_length_max + 1) * 8, draw_rect.top()}, style, value);

    return {draw_rect.left(), draw_rect.top() + draw_rect.height(), draw_rect.width(), draw_rect.height()};
}

void ODIDRecentEntryDetailView::paint(Painter& painter) {
    View::paint(painter);

    const auto s = style();
    const auto rect = screen_rect();
    Rect field_rect{rect.left(), rect.top() + 16, rect.width(), 16};

    field_rect = draw_field(painter, field_rect, s, "MAC:", to_string_mac_address(entry_.mac, 6, false));
    field_rect = draw_field(painter, field_rect, s, "ID:", entry_.uas_id.empty() ? "-" : entry_.uas_id);
    field_rect = draw_field(painter, field_rect, s, "UA type:", to_string_dec_uint(entry_.ua_type));
    if (!entry_.operator_id.empty())
        field_rect = draw_field(painter, field_rect, s, "Operator:", entry_.operator_id);

    const auto& pos = entry_.position;
    if (pos.valid) {
        field_rect = draw_field(painter, field_rect, s, "Lat:", latlon_str(pos.latitude_e7));
        field_rect = draw_field(painter, field_rect, s, "Lon:", latlon_str(pos.longitude_e7));
        field_rect = draw_field(painter, field_rect, s, "Alt:", pos.altitude_valid ? to_string_dec_int(pos.altitude_m) + " m" : "n/a");
        field_rect = draw_field(painter, field_rect, s, "Speed:", pos.speed_valid ? to_string_decimal(pos.speed_dm_s / 10.0f, 1) + " m/s" : "n/a");
        field_rect = draw_field(painter, field_rect, s, "Heading:", pos.heading_valid ? to_string_dec_uint(pos.heading_deg) + " deg" : "n/a");
    } else {
        field_rect = draw_field(painter, field_rect, s, "Position:", "n/a");
    }

    if (entry_.op.valid) {
        field_rect = draw_field(painter, field_rect, s, "Op lat:", latlon_str(entry_.op.latitude_e7));
        field_rect = draw_field(painter, field_rect, s, "Op lon:", latlon_str(entry_.op.longitude_e7));
    }

    field_rect = draw_field(painter, field_rect, s, "Channel:", to_string_dec_uint(entry_.channel));
    field_rect = draw_field(painter, field_rect, s, "RSSI:", to_string_dec_int(entry_.max_dB) + " dBm");
    field_rect = draw_field(painter, field_rect, s, "Hits:", to_string_dec_uint(entry_.received_count));
}

// ---------------------------------------------------------------------------
// App view
// ---------------------------------------------------------------------------

ODIDAppView::ODIDAppView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_btle_rx);

    add_children({
        &options_channel,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &rssi,
        &field_volume,
        &channel,
        &recent_entries_view,
        &recent_entry_detail_view,
    });

    recent_entry_detail_view.hidden(true);

    receiver_model.enable();

    recent_entries_view.on_select = [this](const ODIDRecentEntry& entry) {
        on_show_detail(entry);
    };
    recent_entry_detail_view.on_close = [this]() {
        on_show_list();
    };

    options_channel.on_change = [this](size_t index, OptionsField::value_t v) {
        channel_index = (uint8_t)index;
        if (v == 40) {
            auto_channel = true;
            return;
        }
        auto_channel = false;
        channel_number = (uint8_t)v;
        receiver_model.set_target_frequency(get_freq_by_channel_number(channel_number));
        baseband::set_btlerx(channel_number);
    };
    options_channel.set_selected_index(channel_index, true);

    baseband::set_btlerx(channel_number);

    if (pmem::beep_on_packets()) {
        audio::set_rate(audio::Rate::Hz_24000);
        audio::output::start();
    }

    signal_token_tick_second = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

ODIDAppView::~ODIDAppView() {
    rtc_time::signal_tick_second -= signal_token_tick_second;
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
}

void ODIDAppView::on_data(const BlePacketData* packet) {
    if (packet == nullptr)
        return;

    ODIDRecentEntry parsed{mac_to_key(packet->macAddress)};
    if (!parse_odid(packet, parsed))
        return;

    auto& entry = ::on_packet(recent, parsed.key());
    const bool is_new_aircraft = (entry.received_count == 0);

    // Preserve fields across packets; only overwrite what this message provided.
    memcpy(entry.mac, packet->macAddress, 6);
    entry.max_dB = packet->max_dB;
    entry.channel = channel_number;
    entry.received_count++;

    // Audible alert only when a new drone first appears (not every packet).
    if (is_new_aircraft && pmem::beep_on_packets())
        baseband::request_audio_beep(1000, 24000, 60);

    if (!parsed.uas_id.empty()) {
        entry.uas_id = parsed.uas_id;
        entry.id_type = parsed.id_type;
        entry.ua_type = parsed.ua_type;
    }
    if (!parsed.operator_id.empty())
        entry.operator_id = parsed.operator_id;
    if (parsed.position.valid)
        entry.position = parsed.position;
    if (parsed.op.valid)
        entry.op = parsed.op;

    got_new_packet = true;
    recent_entries_view.set_dirty();

    // Keep an open detail/map view in sync with the selected aircraft.
    if (!recent_entry_detail_view.hidden() && entry.key() == recent_entry_detail_view.entry().key()) {
        recent_entry_detail_view.set_entry(entry);
        recent_entry_detail_view.update_position();
    }
}

void ODIDAppView::on_tick_second() {
    if (auto_channel) {
        channel_number = (channel_number < 39) ? channel_number + 1 : 37;
        receiver_model.set_target_frequency(get_freq_by_channel_number(channel_number));
        baseband::set_btlerx(channel_number);
    }

    if (got_new_packet) {
        got_new_packet = false;
        recent_entries_view.set_dirty();
        if (!recent_entry_detail_view.hidden())
            recent_entry_detail_view.update_map_markers(recent);
    }
}

void ODIDAppView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect content_rect{0, header_height, new_parent_rect.width(), new_parent_rect.height() - header_height};
    recent_entries_view.set_parent_rect(content_rect);
    recent_entry_detail_view.set_parent_rect(content_rect);
}

void ODIDAppView::focus() {
    options_channel.focus();
}

void ODIDAppView::on_show_list() {
    recent_entries_view.hidden(false);
    recent_entry_detail_view.hidden(true);
    recent_entries_view.focus();
}

void ODIDAppView::on_show_detail(const ODIDRecentEntry& entry) {
    recent_entries_view.hidden(true);
    recent_entry_detail_view.hidden(false);
    recent_entry_detail_view.set_entry(entry);
    recent_entry_detail_view.focus();
    recent_entry_detail_view.update_map_markers(recent);
}

}  // namespace ui::external_app::odid_rx
