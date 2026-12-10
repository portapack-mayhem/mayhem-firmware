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

#include "i18n.hpp"

#include <cstring>

#include "app_settings.hpp"
#include "file.hpp"
#include "sd_card.hpp"

using namespace std::literals;

namespace i18n {

namespace {

/* Mirrors the header written by build_lang_pack.py. */
struct Header {
    char magic[6];
    uint16_t version;
    uint32_t string_count;
    uint32_t index_offset;
    uint32_t strings_offset;
    uint32_t glyph_count;
    uint32_t big_offset;
    uint32_t small_offset;
    uint8_t big_w, big_h, small_w, small_h;
    uint32_t filter_offset;
    char name[24];
};
static_assert(sizeof(Header) == 64);

constexpr uint16_t pack_version = 2;
constexpr size_t filter_size = 1024;
constexpr uint32_t filter_mask = filter_size * 8 - 1;
constexpr uint32_t index_entry_size = 8;
constexpr uint32_t entries_per_block = 512 / index_entry_size;
constexpr uint32_t trail_count = 256 - trail_first;
constexpr size_t big_glyph_size = 16 * 16 / 8;
constexpr size_t small_glyph_size = (10 * 8 + 7) / 8;

/* ~1.8 KB of heap while a pack is loaded, none otherwise. Index sectors and
 * glyphs are read on demand; the FIL sector buffer is the only cache. The
 * filter answers "no translation" for almost all live text without I/O. */
struct Pack {
    File file{};
    Header header{};
    uint8_t filter[filter_size];
    uint32_t block_count{0};
    uint32_t* block_first_hash{nullptr};

    ~Pack() { delete[] block_first_hash; }
};

Pack* pack = nullptr;
std::string selected{};
SignalToken sd_card_token{0};
uint8_t glyph_buffer[big_glyph_size];

uint32_t fnv1a(std::string_view s) {
    uint32_t h = 0x811C9DC5;
    for (const auto c : s) {
        h ^= static_cast<uint8_t>(c);
        h *= 0x01000193;
    }
    return h;
}

void unload() {
    delete pack;
    pack = nullptr;
}

bool read_at(uint32_t offset, void* data, size_t size) {
    if (!pack->file.seek(offset))
        return false;
    const auto result = pack->file.read(data, size);
    return result && *result == size;
}

/* Any read error (card pulled, USB mass storage) drops back to English. */
bool read_or_unload(uint32_t offset, void* data, size_t size) {
    if (read_at(offset, data, size))
        return true;
    unload();
    return false;
}

bool open_header(File& file, Header& header, const std::filesystem::path& path) {
    if (file.open(path))
        return false;
    const auto result = file.read(&header, sizeof(header));
    return result && *result == sizeof(header) &&
           memcmp(header.magic, "PPI18N", 6) == 0 &&
           header.version == pack_version &&
           header.big_w == 16 && header.big_h == 16 &&
           header.small_w == 10 && header.small_h == 8;
}

bool load(const std::string& file_name) {
    unload();
    if (file_name.empty() || sd_card::status() != sd_card::Status::Mounted)
        return false;

    auto p = new Pack{};
    if (!open_header(p->file, p->header, i18n_dir / file_name) || p->header.string_count == 0) {
        delete p;
        return false;
    }

    p->block_count = (p->header.string_count + entries_per_block - 1) / entries_per_block;
    p->block_first_hash = new uint32_t[p->block_count];
    pack = p;
    if (!read_or_unload(p->header.filter_offset, p->filter, filter_size))
        return false;
    for (uint32_t b = 0; b < p->block_count; b++) {
        if (!read_or_unload(p->header.index_offset + b * entries_per_block * index_entry_size,
                            &p->block_first_hash[b], sizeof(uint32_t)))
            return false;
    }
    return true;
}

void load_selected_setting() {
    SettingBindings bindings{{"pack"sv, &selected}};
    load_settings("i18n"sv, bindings);
}

/* Pack strings are plain English with 2+ letters (build_lang_pack.py enforces
 * it). Numbers and text that is already translated are rejected here. */
bool is_candidate(std::string_view text) {
    if (text.size() > 255)
        return false;
    int letters = 0;
    for (const auto c : text) {
        if (static_cast<uint8_t>(c) >= 0x80)
            return false;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
            letters++;
    }
    return letters >= 2;
}

bool in_filter(uint32_t hash) {
    const uint32_t a = hash & filter_mask, b = (hash >> 13) & filter_mask;
    return (pack->filter[a >> 3] & (1 << (a & 7))) && (pack->filter[b >> 3] & (1 << (b & 7)));
}

}  // namespace

bool active() {
    return pack != nullptr;
}

bool lookup(std::string_view text, std::string& translated) {
    if (!pack || !is_candidate(text))
        return false;

    const auto hash = fnv1a(text);
    if (!in_filter(hash))
        return false;

    /* Last block whose first hash <= hash. */
    uint32_t lo = 0, hi = pack->block_count;
    while (lo < hi) {
        const auto mid = (lo + hi) / 2;
        if (pack->block_first_hash[mid] <= hash)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0)
        return false;
    const auto block = lo - 1;

    /* Binary search inside the block; it is one sector, so FatFs reads it once. */
    const auto first = block * entries_per_block;
    uint32_t count = pack->header.string_count - first;
    if (count > entries_per_block)
        count = entries_per_block;
    lo = 0;
    hi = count;
    while (lo < hi) {
        const auto mid = (lo + hi) / 2;
        uint32_t entry[2];
        if (!read_or_unload(pack->header.index_offset + (first + mid) * index_entry_size, entry, sizeof(entry)))
            return false;
        if (entry[0] == hash) {
            const auto offset = pack->header.strings_offset + entry[1];
            uint8_t length;
            if (!read_or_unload(offset, &length, 1))
                return false;
            translated.assign(length, '\0');
            return read_or_unload(offset + 1, translated.data(), length);
        }
        if (entry[0] < hash)
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

void translate(std::string& text) {
    std::string translated;
    if (lookup(text, translated))
        text = std::move(translated);
}

std::string tr(std::string_view english) {
    std::string text{english};
    translate(text);
    return text;
}

const uint8_t* glyph_pixels(uint8_t lead, uint8_t trail, ui::Dim font_char_width) {
    if (!pack || lead < lead_first || lead > lead_last || trail < trail_first)
        return nullptr;

    const uint32_t index = (lead - lead_first) * trail_count + (trail - trail_first);
    if (index >= pack->header.glyph_count)
        return nullptr;

    if (font_char_width == 8) {
        if (!read_or_unload(pack->header.big_offset + index * big_glyph_size, glyph_buffer, big_glyph_size))
            return nullptr;
    } else if (font_char_width == 5) {
        if (!read_or_unload(pack->header.small_offset + index * small_glyph_size, glyph_buffer, small_glyph_size))
            return nullptr;
    } else {
        return nullptr;
    }
    return glyph_buffer;
}

void init() {
    if (sd_card_token)
        return;
    /* Subscribed before any view, so packs are loaded before menus reload on mount. */
    sd_card_token = sd_card::status_signal += [](const sd_card::Status status) {
        if (status == sd_card::Status::Mounted) {
            load_selected_setting();
            load(selected);
        } else {
            unload();
        }
    };

    if (sd_card::status() == sd_card::Status::Mounted) {
        load_selected_setting();
        load(selected);
    }
}

const std::string& selected_pack() {
    return selected;
}

bool select_pack(const std::string& file_name) {
    selected = file_name;
    SettingBindings bindings{{"pack"sv, &selected}};
    save_settings("i18n"sv, bindings);
    const bool loaded = load(file_name);  // an empty name unloads
    return file_name.empty() || loaded;
}

std::string pack_display_name(const std::filesystem::path& path) {
    File file{};
    Header header{};
    if (!open_header(file, header, path))
        return {};
    header.name[sizeof(header.name) - 1] = '\0';
    return header.name;
}

}  // namespace i18n
