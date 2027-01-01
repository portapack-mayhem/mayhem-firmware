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
}

OperaCakeRadar::Part OperaCakeRadar::Lobe::part(int distance) const {
    if (distance >= max)
        return Part::None;
    if (distance == avg || distance == avg - 1)
        return Part::Average;
    return distance < min ? Part::Low : Part::High;
}

/* The last two text rows of the widget list the levels. */
Point OperaCakeRadar::centre() const {
    const auto r = screen_rect();
    return {r.left() + r.width() / 2, r.top() + (r.height() - UI_POS_HEIGHT(2)) / 2};
}

/* Leaves room for the port names around the border. */
int OperaCakeRadar::radius() const {
    const auto r = screen_rect();
    return std::min<int>(r.width(), r.height() - UI_POS_HEIGHT(2)) / 2 - 12;
}

int OperaCakeRadar::centre_level() const {
    return full_scale_ ? RSSI::raw_min : lowest_;
}

int OperaCakeRadar::border_level() const {
    return full_scale_ ? RSSI::raw_max : std::max(highest_, lowest_ + min_span);
}

/* False if the level is within the measured ones. */
bool OperaCakeRadar::widen_scale(const ChannelStatistics& level) {
    if (level.rssi_max == 0 || (level.rssi_min >= lowest_ && level.rssi_max <= highest_))
        return false;
    lowest_ = std::min<int>(lowest_, level.rssi_min);
    highest_ = std::max<int>(highest_, level.rssi_max);
    return true;
}

int OperaCakeRadar::length(int rssi) const {
    return clip((rssi - centre_level()) * radius() / (border_level() - centre_level()), 0, radius());
}

/* The line of the average is always there, also when all the values are equal. */
OperaCakeRadar::Lobe OperaCakeRadar::lobe(uint8_t port) const {
    if (!measured(port) || manager_.bearing(port) == no_antenna)
        return {};

    const auto& level = levels_[port];
    const int avg = std::max(1, std::min(length(level.rssi_avg), radius() - 1));
    return {std::min(length(level.rssi_min), avg), avg, std::max(length(level.rssi_max), avg + 1)};
}

uint8_t OperaCakeRadar::strongest() const {
    uint8_t best = no_port;
    for (uint8_t port = 0; port < port_count; port++) {
        if (measured(port) && (best == no_port || levels_[port].max_db > levels_[best].max_db))
            best = port;
    }
    return best;
}

void OperaCakeRadar::set_level(uint8_t port, const ChannelStatistics& level) {
    if (port >= port_count)
        return;

    levels_[port] = level;
    changed_ |= 1 << port;
    if (widen_scale(level) && !full_scale_) {
        scale_changed_ = true;
        changed_ = 0xFF;  // each lobe gets another length
    }

    const uint8_t previous = strongest_;
    strongest_ = strongest();
    if (strongest_ != previous) {  // both change their colour
        if (previous != no_port)
            changed_ |= 1 << previous;
        changed_ |= 1 << strongest_;
    }

    set_dirty();
}

void OperaCakeRadar::clear_levels() {
    levels_.fill({});
    lowest_ = 255;
    highest_ = 0;
    strongest_ = no_port;
    start_over();
}

/* Also forgets the levels measured before the ones on the screen. */
void OperaCakeRadar::set_full_scale(bool full) {
    full_scale_ = full;
    lowest_ = 255;
    highest_ = 0;
    for (uint8_t port = 0; port < port_count; port++) {
        if (measured(port))
            widen_scale(levels_[port]);
    }
    scale_changed_ = true;
    changed_ = 0xFF;
    set_dirty();
}

void OperaCakeRadar::start_over() {
    blank_ = true;
    set_dirty();
}

Color OperaCakeRadar::part_color(Part part) {
    const auto theme = Theme::getInstance();
    switch (part) {
        case Part::Low:
            return theme->fg_blue->foreground;
        case Part::High:
            return theme->fg_red->foreground;
        case Part::Average:
            return Color::white();
        default:
            return theme->bg_darkest->background;
    }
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

/* The other antennas that point nearly the same way, one bit for each port. */
uint8_t OperaCakeRadar::overlapping(uint8_t port) const {
    uint8_t others = 0;
    for (uint8_t other = 0; other < port_count; other++) {
        if (other == port || manager_.bearing(other) == no_antenna)
            continue;
        const int apart = std::abs(manager_.bearing(other) - manager_.bearing(port));
        if (std::min(apart, 360 - apart) <= 2 * half_width)
            others |= 1 << other;
    }
    return others;
}

void OperaCakeRadar::draw_rings(int bearing, int half_angle) {
    const auto origin = centre();
    const auto color = Theme::getInstance()->fg_medium->foreground;
    for (int ring = 1; ring <= rings; ring++) {
        for (int angle = bearing - half_angle; angle < bearing + half_angle; angle++)
            display.draw_pixel(origin + fast_polar_to_point(angle, radius() * ring / rings), color);
    }
}

/* The RSSI at each ring and at the centre, in the corners the circle leaves free. */
void OperaCakeRadar::draw_scale(Painter& painter) {
    const auto r = screen_rect();
    const bool known = full_scale_ || lowest_ <= highest_;
    const auto draw = [&](bool right, int line, const std::string& name, int ring) {
        const int rssi = centre_level() + (border_level() - centre_level()) * ring / rings;
        const auto text = name + (known ? to_string_dec_int(rssi, 3) : " --");
        const auto& font = font::fixed_5x8;
        const int x = right ? r.right() - static_cast<int>(text.size()) * font.char_width() : r.left();
        painter.draw_string(
            {x, r.top() + line * font.line_height()},
            font, Theme::getInstance()->fg_light->foreground, Theme::getInstance()->bg_darkest->background, text);
    };
    draw(false, 0, "border ", 3);
    draw(false, 1, "ring ", 2);
    draw(true, 0, "centre ", 0);
    draw(true, 1, "ring ", 1);
}

void OperaCakeRadar::draw_antenna(Painter& painter, uint8_t port) {
    const auto background = Theme::getInstance()->bg_darkest->background;
    const auto r = screen_rect();
    const int bearing = manager_.bearing(port);
    const auto color = port == strongest_ ? Theme::getInstance()->fg_green->foreground : Theme::getInstance()->fg_cyan->foreground;
    const char* const name = operacake_port_name(port) + 1;  // without the leading P

    /* The RSSI (lowest, average, highest) and the channel level, side A on the left. */
    std::string text;
    if (bearing != no_antenna) {
        const auto& level = levels_[port];
        text = std::string{name} + " ";
        if (measured(port))
            text += to_string_dec_int(level.rssi_min, 3) + "/" + to_string_dec_int(level.rssi_avg, 3) + "/" +
                    to_string_dec_int(level.rssi_max, 3) + " " + to_string_dec_int(level.max_db, 4) + "dB";
        else
            text += " --/ --/ --";
    }
    text.resize(23, ' ');
    painter.draw_string(
        {r.left() + (port / 4) * (r.width() / 2), r.bottom() - UI_POS_HEIGHT(2) + (port % 4) * 8},
        font::fixed_5x8, color, background, text);

    if (bearing == no_antenna)
        return;

    /* Only the parts that differ from what is on the screen, unless another lobe is
     * in the way. */
    const Lobe now = lobe(port);
    const Lobe before = drawn_[port];
    const uint8_t others = overlapping(port);
    const bool whole = others != 0 || (redraw_ & (1 << port));
    const int end = std::max(now.max, before.max);
    Part part = Part::Same;
    int start = 0;
    for (int distance = 0; distance <= end; distance++) {
        Part next = Part::Same;
        if (distance < end) {
            const Part wanted = now.part(distance);
            if (wanted != before.part(distance) || (whole && wanted != Part::None))
                next = wanted;
        }
        if (next == part)
            continue;

        if (part != Part::Same)
            draw_lobe(port, part_color(part), start, distance);
        part = next;
        start = distance;
    }
    drawn_[port] = now;
    if (now.max < before.max)  // left a hole in them
        redraw_ |= others;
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

        drawn_.fill({});
        scale_changed_ = true;
        changed_ = 0xFF;
        redraw_ = 0;
        blank_ = false;
    }

    if (scale_changed_) {
        draw_scale(painter);
        scale_changed_ = false;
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
                  &options_scale,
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

    options_scale.on_change = [this](size_t, OptionsField::value_t full) {
        full_scale_ = full != 0;
        radar.set_full_scale(full_scale_);
    };
    options_scale.set_by_value(full_scale_);
    radar.set_full_scale(full_scale_);

    baseband::run_image(portapack::spi_flash::image_tag_nfm_audio);
    receiver_model.set_modulation(ReceiverModel::Mode::NarrowbandFMAudio);
    receiver_model.set_nbfm_configuration(2);  // 16 kHz
    receiver_model.enable();

    radio_changed();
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

/* True after a change of frequency or gain: the levels from before it do not
 * compare with those after it. */
bool OperaCakeRadarView::radio_changed() {
    if (frequency_ == receiver_model.target_frequency() && lna_ == receiver_model.lna() &&
        vga_ == receiver_model.vga() && rf_amp_ == receiver_model.rf_amp())
        return false;

    frequency_ = receiver_model.target_frequency();
    lna_ = receiver_model.lna();
    vga_ = receiver_model.vga();
    rf_amp_ = receiver_model.rf_amp();
    return true;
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

    if (radio_changed()) {
        radar.clear_levels();
        baseband::restart_channel_stats();
        return;
    }

    /* The next one is measured while this one is drawn, by paint(). */
    const uint8_t port = port_;
    const bool measured = switched_ && manager_.bearing(port) != no_antenna;
    next_antenna();
    if (measured)
        radar.set_level(port, statistics);
}

}  // namespace ui
