// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_p25_monitor.hpp"
#include "external_app.hpp"
namespace ui::external_app::p25_monitor {
void initialize_app(ui::NavigationView& nav){nav.push<P25MonitorView>();}
}
extern "C" {
__attribute__((section(".external_app.app_p25_monitor.application_information"),used))
application_information_t _application_information_p25_monitor={
    (uint8_t*)0,ui::external_app::p25_monitor::initialize_app,CURRENT_HEADER_VERSION,VERSION_MD5,
    "P25 Phase I RX",
    {0,0,0x80,1,0x40,2,0x20,4,0x10,8,0x88,17,0x44,34,0x22,68,0x11,136,0x22,68,0x44,34,0x88,17,0x10,8,0x20,4,0x40,2,0x80,1},
    ui::Color::green().v,app_location_t::RX,-1,{'P','P','2','5'},0
};
}
