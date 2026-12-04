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

#include "ui_dab_slide.hpp"
#include "tjpgd.hpp"

#include "portapack.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstring>

namespace ui::external_app::dab_rx {

namespace {

/* DAB/<SId>.<extension>, built on use (an external app's static constructors
 * do not run). Audio SIds are 16-bit. */
std::filesystem::path station_file(uint32_t sid, const char16_t* extension) {
    char16_t name[] = u"DAB/0000.JPG";
    for (int i = 0; i < 4; i++) {
        const uint32_t nibble = (sid >> (12 - 4 * i)) & 0xFu;
        name[4 + i] = static_cast<char16_t>(nibble < 10 ? u'0' + nibble : u'A' + nibble - 10);
    }
    for (int i = 0; i < 3; i++)
        name[9 + i] = extension[i];
    return std::filesystem::path{name};
}

constexpr const char* kSkippedJpeg = "skipped: unsupported JPEG";

/* The largest pool a baseline JPEG needs here: input buffer, four quantiser
 * tables, four maximal Huffman tables and a 4:2:0 MCU, 3,992 bytes. The slides
 * on air took 1,972 to 3,480. */
constexpr size_t kPoolBytes = 4096;

struct Decode {
    File file{};
    Point origin{};
};

size_t jpeg_input(tjpgd::JDEC* jd, uint8_t* buffer, size_t length) {
    auto& decode = *static_cast<Decode*>(jd->device);
    if (buffer == nullptr)
        return decode.file.seek(decode.file.tell() + length).is_ok() ? length : 0;
    const auto read = decode.file.read(buffer, length);
    return read.is_ok() ? static_cast<size_t>(read.value()) : 0;
}

/* One MCU, RGB565 as the LCD takes it. */
int jpeg_output(tjpgd::JDEC* jd, void* bitmap, tjpgd::JRECT* rect) {
    const auto& decode = *static_cast<const Decode*>(jd->device);
    const Rect area{decode.origin.x() + rect->left, decode.origin.y() + rect->top,
                    rect->right - rect->left + 1, rect->bottom - rect->top + 1};
    portapack::display.draw_pixels(area, static_cast<const Color*>(bitmap),
                                   static_cast<size_t>(area.width() * area.height()));
    return 1;
}

/* On the heap only while in use: a File is 0.5 KB and the pool 4 KB. */
struct Jpeg {
    tjpgd::JDEC jd{};
    Decode decode{};
    uint8_t pool[kPoolBytes]{};

    /* The headers only: refuses what TJpgDec cannot decode (progressive,
     * other subsampling, broken markers) before a pixel is drawn. */
    tjpgd::JRESULT prepare(const std::filesystem::path& path) {
        if (decode.file.open(path).is_valid())
            return tjpgd::JDR_INP;
        return tjpgd::jd_prepare(&jd, jpeg_input, pool, sizeof(pool), &decode);
    }
};

bool hash_file(const std::filesystem::path& path, uint32_t& hash) {
    File file;
    if (file.open(path).is_valid())
        return false;
    uint8_t chunk[128];
    hash = 2166136261u;
    while (true) {
        const auto read = file.read(chunk, sizeof(chunk));
        if (!read.is_ok())
            return false;
        const size_t n = static_cast<size_t>(read.value());
        for (size_t i = 0; i < n; i++)
            hash = (hash ^ chunk[i]) * 16777619u;
        if (n < sizeof(chunk))
            return true;
    }
}

}  // namespace

/* ---- SlideFileStore ---- */

void SlideFileStore::abandon() {
    if (!open_)
        return;
    file_.close();
    open_ = false;
    delete_file(station_file(sid_, u"TMP"));
}

void SlideFileStore::set_station(uint32_t sid) {
    abandon();
    sid_ = sid;
    shown_known_ = false;
    refused_[0] = refused_[1] = 0;
}

bool SlideFileStore::refused(uint32_t hash) const {
    return hash == refused_[0] || hash == refused_[1];
}

bool SlideFileStore::begin_object() {
    abandon();
    if (sid_ == 0)
        return false;
    ensure_directory(std::filesystem::path{u"DAB"});
    if (file_.create(station_file(sid_, u"TMP")).is_valid())
        return false;
    open_ = true;
    return true;
}

bool SlideFileStore::write(uint32_t offset, const uint8_t* data, size_t length) {
    if (!open_ || !file_.seek(offset).is_ok())
        return false;
    /* Less than a sector at a time, so FatFs copies through its own buffer.
     * Given a whole sector it hands this pointer to the SD card's DMA, which
     * needs word alignment; a segment's payload sits at an odd offset in its
     * data group, and every 512-byte segment landed a byte early. */
    constexpr size_t kChunk = 256;
    while (length > 0) {
        const size_t n = (length < kChunk) ? length : kChunk;
        if (!file_.write(data, n).is_ok())
            return false;
        data += n;
        length -= n;
    }
    return true;
}

dab::SlideOutcome SlideFileStore::end_object(bool jpeg) {
    if (!open_)
        return dab::SlideOutcome::None;
    file_.close();
    open_ = false;
    const auto temp = station_file(sid_, u"TMP");
    const auto slide = station_file(sid_, u"JPG");

    uint32_t hash = 0;
    if (!hash_file(temp, hash)) {
        delete_file(temp);
        return dab::SlideOutcome::None;
    }
    if (!shown_known_) {
        shown_known_ = true;
        shown_exists_ = hash_file(slide, shown_hash_);
    }
    if ((shown_exists_ && hash == shown_hash_) || refused(hash)) {
        delete_file(temp);
        return dab::SlideOutcome::Unchanged;
    }

    auto outcome = dab::SlideOutcome::Unsupported;
    if (jpeg) {
        auto* const decoder = new Jpeg{};
        outcome = (decoder->prepare(temp) == tjpgd::JDR_OK) ? dab::SlideOutcome::Saved : dab::SlideOutcome::Undecodable;
        delete decoder;
    }
    if (outcome != dab::SlideOutcome::Saved) {
        refused_[1] = refused_[0];
        refused_[0] = hash;
        delete_file(temp);
        return outcome;
    }

    delete_file(slide);
    rename_file(temp, slide);
    shown_hash_ = hash;
    shown_exists_ = true;
    return outcome;
}

/* ---- SlideView ---- */

void SlideView::set_station(uint32_t sid) {
    sid_ = sid;
    has_slide_ = sid != 0 && std::filesystem::file_exists(station_file(sid, u"JPG"));
    skipped_ = nullptr;
    set_dirty();
}

/* Repeats and slides already refused come back as Unchanged: no redraw. */
void SlideView::on_slide(dab::SlideOutcome outcome) {
    switch (outcome) {
        case dab::SlideOutcome::Saved:
            has_slide_ = true;
            skipped_ = nullptr;
            break;
        case dab::SlideOutcome::Undecodable:
            skipped_ = kSkippedJpeg;
            break;
        case dab::SlideOutcome::Unsupported:
            skipped_ = "skipped: unsupported image";
            break;
        default:
            return;
    }
    set_dirty();
}

bool SlideView::draw_slide(Rect area, Coord& bottom) {
    auto* const jpeg = new Jpeg{};
    bool drawn = false;
    if (jpeg->prepare(station_file(sid_, u"JPG")) == tjpgd::JDR_OK) {
        /* The largest of 1, 1/2, 1/4, 1/8 that fits: 320x240 slides at half. */
        uint8_t scale = 0;
        while (scale < 3 && ((jpeg->jd.width >> scale) > area.width() || (jpeg->jd.height >> scale) > area.height()))
            ++scale;
        const int width = jpeg->jd.width >> scale;
        const int height = jpeg->jd.height >> scale;
        if (width <= area.width() && height <= area.height()) {
            jpeg->decode.origin = {area.left() + (area.width() - width) / 2, area.top() + (area.height() - height) / 2};
            bottom = jpeg->decode.origin.y() + height;
            drawn = tjpgd::jd_decomp(&jpeg->jd, jpeg_output, scale) == tjpgd::JDR_OK;
        }
    }
    delete jpeg;
    return drawn;
}

void SlideView::paint(Painter& painter) {
    const Rect area = screen_rect();
    painter.fill_rectangle(area, Theme::getInstance()->bg_darkest->background);

    /* The last good slide stays until a new one is whole and decodable; one
     * that is not leaves a note under it. */
    Coord note_y = area.top() + area.height() / 2 - 8;
    const char* note = nullptr;
    if (sid_ == 0) {
        return;
    } else if (!has_slide_) {
        note = skipped_ ? skipped_ : "waiting for a slide";
    } else {
        Coord bottom = note_y;
        if (!draw_slide(area, bottom)) {
            note = kSkippedJpeg;
        } else if (skipped_) {
            note = skipped_;
            note_y = std::min<Coord>(bottom + 8, area.bottom() - 16);
        }
    }
    if (note == nullptr)
        return;

    const int width = static_cast<int>(std::strlen(note)) * 8;
    painter.draw_string({area.left() + (area.width() - width) / 2, note_y},
                        *Theme::getInstance()->fg_light, note);
}

} /* namespace ui::external_app::dab_rx */
