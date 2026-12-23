#include "ui_gps_tx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::gps_tx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<GpsTxView>();
}

}  // namespace ui::external_app::gps_tx

extern "C" {

__attribute__((section(".external_app.app_gps_tx.application_information"), used)) application_information_t _application_information_gps_tx = {
    (uint8_t*)0x00000000,
    ui::external_app::gps_tx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "GPS L1 TX",
    {0x38, 0x00, 0x7C, 0x00, 0xEE, 0x00, 0x7C, 0x00,
     0x78, 0x00, 0xE0, 0x01, 0xC0, 0x03, 0xC0, 0x03,
     0x80, 0x07, 0x04, 0x0F, 0x08, 0x3E, 0x12, 0x77,
     0x14, 0x3E, 0x18, 0x1C, 0x02, 0x00, 0x1C, 0x00},
    ui::Color::orange().v,
    app_location_t::TX,
    -1,
    {'P', 'G', 'T', 'X'},
    0x00000000,
};
}
