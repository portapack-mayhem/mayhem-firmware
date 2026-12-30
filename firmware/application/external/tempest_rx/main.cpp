#include "ui_tempest_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::tempest_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<TempestRxView>();
}

}  // namespace ui::external_app::tempest_rx

extern "C" {

__attribute__((section(".external_app.app_tempest_rx.application_information"), used)) application_information_t _application_information_tempest_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::tempest_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "TEMPEST RX",
    {0xF0, 0x0F, 0x0C, 0x30, 0xE0, 0x07, 0xFE, 0x7F,
     0x01, 0x80, 0x99, 0x99, 0x99, 0x99, 0x01, 0x80,
     0x79, 0x9E, 0x01, 0x80, 0xF9, 0x9F, 0x01, 0x80,
     0xFE, 0x7F, 0xC0, 0x03, 0xC0, 0x03, 0xF8, 0x1F},
    ui::Color::orange().v,
    app_location_t::RX,
    -1,
    {'P', 'T', 'M', 'P'},
    0x00000000,
};
}
