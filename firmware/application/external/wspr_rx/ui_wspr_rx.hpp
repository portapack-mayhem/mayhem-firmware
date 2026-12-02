/*
 * Copyright (C) 2026 Ivan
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

#ifndef __UI_WSPR_RX_H__
#define __UI_WSPR_RX_H__

#include "app_settings.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "receiver_model.hpp"
#include "ui.hpp"
#include "ui_channel.hpp"
#include "ui_freq_field.hpp"
#include "ui_receiver.hpp"
#include "ui_rssi.hpp"
#include "ui_widget.hpp"
#include "ui_station_table.hpp"
#include "ui_station_list.hpp"
#include "wspr_session.hpp"

namespace ui::external_app::wspr_rx {

class WSPRRxView : public View {
   public:
    WSPRRxView(NavigationView& nav);
    ~WSPRRxView();

    WSPRRxView(const WSPRRxView&) = delete;
    WSPRRxView& operator=(const WSPRRxView&) = delete;

    void focus() override;
    std::string title() const override { return "WSPR RX"; }

    void set_parent_rect(Rect new_parent_rect) override;

   private:
    /* The decoder needs the whole 1400-1600 Hz WSPR sub-band, which is why the receiver
     * runs at a wide sampling rate and the baseband narrows it rather than the radio. */
    static constexpr uint32_t sampling_rate = 3072000;
    static constexpr uint32_t baseband_bandwidth = 1750000;

    NavigationView& nav_;

    RxRadioState radio_state_{
        7038600 /* 40 m WSPR dial frequency */,
        baseband_bandwidth,
        sampling_rate};

    /* Receiver settings are kept in the app's own file. */
    app_settings::SettingsManager settings_{
        "rx_wspr",
        app_settings::Mode::RX};

    void on_packet(const WSPRPacketMessage* message);
    void on_status(const WSPRRxStatusMessage* message);
    /* Requests a new capture session (RX RESTART button or a dial change).
     * Records a fresh request id, stops accepting reports until the matching
     * ACK status arrives, and leaves the actual producer reset to the M4. */
    void request_session_restart();
    void on_tick_second();
    /* Places the children that depend on the parent size. */
    void apply_layout(Dim width, Dim height);
    /* Shows "No reports yet" only while the model is empty and the list is on screen. */
    void update_empty_state();

    static constexpr size_t status_line_chars = 30;
    Text text_status{{}, ""};

    RFAmpField field_rf_amp{
        {UI_POS_X(11), UI_POS_Y(0)}};

    LNAGainField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)}};

    VGAGainField field_vga{
        {UI_POS_X(16), UI_POS_Y(0)}};

    /* Live signal-level bars, top right of the radio row: RSSI above, channel
     * power below. No AGC in front of the decoder, and too much gain pins the
     * waterfall bins to the top of the byte scale where the decoder collapses;
     * the channel bar turns red before that happens. */
    RSSI rssi{
        {}};

    Channel channel{
        {}};

    AudioVolumeField field_volume{
        {UI_POS_X_RIGHT(2), UI_POS_Y(1)}};

    RxFrequencyField field_frequency{
        {UI_POS_X(0), UI_POS_Y(0)},
        nav_};

    /* The standard WSPR dial frequencies. Picking one retunes the receiver; the frequency
     * field above stays usable for anything else, and simply shows no band once the dial
     * no longer matches an entry. */
    OptionsField options_band{
        {UI_POS_X(0), UI_POS_Y(1)},
        5,
        /* set_by_value falls back to the first entry when the dial matches nothing, so
         * that entry has to mean "no band" rather than 160 m, or tuning by hand would
         * snap the receiver onto the first preset. */
        {{"---", 0},
         {"160", 1836600},
         {"80m", 3568600},
         {"60m", 5287200},
         {"40m", 7038600},
         {"30m", 10138700},
         {"20m", 14095600},
         {"17m", 18104600},
         {"15m", 21094600},
         {"12m", 24924600},
         {"10m", 28124600},
         {"6m ", 50293000}}};

    stations::StationTable station_table_{};

    /* A 0-width column fills the remaining width of the screen. */
    ui::RecentEntriesColumns columns_{{"CALL", 0}, {"N", 3}, {"GRID", 4}, {"PWR", 4}, {"SNR", 4}};
    WsprStationList station_list{columns_, station_table_.entries()};
    Text text_empty{{}, "No reports yet"};
    Text text_last_packet{{}, ""};
    LastReportLine last_line_{};

    /* RX RESTART / retune: every request gets a monotonic id and is
     * acknowledged by WSPRRxStatusMessage::restart_ack only after the M4
     * producer has actually reset at a buffer boundary. Until then the UI
     * accepts no WSPRPacket messages (reports already queued from the previous
     * session are discarded deterministically) and the button reads WAIT.
     * The station table and N counts are preserved; session/dial provenance is
     * recorded per station. */
    Button button_restart{
        {},
        "RX RESTART"};
    wspr::session::UiGate session_gate_{};
    uint16_t restart_request_seq_{0};

    /* The one deliberate button action: CLEAR LIST. Clears the station
     * table and the LAST line - never the capture or the decoder. The next
     * REPORT reappears in the table. */
    Button button_clear_list{
        {},
        "CLEAR LIST"};

    /* The baseband pushes a status after every admitted candidate attempt plus
     * a periodic heartbeat, but a quiet band must not leave an old word on
     * screen forever: after STATUS_STALE_TIMEOUT_S the tick rewrites the line
     * to "NO STATUS <age>s". status_last_tick_ is initialised in the ctor so
     * the override also covers a UI that never received a status at all. */
    systime_t status_last_tick_{0};
    bool status_stale_shown_{false};

    /* Change gate for the STATUS line: a fixed 30-char buffer, bounded
     * formatting, Text::set only when the rendered string changed. */
    char status_buf_[status_line_chars + 1]{};
    char status_prev_[status_line_chars + 1]{};

    /* 1 Hz UI tick token (always registered; see on_tick_second). */
    SignalToken tick_token_{};

    MessageHandlerRegistration message_handler_packet{
        Message::ID::WSPRPacket,
        [this](const Message* const p) {
            this->on_packet(static_cast<const WSPRPacketMessage*>(p));
        }};

    MessageHandlerRegistration message_handler_status{
        Message::ID::WSPRRxStatus,
        [this](const Message* const p) {
            this->on_status(static_cast<const WSPRRxStatusMessage*>(p));
        }};
};

}  // namespace ui::external_app::wspr_rx

#endif  // __UI_WSPR_RX_H__
