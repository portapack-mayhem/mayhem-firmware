/*
 * Copyright (C) 2026 HTotoo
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
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 */

#ifndef __UI_RDS_RX_H__
#define __UI_RDS_RX_H__

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_freq_field.hpp"
#include "app_settings.hpp"
#include "radio_state.hpp"
#include "message.hpp"
#include "rds_decoder.hpp"
#include <cstdint>
#include <string>

using namespace ui;

namespace ui::external_app::rds_rx {

class RdsBoardWidget : public Widget {
   public:
    static constexpr size_t kMaxVisibleRows = 26;
    static constexpr size_t kLineCap = 96;

    RdsBoardWidget(Rect parent_rect, const RdsDecoder& decoder);

    void paint(Painter& painter) override;
    void on_show() override;
    void on_focus() override;
    void on_blur() override;
    bool on_key(const KeyEvent event) override;
    bool on_encoder(const EncoderEvent event) override;
    bool on_touch(const TouchEvent event) override;

    void set_raw_mode(bool raw);
    void set_rbds_mode(bool rbds);
    void invalidate_cache(bool full_clear = true);
    void reset_scroll();

   private:
    struct CachedLine {
        char text[kLineCap]{};
        uint16_t fg{0};
        uint16_t bg{0};
        bool valid{false};
    };

    const RdsDecoder& decoder_;
    bool raw_mode_{false};
    bool rbds_mode_{false};
    bool full_clear_{true};
    bool dividers_dirty_{true};

    int16_t scroll_offset_{0};
    int16_t last_total_rows_{0};
    uint8_t prev_drawn_rows_{0};

    CachedLine rendered_hero_{};
    CachedLine rendered_rows_[kMaxVisibleRows]{};
    CachedLine rendered_footer_{};

    static void draw_padded_line(Painter& painter, Point p, const Font& font,
                                 Color fg, Color bg, const char* text, size_t max_cols);
    bool update_cached_line(CachedLine& cache, Painter& painter, Point p, const Font& font,
                            Color fg, Color bg, const char* text, size_t max_cols);

    void build_hero(char* buf, size_t cap, Color& fg) const;
    void build_footer(char* buf, size_t cap, size_t max_cols, int16_t total_rows, int16_t visible_rows) const;

    void scroll_by(int16_t delta);
};

class RdsRxView : public View {
   public:
    RdsRxView(NavigationView& nav);
    ~RdsRxView();
    void focus() override;
    void paint(Painter& painter) override;
    void on_show() override;

    std::string title() const override { return "RDS RX"; };

   private:
    NavigationView& nav_;
    RxRadioState radio_state_{};
    bool rbds_mode_{false};
    app_settings::SettingsManager settings_{
        "rx_rds",
        app_settings::Mode::RX,
        {
            {"rbds"sv, &rbds_mode_},
        }};

    RdsDecoder decoder_{};

    // Row 0: Standard radio header
    RxFrequencyField field_frequency{{UI_POS_X(0), UI_POS_Y(0)}, nav_};
    RFAmpField field_rf_amp{{UI_POS_X(11), UI_POS_Y(0)}};
    LNAGainField field_lna{{UI_POS_X(13), UI_POS_Y(0)}};
    VGAGainField field_vga{{UI_POS_X(16), UI_POS_Y(0)}};
    RSSI rssi{{UI_POS_X(20), 2, UI_POS_WIDTH_REMAINING(20) - 2, 4}};
    Channel channel{{UI_POS_X(20), 8, UI_POS_WIDTH_REMAINING(20) - 2, 4}};

    // Row 1: Compact control bar + throttled status
    OptionsField options_view{
        {UI_POS_X(0), UI_POS_Y(1) + 1},
        4,
        {
            {"Info", 0},
            {"Raw ", 1},
        }};

    OptionsField options_std{
        {UI_POS_X(5), UI_POS_Y(1) + 1},
        4,
        {
            {"RDS ", 0},
            {"RBDS", 1},
        }};

    Button button_clear{
        {UI_POS_X(10), UI_POS_Y(1) + 1, UI_POS_WIDTH(4), 16},
        "Clr"};

    Text text_status{
        {UI_POS_X(15), UI_POS_Y(1) + 1, UI_POS_WIDTH_REMAINING(15), 16},
        ""};

    // Main smart flicker-free RDS dashboard
    RdsBoardWidget board_{
        {0, 35, screen_width, static_cast<Dim>(screen_height - 16 - 35)},
        decoder_};

    bool raw_mode_{false};
    systime_t last_status_ms_{0};
    systime_t last_raw_paint_ms_{0};
    char last_status_text_[20]{};

    void on_data_rds(const RDSGroupMessage& message);
    void reset_station();
    void update_status_text(bool force);

    MessageHandlerRegistration message_handler_rds{
        Message::ID::RdsData,
        [this](Message* const p) {
            this->on_data_rds(*static_cast<const RDSGroupMessage*>(p));
        }};
};

}  // namespace ui::external_app::rds_rx

#endif  // __UI_RDS_RX_H__
