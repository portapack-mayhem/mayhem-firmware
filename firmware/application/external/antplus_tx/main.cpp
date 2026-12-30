#include "ui_antplus_tx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::antplus_tx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<AntPlusTxView>();
}

}  // namespace ui::external_app::antplus_tx

extern "C" {

__attribute__((section(".external_app.app_antplus_tx.application_information"), used)) application_information_t _application_information_antplus_tx = {
    (uint8_t*)0x00000000,
    ui::external_app::antplus_tx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "ANT+ TX",
    {0x00, 0x00, 0x3C, 0x3C, 0x7E, 0x7E, 0xFF, 0xFF,
     0xFF, 0xFF, 0xEF, 0xFF, 0xC7, 0xFB, 0x23, 0xE2,
     0xFE, 0x79, 0xFC, 0x3F, 0xF8, 0x1F, 0xF0, 0x0F,
     0xE0, 0x07, 0xC0, 0x03, 0x80, 0x01, 0x00, 0x00},
    ui::Color::yellow().v,
    app_location_t::TX,
    -1,
    {'P', 'A', 'N', 'X'},
    0x00000000,
};
}
