/*
 * Copyright (C) 2026 Mayhem firmware contributors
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

#ifndef __UI_OPERACAKE_RADAR_HPP__
#define __UI_OPERACAKE_RADAR_HPP__

#include "operacake_manager.hpp"

#include "app_settings.hpp"
#include "event_m0.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "ui.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_rssi.hpp"
#include "ui_widget.hpp"

#include <array>

namespace ui {

/* One lobe per antenna, drawn at its bearing (0 is up, clockwise). It is an RSSI
 * bar that starts at the centre: blue up to the lowest value, red up to the highest
 * one, with a white line at the average. The antenna with the strongest channel
 * level has its name in green: the RSSI also counts what is next to the channel.
 *
 * The centre and the border are the lowest and the highest RSSI measured since the
 * last clear_levels(), or the two ends of what the receiver can give. */
class OperaCakeRadar : public Widget {
   public:
    OperaCakeRadar(Rect parent_rect);

    /* Only takes the level over, paint() draws it. Drawing takes longer than a
     * measurement can: done in a message handler, the next message would always be
     * there already, and the event loop would never get to the keys, the touch
     * screen and the serial port. */
    void set_level(uint8_t port, const ChannelStatistics& level);
    void clear_levels();
    void set_full_scale(bool full);

    /* The next paint() draws everything, not only what has changed. */
    void start_over();

    void paint(Painter& painter) override;

   private:
    static constexpr int rings = 3;        // the last one is the border
    static constexpr int half_width = 12;  // of a lobe, in degrees
    static constexpr int min_span = 10;    // from the centre to the border, about 4 dB

    enum class Part : uint8_t {
        None,
        Low,      // up to the lowest value
        High,     // up to the highest one
        Average,  // the line
        Same,     // as on the screen
    };

    /* Distances from the centre. */
    struct Lobe {
        int min{0};
        int avg{0};
        int max{0};

        Part part(int distance) const;
    };

    int centre_level() const;
    int border_level() const;
    bool widen_scale(const ChannelStatistics& level);
    Point centre() const;
    int radius() const;
    int length(int rssi) const;
    Lobe lobe(uint8_t port) const;
    bool measured(uint8_t port) const { return levels_[port].count > 0; }
    uint8_t strongest() const;
    uint8_t overlapping(uint8_t port) const;

    static Color part_color(Part part);
    void draw_lobe(uint8_t port, Color color, int from, int to);
    void draw_rings(int bearing, int half_angle);
    void draw_scale(Painter& painter);
    void draw_antenna(Painter& painter, uint8_t port);

    operacake::OperaCakeManager& manager_{operacake::OperaCakeManager::instance()};

    std::array<ChannelStatistics, operacake::port_count> levels_{};
    std::array<Lobe, operacake::port_count> drawn_{};  // on the screen
    uint8_t strongest_{operacake::no_port};

    bool full_scale_{false};
    int lowest_{255};  // RSSI measured, above highest_ when there is none yet
    int highest_{0};

    /* What paint() has to do, one bit for each port. */
    bool blank_{true};  // nothing is on the screen yet
    bool scale_changed_{true};
    uint8_t changed_{0};  // new level
    uint8_t redraw_{0};   // the whole lobe, not only what has changed in it
};

class OperaCakeRadarView : public View {
   public:
    OperaCakeRadarView(NavigationView& nav, uint8_t board);
    ~OperaCakeRadarView();

    void focus() override;
    void paint(Painter& painter) override;
    std::string title() const override { return "Antenna radar"; };

   private:
    void on_statistics_update(const ChannelStatistics& statistics);
    void next_antenna();
    void refresh_antenna();
    void change_antenna();
    bool radio_changed();

    operacake::OperaCakeManager& manager_{operacake::OperaCakeManager::instance()};

    uint32_t level_time_{50};  // ms on each antenna
    bool full_scale_{false};

    RxRadioState radio_state_{};
    app_settings::SettingsManager settings_{
        "rx_opera_radar",
        app_settings::Mode::RX,
        {{"level_time"sv, &level_time_},
         {"full_scale"sv, &full_scale_}}};

    const uint8_t board_;
    uint8_t port_{operacake::PB4};  // so that the first turn starts with PA1
    bool switched_{false};
    rf::Frequency frequency_{0};
    uint8_t lna_{0};
    uint8_t vga_{0};
    bool rf_amp_{false};
    bool updating_{false};
    bool changed_{false};

    Labels labels{
        {{UI_POS_X(11), UI_POS_Y(0)}, "L:   V:   A:", Theme::getInstance()->fg_light->foreground},
        {{UI_POS_X(0), UI_POS_Y(1)}, "Port          at     deg", Theme::getInstance()->fg_light->foreground},
        {{UI_POS_X(18), UI_POS_Y(2)}, "Scale:", Theme::getInstance()->fg_light->foreground}};

    RxFrequencyField field_frequency;

    LNAGainField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)}};

    VGAGainField field_vga{
        {UI_POS_X(18), UI_POS_Y(0)}};

    RFAmpField field_rf_amp{
        {UI_POS_X(23), UI_POS_Y(0)}};

    OptionsField options_level_time;

    OptionsField options_port;

    OptionsField options_used{
        {UI_POS_X(9), UI_POS_Y(1)},
        4,
        {{"none", 0},
         {"used", 1}}};

    NumberField field_bearing{
        {UI_POS_X(17), UI_POS_Y(1)},
        3,
        {0, 355},
        5,
        '0',
        true};

    Text text_error{
        {UI_POS_X(25), UI_POS_Y(1), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        ""};

    LevelTimeHelp help_level_time{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_WIDTH(18), UI_POS_HEIGHT(1)}};

    OptionsField options_scale{
        {UI_POS_X(24), UI_POS_Y(2)},
        4,
        {{"auto", false},
         {"full", true}}};

    OperaCakeRadar radar{
        {0, UI_POS_Y(3), screen_width, UI_POS_HEIGHT_REMAINING(4)}};

    MessageHandlerRegistration message_handler_stats{
        Message::ID::ChannelStatistics,
        [this](const Message* const p) {
            this->on_statistics_update(static_cast<const ChannelStatisticsMessage*>(p)->statistics);
        }};
};

}  // namespace ui

#endif /*__UI_OPERACAKE_RADAR_HPP__*/
