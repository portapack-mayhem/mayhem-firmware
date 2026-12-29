/*
 * Copyright (C) 2026 Mayhem firmware contributors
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

#include "ui.hpp"
#include "ui_m17.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::m17 {
void initialize_app(ui::NavigationView& nav) {
    nav.push<M17View>();
}
}  // namespace ui::external_app::m17

extern "C" {

__attribute__((section(".external_app.app_m17.application_information"), used))
application_information_t _application_information_m17 = {
    /*.memory_location = */ (uint8_t*)0x00000000,
    /*.externalAppEntry = */ ui::external_app::m17::initialize_app,
    /*.header_version = */ CURRENT_HEADER_VERSION,
    /*.app_version = */ VERSION_MD5,

    /*.app_name = */ "M17",
    // 16x16 stylized M17 "M" logo (LSB-first per byte for PortaPack)
    // clang-format off
    /*.bitmap_data = */ {
        0x80, 0x40,
        0xC0, 0x60,
        0xC0, 0x60,
        0xE0, 0x70,
        0xE0, 0x70,
        0xF0, 0x78,
        0xD8, 0x6C,
        0xD8, 0x6C,
        0xCC, 0x66,
        0xCC, 0x66,
        0xC6, 0x63,
        0xC3, 0x61,
        0xC2, 0x61,
        0xC0, 0x00,
        0xC0, 0x00,
        0x40, 0x00,
    },
    // clang-format on
    /*.icon_color = */ ui::Color::yellow().v,
    /*.menu_location = */ app_location_t::TRX,
    /*.desired_menu_position = */ -1,

    /*.m4_app_tag = portapack::spi_flash::image_tag_m17 */ {'P', 'M', '1', '7'},
    /*.m4_app_offset = */ 0x00000000,
};
}
