#include "ui_tv_tx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::tv_tx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<TvTxView>();
}

}  // namespace ui::external_app::tv_tx

extern "C" {

__attribute__((section(".external_app.app_tv_tx.application_information"), used)) application_information_t _application_information_tv_tx = {
    (uint8_t*)0x00000000,
    ui::external_app::tv_tx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "TV TX",
    {0x10, 0x08, 0x20, 0x04, 0x40, 0x02, 0x80, 0x01,
     0xFE, 0x7F, 0x01, 0x80, 0xFD, 0xAF, 0x05, 0x88,
     0xF5, 0xAB, 0x15, 0x8A, 0xF5, 0xAB, 0x05, 0x88,
     0xFD, 0x8F, 0x01, 0x80, 0xFE, 0x7F, 0x18, 0x18},
    ui::Color::orange().v,
    app_location_t::TX,
    -1,
    {'P', 'T', 'V', 'X'},
    0x00000000,
};
}
