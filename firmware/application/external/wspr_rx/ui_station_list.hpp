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

/* Screen geometry of the WSPR RX view, its station list (the standard
 * RecentEntries header and table) and the LAST line. */
#ifndef __UI_STATION_LIST_H__
#define __UI_STATION_LIST_H__

#include "ui.hpp"
#include "ui_widget.hpp"
#include "ui_painter.hpp"
#include "ui_font_fixed_8x16.hpp"

#include "recent_entries.hpp"
#include "ui_station_table.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string_view>

namespace ui::external_app::wspr_rx {

using stations::StationTable;

/* Geometry below the radio and band rows, derived from the parent rect
 * NavigationView hands to the view (the screen, less its status strip). */
namespace wspr_layout {

constexpr Dim row_height = UI_POS_HEIGHT(1);

/* Fixed rows from the top: the buttons, the STATUS line, then the header of
 * the station list. */
constexpr Dim button_y = UI_POS_Y(2);
constexpr Dim button_height = row_height + UI_POS_DEFAULT_HEIGHT_SMALL;
constexpr Dim status_y = button_y + button_height;
constexpr Dim header_y = status_y + row_height;
constexpr Dim list_y = header_y + row_height;

/* RSSI above channel power: 4-px bars with a 1-px gap, as the other
 * receivers draw them. */
constexpr Dim meter_height = 4;
constexpr Dim meter_gap = 1;

struct Layout {
    Rect rssi;
    Rect channel;
    Rect button_restart;
    Rect button_clear_list;
    Rect status;    // receiver state
    Rect stations;  // header and table
    Rect empty;     // "No reports yet", on the table's first row
    Rect last;      // last accepted report, the bottom row
};

/* Child rects for a parent of the given size. The LAST line is the parent's
 * bottom row and everything else ends at or above it: the station list takes
 * what is left. A child that does not fit gets an empty rect, which the view
 * hides, since Text and the header would still draw into a rect without
 * height. */
inline Layout layout(const Dim width, const Dim height) {
    // Half a character between the two buttons and around them.
    constexpr Dim inset = UI_POS_WIDTH(1) / 2;
    // 74 px, the width the FT8 receiver gives the same pair of bars.
    constexpr Dim meter_width = UI_POS_WIDTH(9) + 2;
    const Dim half = width / 2;
    const Dim last_y = height - row_height;

    const auto fit = [width, last_y](const Rect r) -> Rect {
        const bool inside = r.left() >= 0 && r.top() >= 0 &&
                            r.right() <= width && r.bottom() <= last_y;
        return inside && !r.is_empty() ? r : Rect{};
    };

    Layout l{};
    const Dim meter_x = width - UI_POS_WIDTH(11) - inset;
    l.rssi = fit({meter_x, UI_POS_Y(0), meter_width, meter_height});
    l.channel = fit({meter_x, UI_POS_Y(0) + meter_height + meter_gap, meter_width, meter_height});

    l.button_restart = fit({inset, button_y, half - 2 * inset, button_height});
    l.button_clear_list = fit({half + inset, button_y, half - 2 * inset, button_height});
    l.status = fit({UI_POS_X(0), status_y, width, row_height});

    /* Only with room for the header and a row. */
    if (last_y >= list_y + row_height)
        l.stations = fit({UI_POS_X(0), header_y, width, last_y - header_y});
    l.empty = fit({UI_POS_X(0), list_y, width, row_height});

    l.last = last_y >= 0 ? Rect{UI_POS_X(0), last_y, width, row_height} : Rect{};
    return l;
}

}  // namespace wspr_layout

/* The LAST line: the most recent report the model accepted. Text::set always
 * dirties its widget, so the line is handed over only when it differs from
 * what the widget was last given. */
class LastReportLine {
   public:
    /* Capacity: "LAST " + callsign + " " + grid + " " + power + "dBm". */
    static constexpr size_t text_chars = 5 + stations::WSPR_CALL_MAX + 1 + 4 + 1 + 4 + 3;

    /* TextWidget is the widget that shows the line (ui::Text in the view). */
    template <typename TextWidget>
    void report(TextWidget& text, const char* callsign, const char* grid, const int8_t dbm) {
        std::snprintf(text_, sizeof(text_), "LAST %s %s %ddBm", callsign, grid, dbm);
        show_if_changed(text);
    }

    /* CLEAR LIST. */
    template <typename TextWidget>
    void clear(TextWidget& text) {
        text_[0] = '\0';
        show_if_changed(text);
    }

   private:
    char text_[text_chars + 1]{};
    char shown_[text_chars + 1]{};

    template <typename TextWidget>
    void show_if_changed(TextWidget& text) {
        if (std::strcmp(text_, shown_) != 0) {
            std::strcpy(shown_, text_);
            text.set(text_);
        }
    }
};

/* The standard header and table. The view's constructor turns the 0-width
 * column into "fill the remaining width". Left is taken here: the list spans
 * the whole width, so the framework's focus search would find nothing to the
 * left and fall back on the Back button, which leaves the app. */
class WsprStationList : public ui::RecentEntriesView<StationTable::Entries> {
   public:
    using Base = ui::RecentEntriesView<StationTable::Entries>;
    using Base::Base;

    std::function<void()> on_left{};

    /* Key events bubble from the table up to here when the table does not
     * use them. Up, Down, Select and the encoder stay the table's. */
    bool on_key(const ui::KeyEvent event) override {
        if (event == ui::KeyEvent::Left) {
            if (on_left)
                on_left();
            return true;
        }
        return Base::on_key(event);
    }
};

}  // namespace ui::external_app::wspr_rx

namespace ui {

// Keep the row aligned with RecentEntriesHeader, including the flexible
// callsign column. Paint the full selection background, then each cell.
template <>
inline void RecentEntriesTable<ui::external_app::wspr_rx::StationTable::Entries>::draw(
    const Entry& entry,
    const Rect& rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    char callsign[sizeof(entry.callsign) + 1];
    std::snprintf(callsign, sizeof(callsign), "%c%s", entry.marker(), entry.callsign);
    char count[6], power[5], snr[5];
    std::snprintf(count, sizeof(count), "%3u", static_cast<unsigned>(entry.n_reports));
    std::snprintf(power, sizeof(power), "%4d", static_cast<int>(entry.dbm));
    std::snprintf(snr, sizeof(snr), "%4d", static_cast<int>(entry.snr_db));
    const std::string_view cells[]{callsign, count, entry.grid, power, snr};

    painter.fill_rectangle(rect, style.background);
    auto pos = rect.location();
    for (size_t i = 0; i < columns.size(); ++i) {
        const auto width = columns.at(i).second;
        painter.draw_string(pos, style, cells[i].substr(0, width));
        pos += {UI_POS_WIDTH(width + 1), 0};
    }
}

}  // namespace ui

#endif /*__UI_STATION_LIST_H__*/
