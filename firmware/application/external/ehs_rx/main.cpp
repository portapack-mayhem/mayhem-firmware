#include "ui_ehs_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::ehs_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<EhsRxView>();
}

}  // namespace ui::external_app::ehs_rx

extern "C" {

__attribute__((section(".external_app.app_ehs_rx.application_information"), used)) application_information_t _application_information_ehs_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::ehs_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "ModeS EHS",
    {0x80, 0x01, 0xC0, 0x03, 0xC0, 0x03, 0xC0, 0x03,
     0xE0, 0x07, 0xF0, 0x0F, 0xFC, 0x3F, 0xFE, 0x7F,
     0xFF, 0xFF, 0xC7, 0xE3, 0xC0, 0x03, 0xC0, 0x03,
     0xE0, 0x07, 0xF8, 0x1F, 0xBC, 0x3D, 0x80, 0x01},
    ui::Color::yellow().v,
    app_location_t::RX,
    -1,
    {'P', 'A', 'D', 'R'},
    0x00000000,
};
}
