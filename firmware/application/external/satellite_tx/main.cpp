/*
 * Satellite TX - satellite modulation lab tool.
 *
 * Copyright (C) 2026 radon
 *
 * This file is part of PortaPack.
 * GPL-3.0-or-later
 */

#include "ui.hpp"
#include "ui_satellite_tx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::satellite_tx {
void initialize_app(ui::NavigationView& nav) {
    nav.push<SatelliteTxView>();
}
}  // namespace ui::external_app::satellite_tx

extern "C" {

__attribute__((section(".external_app.app_satellite_tx.application_information"), used)) application_information_t _application_information_satellite_tx = {
    /*.memory_location = */ (uint8_t*)0x00000000,
    /*.externalAppEntry = */ ui::external_app::satellite_tx::initialize_app,
    /*.header_version = */ CURRENT_HEADER_VERSION,
    /*.app_version = */ VERSION_MD5,

    /*.app_name = */ "Satellite TX",
    /*.bitmap_data = */
    {
        0x00, 0x00, 0x7E, 0x7E, 0x81, 0x81, 0x81, 0x81, 0x7E, 0x7E, 0x3C, 0x3C,
        0x18, 0x18, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x3C, 0x3C, 0x7E, 0x7E,
        0x81, 0x81, 0x81, 0x81, 0x7E, 0x7E, 0x00, 0x00},
    /*.icon_color = */ ui::Color::orange().v,
    /*.menu_location = */ app_location_t::TX,
    /*.desired_menu_position = */ -1,

    /*.m4_app_tag = portapack::spi_flash::image_tag_satellite_tx */ {'P', 'S', 'A', 'T'},
    /*.m4_app_offset = */ 0x00000000,  // will be filled at compile time
};
}
