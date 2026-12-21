#include "ui_antplus_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::antplus_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<AntPlusRxView>();
}

}

extern "C" {

__attribute__((section(".external_app.app_antplus_rx.application_information"), used)) application_information_t _application_information_antplus_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::antplus_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "ANT+ RX",
    {0x00, 0x00, 0x00, 0x00, 0x1C, 0x38, 0x3E, 0x7C,
     0x7F, 0xFE, 0x7F, 0xFE, 0x7F, 0xFE, 0x3F, 0xFC,
     0x1F, 0xF8, 0x0F, 0xF0, 0x07, 0xE0, 0x03, 0xC0,
     0x01, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    ui::Color::red().v,
    app_location_t::RX,
    -1,
    {'P', 'A', 'N', 'T'},
    0x00000000,
};
}
