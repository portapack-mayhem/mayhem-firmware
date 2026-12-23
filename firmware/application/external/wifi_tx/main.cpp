#include "ui_wifi_tx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::wifi_tx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<WifiTxView>();
}

}  // namespace ui::external_app::wifi_tx

extern "C" {

__attribute__((section(".external_app.app_wifi_tx.application_information"), used)) application_information_t _application_information_wifi_tx = {
    (uint8_t*)0x00000000,
    ui::external_app::wifi_tx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "Wi-Fi TX",
    {0x00, 0x00, 0xF0, 0x0F, 0xFC, 0x3F, 0x0E, 0x70,
     0x03, 0xC0, 0x00, 0x00, 0xE0, 0x07, 0xF0, 0x0F,
     0x18, 0x18, 0x00, 0x00, 0xC0, 0x03, 0xE0, 0x07,
     0x00, 0x00, 0x80, 0x01, 0x80, 0x01, 0x00, 0x00},
    ui::Color::yellow().v,
    app_location_t::TX,
    -1,
    {'P', 'W', 'F', 'T'},
    0x00000000,
};
}
