/*
 * Copyright (C) 2026 Villu Sepman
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

/* Analog FPV video (5.8 GHz, FM) as a small black-and-white picture.
 * The M4 image fpv_rx decodes; this view tunes, shows each picture the M4
 * finishes and tells it when the screen is done with it. */

#ifndef __UI_FPV_RX_H__
#define __UI_FPV_RX_H__

#include <array>
#include <cstdint>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_rssi.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::fpv_rx {

/* Where the picture goes. It is drawn straight to the screen when a field
 * arrives; this widget only keeps the place and knows whether it is on show. */
class Picture : public Widget {
   public:
    explicit Picture(Rect parent_rect)
        : Widget{parent_rect} {}

    void paint(Painter& painter) override;
    void on_show() override { shown_ = true; }
    void on_hide() override { shown_ = false; }
    bool shown() const { return shown_; }

   private:
    bool shown_{false};
};

class FpvRxView : public View {
   public:
    explicit FpvRxView(NavigationView& nav);
    ~FpvRxView();

    FpvRxView(const FpvRxView&) = delete;
    FpvRxView& operator=(const FpvRxView&) = delete;

    void focus() override;
    std::string title() const override { return "FPV Video"; }

   private:
    static constexpr uint32_t kSamplingRate = 20000000;
    static constexpr uint32_t kBandwidth = 14000000;
    static constexpr rf::Frequency kDefaultFrequency = 5780000000LL; /* F3 */
    static constexpr rf::Frequency kLowestFrequency = 900000000LL;

    void on_frame(const FpvRxFrameMessage& message);
    void draw_rows(FpvRxRows& rows);
    void on_channel_changed(int32_t mhz);
    void sync_channel_to_frequency();
    void send_config();
    void update_status(const FpvRxFrameMessage& message);

    /* The scan: every channel in turn, the strongest one kept if it turns
     * out to carry video. It runs on the M4's messages, one step each. */
    void start_scan();
    void cancel_scan();
    void scan_step(const FpvRxFrameMessage& message);
    void scan_tune(rf::Frequency frequency);
    void scan_finish(bool found);

    enum class Scan : uint8_t { Off,
                                Sweep,
                                Check };
    Scan scan_{Scan::Off};
    uint8_t scan_index_{0};
    uint8_t scan_wait_{0};
    uint8_t scan_best_index_{0};
    int8_t scan_best_offset_{0}; /* of the signal from the channel, 100 kHz */
    uint32_t scan_best_power_{0};
    rf::Frequency scan_return_{0};

    NavigationView& nav_;

    /* The frequency is set in the constructor: RadioState takes 32 bits of Hz,
     * and 5.8 GHz does not fit. For the same reason it is saved here and not
     * as the common rx_frequency. */
    RxRadioState radio_state_{ReceiverModel::Mode::SpectrumAnalysis};

    uint8_t polarity_{0}; /* 0 auto, 1 as received, 2 turned over */
    uint64_t frequency_{0};

    app_settings::SettingsManager settings_{
        "rx_fpv_video",
        app_settings::Mode::RX,
        {
            {"polarity"sv, &polarity_},
            {"frequency"sv, &frequency_},
        }};

    std::array<ui::Color, 256> grey_{};
    uint16_t pictures_{0};
    uint16_t dropped_{0};
    uint8_t peak_{0};
    systime_t status_since_{0};

    OptionsField field_channel{
        {UI_POS_X(0), UI_POS_Y(0)},
        2,
        {}};

    RxFrequencyField field_frequency{
        {UI_POS_X(3), UI_POS_Y(0)},
        nav_};

    RFAmpField field_rf_amp{
        {UI_POS_X(13), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(15), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(18), UI_POS_Y(0)}};

    RSSI rssi{
        {UI_POS_X(21), UI_POS_Y(0) + 4, UI_POS_WIDTH(9), 8}};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(24), 16},
        "No picture yet"};

    OptionsField field_polarity{
        {UI_POS_X(25), UI_POS_Y(1)},
        4,
        {
            {"Auto", 0},
            {"Norm", 1},
            {"Inv", 2},
        }};

    Picture picture{
        {0, UI_POS_Y(2) + 4, 240, 180}};

    Text text_load{
        {UI_POS_X(0), UI_POS_Y(2) + 4 + 180 + 4, UI_POS_WIDTH(22), 16},
        ""};

    Button button_scan{
        {UI_POS_X(23), UI_POS_Y(2) + 4 + 180 + 2, UI_POS_WIDTH(7), 24},
        "Scan"};

    MessageHandlerRegistration message_handler_frame{
        Message::ID::FpvRx,
        [this](const Message* const p) {
            on_frame(*reinterpret_cast<const FpvRxFrameMessage*>(p));
        }};
};

}  // namespace ui::external_app::fpv_rx

#endif /* __UI_FPV_RX_H__ */
