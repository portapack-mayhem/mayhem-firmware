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

#ifndef __ACARS_APP_H__
#define __ACARS_APP_H__

#include "app_settings.hpp"
#include "radio_state.hpp"
#include "ui_widget.hpp"
#include "ui_receiver.hpp"
#include "ui_freq_field.hpp"
#include "ui_rssi.hpp"
#include "log_file.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "message.hpp"

#include <list>

namespace ui::external_app::acars_rx {

// Decoded ACARS message fields extracted from a raw frame.
// The reflected CRC-16/CCITT (poly 0x8408) is verified over the frame text
// plus the two trailing CRC bytes (residue zero); crc_ok reflects that result.
struct AcarsDecoded {
    bool crc_ok{false};
    std::string reg{};
    std::string label{};
    std::string flight_id{};
    std::string msg_num{};
    char block_id{'\0'};
    std::string txt{};

    // A downlink (block id '0'..'9') is sent by the aircraft; an uplink is sent to it.
    bool from_aircraft() const { return block_id >= '0' && block_id <= '9'; }
};

// Decode a raw ACARS frame: verify the CRC and extract fixed-offset fields.
// 'raw' is the frame text (parity bit still set); crc0/crc1 are the two CRC
// bytes received after it. Returns a partially-filled AcarsDecoded (txt error
// only) if the frame is too short.
AcarsDecoded acars_decode(const std::string& raw, uint8_t crc0, uint8_t crc1);

// Format a decoded ACARS message for logging.
std::string acars_format(const AcarsDecoded& msg);

class ACARSLogger {
   public:
    Optional<File::Error> append(const std::filesystem::path& filename) {
        return log_file.append(filename);
    }
    void log_str(std::string msg);

   private:
    LogFile log_file{};
};

// Options in the Config screen, kept in the app settings.
struct AcarsSettings {
    bool enable_log = false;  // decoded frames to LOGS/ACARS.TXT
    bool small_font = false;  // list and detail view in the 5x8 font
};

class AcarsSettingsView : public View {
   public:
    AcarsSettingsView(NavigationView& nav, AcarsSettings& settings);

    std::string title() const override { return "ACARS Config"; };
    void focus() override { button_save.focus(); }

   private:
    AcarsSettings& settings_;

    Checkbox check_log{
        {UI_POS_X(2), UI_POS_Y(1)},
        10,
        "Enable Log"};
    Checkbox check_small_font{
        {UI_POS_X(2), UI_POS_Y(3)},
        14,
        "Use Small Font"};
    Button button_save{
        {UI_POS_X_CENTER(10), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(10), UI_POS_HEIGHT(2)},
        "Save"};
};

// One aircraft, keyed by its registration (tail number), with what it last said.
// ACARS frames carry no ICAO address, so the registration is the identity.
struct AcarsRecent {
    using Key = std::string;
    static constexpr const char* invalid_key = "\x01";
    static constexpr size_t MAX_ENTRIES = 32;

    std::string reg{};     // registration = key
    std::string flight{};  // last flight id seen (downlink frames)
    std::string label{};   // last label
    uint32_t count{0};     // messages decoded (CRC ok)
    rtc::RTC last_seen{};

    AcarsRecent()
        : AcarsRecent{invalid_key} {}
    AcarsRecent(const Key key)
        : reg{key} {}

    Key key() const { return reg; }
    void update(const AcarsDecoded& d);
};

using AcarsRecents = RecentEntries<AcarsRecent>;
using AcarsRecentsView = RecentEntriesView<AcarsRecents>;

// Decoded text messages of all aircraft, newest first. One store for the app, bounded in
// count and in bytes for the M0 heap; the oldest go first. The log keeps everything.
struct AcarsMessage {
    std::string key;  // registration
    rtc::RTC time;
    std::string head;  // "> LABEL num" from the aircraft, "< LABEL num" to it
    std::string text;
    bool crc_ok{true};  // green when good, red when the CRC failed
};

using AcarsMessages = std::list<AcarsMessage>;
constexpr size_t MAX_MESSAGES = 32;
constexpr size_t MAX_MESSAGE_BYTES = 4096;

// All messages of one aircraft in full, wrapped, to scroll through.
class AcarsMessagesView : public View {
   public:
    AcarsMessagesView(NavigationView& nav, const AcarsMessages& messages, const AcarsRecent::Key key, const std::string& title, const Style* style);

    std::string title() const override { return title_; };
    void focus() override;
    void paint(Painter& painter) override;
    bool on_key(const KeyEvent key) override;
    bool on_encoder(const EncoderEvent delta) override;

   private:
    NavigationView& nav_;
    const AcarsMessages& messages_;
    const AcarsRecent::Key key_;
    const std::string title_;
    int32_t scroll_{0};  // first line shown

    // Calls line(n, text, crc_ok) for every display line, n counting from 0; returns how many.
    size_t for_each_line(const size_t columns, const std::function<void(size_t, const std::string&, bool)>& line) const;
    void scroll(const int32_t delta);
};

// One aircraft in full: its fields and its most recent messages, with a way into the
// full message list and back to the overview.
class AcarsDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(void)> on_messages{};

    AcarsDetailView(const AcarsMessages& messages);

    void set_entry(const AcarsRecent& entry);
    const AcarsRecent& entry() const { return entry_; }

    void focus() override;
    void paint(Painter& painter) override;

   private:
    const AcarsMessages& messages_;
    AcarsRecent entry_{};

    Button button_messages{
        {UI_POS_X_CENTER(26), UI_POS_Y_BOTTOM(5), UI_POS_WIDTH(12), UI_POS_HEIGHT(2)},
        "Messages"};
    Button button_done{
        {UI_POS_X_CENTER(26) + UI_POS_WIDTH(14), UI_POS_Y_BOTTOM(5), UI_POS_WIDTH(12), UI_POS_HEIGHT(2)},
        "Back"};
};

class ACARSAppView : public View {
   public:
    ACARSAppView(NavigationView& nav);
    ~ACARSAppView();

    void set_parent_rect(const Rect new_parent_rect) override;
    void focus() override;

    std::string title() const override { return "ACARS"; };

   private:
    static constexpr Dim header_height = 2 * 16;

    NavigationView& nav_;
    RxRadioState radio_state_{
        131825000 /* frequency */,
        1750000 /* bandwidth */,
        2457600 /* sampling rate */
    };
    AcarsSettings acars_settings_{};
    app_settings::SettingsManager settings_{
        "rx_acars",
        app_settings::Mode::RX,
        {
            {"log"sv, &acars_settings_.enable_log},
            {"small_font"sv, &acars_settings_.small_font},
        }};

    uint32_t packet_counter{0};  // frames decoded with a good CRC
    uint32_t error_counter{0};   // frames received but failed the CRC

    RFAmpField field_rf_amp{
        {13 * 8, UI_POS_Y(0)}};
    LNAGainField field_lna{
        {15 * 8, UI_POS_Y(0)}};
    VGAGainField field_vga{
        {18 * 8, UI_POS_Y(0)}};
    RSSI rssi{
        {UI_POS_X(21), 0, UI_POS_WIDTH_REMAINING(24), 4}};
    Channel channel{
        {UI_POS_X(21), 5, UI_POS_WIDTH_REMAINING(24), 4}};

    RxFrequencyField field_frequency{
        {UI_POS_X(0), 0 * 8},
        nav_};
    // Row 1: messages decoded and what Config has switched on, and the Config button.
    Text text_status{
        {0, 1 * 16, 20 * 8, 1 * 16},
        ""};
    Button button_config{
        {UI_POS_X_RIGHT(9), 1 * 16, 6 * 8, 1 * 16},
        "Config"};
    AudioVolumeField field_volume{
        {screen_width - 2 * 8, 1 * 16}};

    // ACARS frames carry no ICAO address, so the identity is Reg + Flight ID.
    RecentEntriesColumns columns{{
        {"Reg", 8},
        {"Flight", 8},
        {"Frames", 0},
    }};
    AcarsRecents recent_{};
    AcarsRecentsView recent_view{columns, recent_};
    AcarsMessages messages_{};
    size_t message_bytes_{0};
    AcarsDetailView detail_view{messages_};

    std::unique_ptr<ACARSLogger> logger{};

    void on_packet(const ACARSPacketMessage* packet);
    void update_status();
    void refresh_ui();
    void update_entry(const AcarsDecoded& decoded);
    void add_message(const AcarsDecoded& decoded);
    void show_list();
    void show_detail(const AcarsRecent& entry);

    MessageHandlerRegistration message_handler_packet{
        Message::ID::ACARSPacket,
        [this](Message* const p) {
            const auto message = static_cast<const ACARSPacketMessage*>(p);
            this->on_packet(message);
        }};
};

}  // namespace ui::external_app::acars_rx

#endif /*__ACARS_APP_H__*/
