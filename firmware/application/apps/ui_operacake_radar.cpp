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

#include "ui_operacake_radar.hpp"
#include "ui_operacake.hpp"

#include "baseband_api.hpp"
#include "portapack.hpp"
#include "string_format.hpp"
#include "utility.hpp"

#include <algorithm>
#include <cstdlib>

using namespace operacake;
using namespace portapack;

namespace ui {

/* ---- OperaCakeRadar ------------------------------------------------------ */

OperaCakeRadar::OperaCakeRadar(Rect parent_rect)
    : Widget{parent_rect} {
    levels_.fill(no_level);
}

/* The last two text rows of the widget list the levels. */
Point OperaCakeRadar::centre() const {
    const auto r = screen_rect();
    return {r.left() + r.width() / 2, r.top() + (r.height() - UI_POS_HEIGHT(2)) / 2};
}

/* Leaves room for the port names around the rim. */
int OperaCakeRadar::radius() const {
    const auto r = screen_rect();
    return std::min<int>(r.width(), r.height() - UI_POS_HEIGHT(2)) / 2 - 12;
}

int OperaCakeRadar::length(int32_t db) const {
    if (db == no_level)
        return 0;
    const int32_t above = clip<int32_t>(db - (rim_db_ - range_db), 1, range_db);
    return above * radius() / range_db;
}

uint8_t OperaCakeRadar::strongest() const {
    uint8_t best = no_port;
    for (uint8_t port = 0; port < port_count; port++) {
        if (levels_[port] != no_level && (best == no_port || levels_[port] > levels_[best]))
            best = port;
    }
    return best;
}

/* Puts the rim just above the strongest level, in steps of 10 dB. It comes
 * down late, so that a level near a step does not redraw all the time. */
bool OperaCakeRadar::fit_scale() {
    if (strongest_ == no_port)
        return false;

    const int32_t db = levels_[strongest_];
    if (db <= rim_db_ && db > rim_db_ - 15)
        return false;

    int32_t rim = 20;
    while (rim - 10 >= db && rim > -60)
        rim -= 10;

    const bool changed = rim != rim_db_;
    rim_db_ = rim;
    return changed;
}

void OperaCakeRadar::set_level(uint8_t port, int32_t db) {
    if (port >= port_count)
        return;

    levels_[port] = db;
    changed_ |= 1 << port;

    const uint8_t previous = strongest_;
    strongest_ = strongest();
    if (strongest_ != previous) {  // both change their colour
        if (previous != no_port)
            redraw_ |= 1 << previous;
        redraw_ |= 1 << strongest_;
    }

    if (fit_scale())
        start_over();
    else
        set_dirty();
}

void OperaCakeRadar::clear_levels() {
    levels_.fill(no_level);
    strongest_ = no_port;
    start_over();
}

void OperaCakeRadar::start_over() {
    blank_ = true;
    set_dirty();
}

/* The part of a lobe between two lengths, line by line. A pixel belongs to it or
 * not, whatever the two lengths are, so what was drawn can be erased exactly. */
void OperaCakeRadar::draw_lobe(uint8_t port, Color color, int from, int to) {
    if (from >= to)
        return;

    const auto origin = centre();
    const int bearing = manager_.bearing(port);
    const Point first = fast_polar_to_point(bearing - half_width, 1024);
    const Point last = fast_polar_to_point(bearing + half_width, 1024);

    /* The box around it. The arc leaves its three points by less than a pixel. */
    int left = to, right = -to, top = to, bottom = -to;
    for (int angle = bearing - half_width; angle <= bearing + half_width; angle += half_width) {
        for (const int distance : {from, to}) {
            const Point p = fast_polar_to_point(angle, distance);
            left = std::min(left, p.x() - 1);
            right = std::max(right, p.x() + 1);
            top = std::min(top, p.y() - 1);
            bottom = std::max(bottom, p.y() + 1);
        }
    }

    for (int y = top; y <= bottom; y++) {
        int start = 0;
        bool inside = false;
        for (int x = left; x <= right + 1; x++) {
            const int square = x * x + y * y;
            const bool now = x <= right &&
                             square >= from * from && square < to * to &&
                             first.x() * y >= first.y() * x &&
                             last.x() * y <= last.y() * x;
            if (now == inside)
                continue;

            inside = now;
            if (inside)
                start = x;
            else
                display.fill_rectangle({origin + Point{start, y}, {x - start, 1}}, color);
        }
    }
}

/* Erasing a part of a lobe leaves a hole in those that point nearly the same way. */
void OperaCakeRadar::redraw_overlapping(uint8_t port) {
    for (uint8_t other = 0; other < port_count; other++) {
        if (other == port || manager_.bearing(other) == no_antenna)
            continue;
        const int apart = std::abs(manager_.bearing(other) - manager_.bearing(port));
        if (std::min(apart, 360 - apart) <= 2 * half_width)
            redraw_ |= 1 << other;
    }
}

/* A ring each 20 dB. */
void OperaCakeRadar::draw_rings(int bearing, int half_angle) {
    const auto origin = centre();
    const auto color = Theme::getInstance()->fg_medium->foreground;
    for (int ring = 1; ring <= 3; ring++) {
        for (int angle = bearing - half_angle; angle < bearing + half_angle; angle++)
            display.draw_pixel(origin + fast_polar_to_point(angle, radius() * ring / 3), color);
    }
}

void OperaCakeRadar::draw_antenna(Painter& painter, uint8_t port) {
    const auto background = Theme::getInstance()->bg_darkest->background;
    const auto r = screen_rect();
    const int bearing = manager_.bearing(port);
    const bool best = port == strongest_;
    const auto color = best ? Theme::getInstance()->fg_green->foreground : Theme::getInstance()->fg_cyan->foreground;
    const char* const name = operacake_port_name(port) + 1;  // without the leading P

    /* Level list, side A then side B, four to a row. */
    std::string text;
    if (bearing != no_antenna)
        text = std::string{name} + (levels_[port] == no_level ? "  --" : to_string_dec_int(levels_[port], 4));
    text.resize(7, ' ');
    painter.draw_string(
        {r.left() + (port % 4) * (r.width() / 4), r.bottom() - UI_POS_HEIGHT(2 - port / 4)},
        font::fixed_8x16, color, background, text);

    if (bearing == no_antenna)
        return;

    const int now = length(levels_[port]);
    if (drawn_[port] > now) {
        draw_lobe(port, background, now, drawn_[port]);
        redraw_overlapping(port);
    }
    draw_lobe(port, color, (redraw_ & (1 << port)) ? 0 : drawn_[port], now);
    drawn_[port] = now;
    draw_rings(bearing, half_width + 2);

    painter.draw_string(
        centre() + fast_polar_to_point(bearing, radius() + 7) - Point{5, 4},
        font::fixed_5x8, color, background, name);
}

void OperaCakeRadar::paint(Painter& painter) {
    if (blank_) {
        const auto r = screen_rect();
        const auto background = Theme::getInstance()->bg_darkest->background;
        painter.fill_rectangle(r, background);
        draw_rings(180, 180);
        painter.draw_string(
            {r.left(), r.top()},
            font::fixed_5x8, Theme::getInstance()->fg_light->foreground, background,
            "rim " + to_string_dec_int(rim_db_) + " dB");

        drawn_.fill(0);
        changed_ = 0xFF;
        redraw_ = 0;
        blank_ = false;
    }

    /* A lobe damaged by a later one waits for the next level, which is soon. */
    for (uint8_t port = 0; port < port_count; port++) {
        const uint8_t bit = 1 << port;
        if ((changed_ | redraw_) & bit) {
            draw_antenna(painter, port);
            changed_ &= ~bit;
            redraw_ &= ~bit;
        }
    }
}

/* ---- OperaCakeRadarView -------------------------------------------------- */

OperaCakeRadarView::OperaCakeRadarView(NavigationView& nav, uint8_t board)
    : board_{board},
      field_frequency{{UI_POS_X(0), UI_POS_Y(0)}, nav},
      options_level_time{{UI_POS_X(25), UI_POS_Y(0)}, 5, level_time_options()},
      options_port{{UI_POS_X(5), UI_POS_Y(1)}, 3, operacake_port_options()} {
    add_children({&labels,
                  &field_frequency,
                  &field_lna,
                  &field_vga,
                  &field_rf_amp,
                  &options_level_time,
                  &options_port,
                  &options_used,
                  &field_bearing,
                  &text_error,
                  &help_level_time,
                  &radar});

    text_error.set_style(Theme::getInstance()->fg_red);
    help_level_time.set_style(Theme::getInstance()->bg_darkest_small);

    options_port.on_change = [this](size_t, OptionsField::value_t) {
        refresh_antenna();
    };
    options_used.on_change = [this](size_t, OptionsField::value_t) {
        change_antenna();
    };
    field_bearing.on_change = [this](int32_t) {
        change_antenna();
    };
    refresh_antenna();

    options_level_time.on_change = [this](size_t, OptionsField::value_t ms) {
        level_time_ = ms;
        help_level_time.set(ms);
        baseband::set_channel_stats_interval(ms);
    };
    options_level_time.set_by_value(level_time_);
    level_time_ = options_level_time.selected_index_value();
    help_level_time.set(level_time_);
    baseband::set_channel_stats_interval(level_time_);

    baseband::run_image(portapack::spi_flash::image_tag_nfm_audio);
    receiver_model.set_modulation(ReceiverModel::Mode::NarrowbandFMAudio);
    receiver_model.set_nbfm_configuration(2);  // 16 kHz
    receiver_model.enable();

    frequency_ = receiver_model.target_frequency();
    next_antenna();
}

OperaCakeRadarView::~OperaCakeRadarView() {
    receiver_model.disable();
    baseband::shutdown();
    baseband::set_channel_stats_interval(baseband::default_channel_stats_interval);
    manager_.release();
    if (changed_)
        manager_.save();
}

void OperaCakeRadarView::focus() {
    field_frequency.focus();
}

/* This erases the radar too, when the frequency keypad closes for instance. */
void OperaCakeRadarView::paint(Painter& painter) {
    View::paint(painter);
    radar.start_over();
}

/* Shows the selected port's antenna in the fields. */
void OperaCakeRadarView::refresh_antenna() {
    const int16_t bearing = manager_.bearing(options_port.selected_index_value());

    updating_ = true;
    options_used.set_by_value(bearing == no_antenna ? 0 : 1);
    if (bearing != no_antenna)
        field_bearing.set_value(bearing);
    updating_ = false;
}

/* Takes the fields over into the selected port's antenna. */
void OperaCakeRadarView::change_antenna() {
    if (updating_)
        return;

    const bool used = options_used.selected_index_value() != 0;
    manager_.set_bearing(options_port.selected_index_value(), used ? field_bearing.value() : no_antenna);
    changed_ = true;
    radar.clear_levels();
}

/* Moves on to the next port that has an antenna. */
void OperaCakeRadarView::next_antenna() {
    switched_ = false;
    for (uint8_t i = 1; i <= port_count; i++) {
        const uint8_t port = (port_ + i) % port_count;
        if (manager_.bearing(port) == no_antenna)
            continue;

        port_ = port;
        switched_ = manager_.take_over(board_, port, port);
        baseband::restart_channel_stats();
        text_error.set(switched_ ? "" : "ERROR");
        return;
    }
}

void OperaCakeRadarView::on_statistics_update(const ChannelStatistics& statistics) {
    if (!baseband::is_current(statistics))  // the level of the previous antenna
        return;

    if (frequency_ != receiver_model.target_frequency()) {
        frequency_ = receiver_model.target_frequency();
        radar.clear_levels();
        baseband::restart_channel_stats();
        return;
    }

    /* The next one is measured while this one is drawn, by paint(). */
    const uint8_t port = port_;
    const bool measured = switched_ && manager_.bearing(port) != no_antenna;
    next_antenna();
    if (measured)
        radar.set_level(port, statistics.max_db);
}

}  // namespace ui
