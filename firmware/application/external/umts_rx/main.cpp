#include "ui_umts_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::umts_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<UmtsRxView>();
}

}  // namespace ui::external_app::umts_rx

extern "C" {

__attribute__((section(".external_app.app_umts_rx.application_information"), used)) application_information_t _application_information_umts_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::umts_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "3G UMTS Scan",
    {0x38, 0x1C, 0x44, 0x22, 0x91, 0x89, 0x25, 0xA4,
     0x49, 0x92, 0x21, 0x84, 0x03, 0xC0, 0x01, 0x80,
     0x03, 0xC0, 0x06, 0x60, 0x07, 0xE0, 0x0C, 0x30,
     0x0F, 0xF0, 0x18, 0x18, 0x1F, 0xF8, 0x30, 0x0C},
    ui::Color::yellow().v,
    app_location_t::RX,
    -1,
    {'P', 'U', 'M', 'T'},
    0x00000000,
};
}
