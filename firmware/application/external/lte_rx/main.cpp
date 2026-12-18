#include "ui_lte_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::lte_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<LteRxView>();
}

}  // namespace ui::external_app::lte_rx

extern "C" {

__attribute__((section(".external_app.app_lte_rx.application_information"), used)) application_information_t _application_information_lte_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::lte_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "LTE Scan",
    {0x10, 0x08, 0x24, 0x24, 0x49, 0x92, 0x53, 0xCA,
     0x49, 0x92, 0x21, 0x84, 0x03, 0xC0, 0x01, 0x80,
     0x03, 0xC0, 0x06, 0x60, 0x07, 0xE0, 0x0C, 0x30,
     0x0F, 0xF0, 0x18, 0x18, 0x1F, 0xF8, 0x30, 0x0C},
    ui::Color::yellow().v,
    app_location_t::RX,
    -1,
    {'P', 'L', 'T', 'E'},
    0x00000000,
};
}
