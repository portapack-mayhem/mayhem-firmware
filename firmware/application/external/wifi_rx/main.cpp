#include "ui_wifi_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::wifi_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<WifiRxView>();
}

}  // namespace ui::external_app::wifi_rx

extern "C" {

__attribute__((section(".external_app.app_wifi_rx.application_information"), used)) application_information_t _application_information_wifi_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::wifi_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "Wi-Fi Scanner",
    {0x00, 0x00, 0x07, 0xE0, 0x1F, 0xF8, 0x38, 0x1C,
     0x60, 0x06, 0x03, 0xC0, 0x0F, 0xF0, 0x1C, 0x38,
     0x00, 0x00, 0x03, 0xC0, 0x06, 0x60, 0x00, 0x00,
     0x01, 0x80, 0x01, 0x80, 0x00, 0x00, 0x00, 0x00},
    ui::Color::yellow().v,
    app_location_t::RX,
    -1,
    {'P', 'W', 'I', 'F'},
    0x00000000,
};
}
