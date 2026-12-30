#include "ui_iridium_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::iridium_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<IridiumRxView>();
}

}  // namespace ui::external_app::iridium_rx

extern "C" {

__attribute__((section(".external_app.app_iridium_rx.application_information"), used)) application_information_t _application_information_iridium_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::iridium_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "Iridium IRA",
    {0x00, 0x00, 0x06, 0x00, 0x0F, 0x00, 0x07, 0x80,
     0x03, 0xC6, 0x11, 0xEE, 0x39, 0xFC, 0x7F, 0xF8,
     0x1F, 0xFC, 0x07, 0x9C, 0x03, 0x88, 0x07, 0xC0,
     0x0F, 0x60, 0x1C, 0x30, 0x38, 0x18, 0x00, 0x00},
    ui::Color::yellow().v,
    app_location_t::RX,
    -1,
    {'P', 'I', 'R', 'A'},
    0x00000000,
};
}
