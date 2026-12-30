/*
 * Calendar: an SD-backed calendar for PortaPack Mayhem.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "ui.hpp"
#include "ui_calendar.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::calendar {
void initialize_app(ui::NavigationView& nav) {
    nav.push<CalendarView>();
}
}  // namespace ui::external_app::calendar

extern "C" {
__attribute__((section(".external_app.app_calendar.application_information"), used))
application_information_t _application_information_calendar = {
    (uint8_t*)0x00000000,
    ui::external_app::calendar::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "Calendar",
    {0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0xF8, 0x1F, 0x88, 0x11, 0x88, 0x11, 0xF8, 0x1F, 0x80, 0x01,
     0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0xF8, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    ui::Color::cyan().v,
    app_location_t::UTILITIES,
    -1,
    {0, 0, 0, 0},
    0x00000000,
};
}
