/*
 * Copyright (C) 2026 HTotoo
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#include "ui_antplus_rx.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::antplus_rx {

void initialize_app(ui::NavigationView& nav) {
    nav.push<AntPlusRxView>();
}

}  // namespace ui::external_app::antplus_rx

extern "C" {

__attribute__((section(".external_app.app_antplus_rx.application_information"), used)) application_information_t _application_information_antplus_rx = {
    (uint8_t*)0x00000000,
    ui::external_app::antplus_rx::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "ANT+ RX",
    {0x00, 0x00, 0x3C, 0x3C, 0x7E, 0x7E, 0xFF, 0xFF,
     0xFF, 0xFF, 0xEF, 0xFF, 0xC7, 0xFB, 0x23, 0xE2,
     0xFE, 0x79, 0xFC, 0x3F, 0xF8, 0x1F, 0xF0, 0x0F,
     0xE0, 0x07, 0xC0, 0x03, 0x80, 0x01, 0x00, 0x00},
    ui::Color::yellow().v,
    app_location_t::RX,
    -1,
    {'P', 'A', 'N', 'T'},
    0x00000000,
};
}
