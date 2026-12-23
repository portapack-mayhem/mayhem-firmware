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

#ifndef __ODID_APP_H__
#define __ODID_APP_H__

#include "ui_widget.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_rssi.hpp"
#include "ui_channel.hpp"

#include "ui_geomap.hpp"

#include "event_m0.hpp"

#include "app_settings.hpp"
#include "radio_state.hpp"
#include "baseband_api.hpp"
#include "message.hpp"

#include <cstdint>
#include <cstddef>
#include <string>

#include "recent_entries.hpp"

namespace ui::external_app::odid_rx {

// Open Drone ID (ASTM F3411) decoded state for one broadcasting aircraft.
struct ODIDPosition {
    bool valid{false};        // lat/lon known (0/0 is the "unknown" value in ODID)
    int32_t latitude_e7{0};   // 1e-7 deg
    int32_t longitude_e7{0};  // 1e-7 deg
    bool altitude_valid{false};
    int16_t altitude_m{0};  // geodetic (or barometric fallback) altitude, metres
    bool speed_valid{false};
    int16_t speed_dm_s{0};  // horizontal speed, 0.1 m/s steps
    bool heading_valid{false};
    uint16_t heading_deg{0};  // track direction, degrees
    uint8_t op_status{0};     // operational status code
};

struct ODIDOperator {
    bool valid{false};
    int32_t latitude_e7{0};
    int32_t longitude_e7{0};
};

struct ODIDRecentEntry {
    using Key = uint64_t;
    static constexpr Key invalid_key = 0xffffffffffffffffULL;

    uint64_t mac_key{0};
    uint8_t mac[6]{};
    std::string uas_id{};       // Basic ID (serial / CAA registration / UTM UUID)
    std::string operator_id{};  // Operator ID message (e.g. EU operator registration number)
    uint8_t id_type{0};
    uint8_t ua_type{0};
    ODIDPosition position{};
    ODIDOperator op{};
    int max_dB{-128};
    uint8_t channel{0};
    size_t received_count{0};

    ODIDRecentEntry()
        : ODIDRecentEntry{0} {
    }

    ODIDRecentEntry(const Key key)
        : mac_key{key} {
    }

    Key key() const {
        return mac_key;
    }
};

using ODIDRecentEntries = RecentEntries<ODIDRecentEntry>;
using ODIDRecentEntriesView = RecentEntriesView<ODIDRecentEntries>;

class ODIDRecentEntryDetailView : public View {
   public:
    std::function<void(void)> on_close{};

    ODIDRecentEntryDetailView(NavigationView& nav);

    void set_entry(const ODIDRecentEntry& new_entry);
    const ODIDRecentEntry& entry() const { return entry_; };

    void update_position();
    void focus() override;
    void paint(Painter&) override;
    bool add_map_marker(const ODIDRecentEntry& entry);
    void update_map_markers(ODIDRecentEntries& entries);

    ODIDRecentEntryDetailView(const ODIDRecentEntryDetailView& Entry);
    ODIDRecentEntryDetailView& operator=(const ODIDRecentEntryDetailView& Entry);

   private:
    void on_save();

    NavigationView& nav_;
    ODIDRecentEntry entry_{};

    Button button_save{
        {UI_POS_X(0), UI_POS_Y(16), UI_POS_WIDTH(8), UI_POS_HEIGHT(2)},
        "Save"};
    Button button_see_map{
        {UI_POS_X(9), UI_POS_Y(16), UI_POS_WIDTH(12), UI_POS_HEIGHT(2)},
        "See on map"};
    Button button_done{
        {UI_POS_X(22), UI_POS_Y(16), UI_POS_WIDTH(8), UI_POS_HEIGHT(2)},
        "Done"};
    GeoMapView* geomap_view{nullptr};
    bool send_updates{false};

    Rect draw_field(
        Painter& painter,
        const Rect& draw_rect,
        const Style& style,
        const std::string& label,
        const std::string& value);
};

class ODIDAppView : public View {
   public:
    ODIDAppView(NavigationView& nav);
    ~ODIDAppView();

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter&) override {};
    void focus() override;

    std::string title() const override { return "Drone RID"; };

   private:
    void on_data(const BlePacketData* packet);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const ODIDRecentEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        2402000000 /* frequency */,
        4000000 /* bandwidth */,
        4000000 /* sampling rate */,
        ReceiverModel::Mode::WidebandFMAudio};

    uint8_t channel_index{0};
    uint8_t channel_number{37};
    bool auto_channel{false};

    app_settings::SettingsManager settings_{
        "rx_odid",
        app_settings::Mode::RX,
        {{"channel_index"sv, &channel_index}}};

    ODIDRecentEntries recent{};

    RecentEntriesColumns columns{{
        {"ID", 17},
        {"Hits", 5},
        {"dBm", 4},
    }};
    ODIDRecentEntriesView recent_entries_view{columns, recent};
    ODIDRecentEntryDetailView recent_entry_detail_view{nav_};

    static constexpr auto header_height = 1 * 16;

    OptionsField options_channel{
        {UI_POS_X(0), UI_POS_Y(0)},
        5,
        {{"Ch.37", 37},
         {"Ch.38", 38},
         {"Ch.39", 39},
         {"Auto", 40}}};

    RFAmpField field_rf_amp{
        {13 * 8, UI_POS_Y(0)}};
    LNAGainField field_lna{
        {15 * 8, UI_POS_Y(0)}};
    VGAGainField field_vga{
        {18 * 8, UI_POS_Y(0)}};

    RSSI rssi{
        {UI_POS_X(21), UI_POS_Y(0), UI_POS_WIDTH_REMAINING(23), 4}};
    AudioVolumeField field_volume{
        {UI_POS_X_RIGHT(2), UI_POS_Y(0)}};
    Channel channel{
        {UI_POS_X(21), 5, UI_POS_WIDTH_REMAINING(23), 4}};

    SignalToken signal_token_tick_second{};
    bool got_new_packet{false};

    MessageHandlerRegistration message_handler_packet{
        Message::ID::BlePacket,
        [this](Message* const p) {
            const auto message = static_cast<const BLEPacketMessage*>(p);
            this->on_data(message->packet);
        }};
};

}  // namespace ui::external_app::odid_rx

#endif /*__ODID_APP_H__*/
