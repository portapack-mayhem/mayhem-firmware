/*
 * Copyright (C) 2026 zxkmm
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

/*
 * UI translation from language packs on the SD card (.ppl files in /I18N, built by
 * firmware/tools/i18n/build_lang_pack.py).
 *
 * Nothing is kept in flash or RAM per language. Translations are looked up by
 * the English text, so widgets translate their static text themselves and
 * app code needs no markers. Characters outside Latin-1 are 2-byte codes
 * (lead 0x80-0x9F, which the fonts don't draw, then trail 0x20-0xFF) that
 * draw as one glyph two cells wide. Byte count == cell count, so existing
 * width math keeps working.
 *
 * Text without a translation is rejected by an in-RAM filter, so live values
 * (frequencies, counters, file names) almost never cause SD reads. With no
 * pack loaded (English) every call here returns immediately.
 */

#ifndef __I18N_H__
#define __I18N_H__

#include <cstdint>
#include <string>
#include <string_view>

#include "file_path.hpp"
#include "ui.hpp"

namespace i18n {

constexpr uint8_t lead_first = 0x80;
constexpr uint8_t lead_last = 0x9F;
constexpr uint8_t trail_first = 0x20;

bool active();

inline bool is_lead(char c) {
    return static_cast<uint8_t>(c) >= lead_first && static_cast<uint8_t>(c) <= lead_last;
}

/* Replaces English text with its translation when the loaded pack has one. */
void translate(std::string& text);
/* Like translate(), for callers that only hold a view; false (and no
 * allocation) when there is no translation. */
bool lookup(std::string_view text, std::string& translated);
std::string tr(std::string_view english);

/* Pixels of a 2-byte glyph sized for a font with cell width 8 (16x16) or 5 (10x8),
 * or nullptr. Points at a static buffer, valid until the next call. */
const uint8_t* glyph_pixels(uint8_t lead, uint8_t trail, ui::Dim font_char_width);

/* Hooks the SD card mount signal and loads the saved pack once the card is up. */
void init();

/* File name of the selected pack in /I18N, empty for English. */
const std::string& selected_pack();
/* Selects, persists and loads a pack; empty name selects English. */
bool select_pack(const std::string& file_name);
/* Display name from a pack header, empty if the file isn't a valid pack. */
std::string pack_display_name(const std::filesystem::path& path);

}  // namespace i18n

#endif /*__I18N_H__*/
