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

#include "dab_pad.hpp"
#include "dab_si.hpp"
#include "dab/dab_common.hpp"
#include <cstring>

namespace ui::external_app::dab_rx::dab {

/* ---- Dynamic label ---- */

void DlsAssembler::reset() {
    text_[0] = '\0';
    new_text_ = false;
    current_toggle_ = -1;
    clear_segments();
}

void DlsAssembler::clear_segments() {
    for (size_t i = 0; i < kMaxDlsSegments; ++i) {
        segment_present_[i] = false;
        segment_length_[i] = 0;
    }
    last_segment_ = -1;
}

bool DlsAssembler::take_new_text() {
    const bool v = new_text_;
    new_text_ = false;
    return v;
}

bool DlsAssembler::push_segment(const uint8_t* data, size_t length) {
    if (data == nullptr || length < 2)
        return false;

    const uint8_t b0 = data[0];
    const uint8_t toggle = static_cast<uint8_t>((b0 >> 7) & 1);
    const bool first = ((b0 >> 6) & 1) != 0;
    const bool last = ((b0 >> 5) & 1) != 0;
    const bool command = ((b0 >> 4) & 1) != 0;

    if (command) {
        /* Command 1 is "clear display"; others are ignored. */
        const uint8_t code = static_cast<uint8_t>(b0 & 0x0F);
        if (code == 1) {
            reset();
            new_text_ = true;
            return true;
        }
        return false;
    }

    const size_t char_count = static_cast<size_t>(b0 & 0x0F) + 1;
    if (length < 2 + char_count)
        return false;

    const uint8_t segment_number = first ? 0 : static_cast<uint8_t>((data[1] >> 4) & 0x07);
    if (segment_number >= kMaxDlsSegments)
        return false;

    if (current_toggle_ != static_cast<int8_t>(toggle)) {
        clear_segments();
        current_toggle_ = static_cast<int8_t>(toggle);
    }

    if (first)
        charset_ = static_cast<uint8_t>(data[1] >> 4);
    std::memcpy(segments_[segment_number], &data[2], char_count);
    segments_[segment_number][char_count] = '\0';
    segment_length_[segment_number] = static_cast<uint8_t>(char_count);
    segment_present_[segment_number] = true;

    if (last)
        last_segment_ = static_cast<int8_t>(segment_number);

    if (last_segment_ < 0)
        return false;

    for (int8_t i = 0; i <= last_segment_; ++i) {
        if (!segment_present_[i])
            return false;
    }

    publish();
    return true;
}

void DlsAssembler::publish() {
    uint8_t raw[kMaxDlsChars];
    size_t raw_length = 0;
    for (int8_t i = 0; i <= last_segment_ && raw_length < kMaxDlsChars; ++i) {
        const size_t n = segment_length_[i];
        const size_t room = kMaxDlsChars - raw_length;
        const size_t take = (n < room) ? n : room;
        std::memcpy(&raw[raw_length], segments_[i], take);
        raw_length += take;
    }
    char assembled[kMaxDlsChars + 1];
    const size_t pos = to_display(raw, raw_length, charset_, assembled, kMaxDlsChars);
    assembled[pos] = '\0';

    /* Labels repeat on air; an unchanged one must not redraw the display. */
    if (std::strcmp(assembled, text_) == 0)
        return;

    std::memcpy(text_, assembled, pos + 1);
    new_text_ = true;
}

/* ---- X-PAD ---- */

namespace {

constexpr size_t kFpadBytes = 2;
constexpr size_t kShortXpadBytes = 4;
constexpr size_t kMaxContentsIndicators = 4;
/* The M4 ships at most 128 bytes of PAD, two of them F-PAD. */
constexpr size_t kMaxXpadBytes = 128;

constexpr size_t kSubfieldLengths[8] = {4, 6, 8, 12, 16, 24, 32, 48};

bool is_start(uint8_t app) {
    return app == kXpadAppDlsStart || app == kXpadAppMotStart;
}

bool is_continue(uint8_t app) {
    return app == kXpadAppDlsContinue || app == kXpadAppMotContinue;
}

uint8_t base_app(uint8_t app) {
    return is_continue(app) ? static_cast<uint8_t>(app - 1) : app;
}

}  // namespace

size_t xpad_subfield_length(uint8_t length_index) {
    return kSubfieldLengths[length_index & 0x07];
}

void XpadParser::reset() {
    dls_.open = false;
    dls_.length = 0;
    mot_.open = false;
    mot_.length = 0;
    mot_.announced = 0;
    last_ = nullptr;
    pending_length_ = 0;
    continuation_length_ = 0;
}

XpadParser::Group& XpadParser::group_for(uint8_t app_type) {
    return base_app(app_type) == kXpadAppMotStart ? mot_ : dls_;
}

void XpadParser::append(Group& group, const uint8_t* data, size_t length) {
    if (!group.open)
        return;

    const size_t room = group.capacity - group.length;
    if (length > room) {
        /* Abandon rather than emit a truncated group. */
        group.open = false;
        group.length = 0;
        return;
    }

    std::memcpy(&group.bytes[group.length], data, length);
    group.length += length;
}

/* DLS: two-byte prefix, (prefix & 0x0F) + 1 characters, two-byte CRC.
 * MOT: whatever a preceding length indicator announced. 0 means unknown. */
size_t XpadParser::expected_length(const Group& group) const {
    if (&group == &mot_)
        return group.announced;

    if (group.length < 1)
        return 0;

    const size_t chars = static_cast<size_t>(group.bytes[0] & 0x0F) + 1;
    return 4 + chars;
}

void XpadParser::flush(Group& group, XpadSink& sink) {
    if (!group.open || group.length == 0)
        return;

    const size_t expected = expected_length(group);
    if (&group == &dls_) {
        /* A CRC failure means the group was spliced from the wrong bytes. */
        if (expected != 0 && group.length >= expected) {
            const uint16_t crc = static_cast<uint16_t>(crc16_ccitt(group.bytes, expected - 2) ^ 0xFFFF);
            if (crc == static_cast<uint16_t>((group.bytes[expected - 2] << 8) | group.bytes[expected - 1]))
                sink.on_dls_group(group.bytes, expected);
        }
    } else {
        /* The last subfield is padded to its indicated size: the group ends
         * where its length indicator said. */
        sink.on_mot_group(group.bytes, (expected != 0 && group.length > expected) ? expected : group.length);
    }

    group.open = false;
    group.length = 0;
    group.announced = 0;
}

bool XpadParser::push_pad(const uint8_t* pad, size_t length, XpadSink& sink) {
    if (pad == nullptr || length < kFpadBytes)
        return false;

    const uint8_t* fpad = &pad[length - kFpadBytes];
    const uint8_t indicator = static_cast<uint8_t>((fpad[0] >> 4) & 0x03);

    if (indicator == 0)
        return true;  // no X-PAD
    if (indicator == 3)
        return false;  // reserved

    /* The X-PAD is byte-reversed before the F-PAD (EN 300 401 7.4); undo it
     * so the indicators come first and subfields read forward. */
    const size_t xpad_length = (length - kFpadBytes < kMaxXpadBytes) ? length - kFpadBytes : kMaxXpadBytes;
    if (xpad_length == 0)
        return false;
    uint8_t x[kMaxXpadBytes];
    for (size_t i = 0; i < xpad_length; i++)
        x[i] = pad[length - kFpadBytes - 1 - i];

    /* CI flag (F-PAD byte 2, bit 1): clear when the X-PAD continues the
     * subfield the last frame opened. */
    const bool ci_present = ((fpad[1] >> 1) & 1) != 0;

    if (!ci_present) {
        const size_t take = (indicator == 1) ? kShortXpadBytes : continuation_length_;
        if (last_ != nullptr && last_->open && take != 0 && take <= xpad_length) {
            append(*last_, x, take);
            const size_t expected = expected_length(*last_);
            if (expected != 0 && last_->length >= expected)
                flush(*last_, sink);
        }
        return true;
    }

    uint8_t apps[kMaxContentsIndicators];
    size_t lengths[kMaxContentsIndicators];
    size_t count = 0;
    size_t ci_bytes = 0;

    if (indicator == 1) {
        /* Short X-PAD: one contents indicator, then three data bytes. */
        if (xpad_length < kShortXpadBytes)
            return false;
        apps[0] = static_cast<uint8_t>(x[0] & 0x1F);
        lengths[0] = 3;
        count = 1;
        ci_bytes = 1;
    } else {
        while (count < kMaxContentsIndicators && ci_bytes < xpad_length) {
            const uint8_t ci = x[ci_bytes++];
            const uint8_t app = static_cast<uint8_t>(ci & 0x1F);
            if (app == 0)
                break;  // end marker
            apps[count] = app;
            lengths[count] = xpad_subfield_length(static_cast<uint8_t>((ci >> 5) & 0x07));
            ++count;
        }
    }

    if (count == 0)
        return true;

    size_t offset = ci_bytes;
    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        const uint8_t app = apps[i];
        const size_t len = lengths[i];
        if (offset + len > xpad_length)
            break;  // window ends inside this subfield
        const uint8_t* data = &x[offset];
        offset += len;
        ++used;

        if (app == kXpadAppLengthIndicator) {
            /* 14-bit length then a CRC, for the group that follows. */
            if (len >= 2)
                pending_length_ = static_cast<size_t>(((data[0] & 0x3F) << 8) | data[1]);
            continue;
        }

        Group* group = nullptr;
        if (is_start(app)) {
            group = &group_for(app);
            flush(*group, sink);
            group->open = true;
            group->length = 0;
            /* After flush(), which clears it; it arrived earlier this frame.
             * The length indicator announces the next MOT group only. */
            if (group == &mot_) {
                group->announced = pending_length_;
                pending_length_ = 0;
            }
        } else if (is_continue(app) && group_for(app).open) {
            group = &group_for(app);
        } else {
            continue;
        }
        continuation_length_ = len;
        append(*group, data, len);
        last_ = group;

        const size_t expected = expected_length(*group);
        if (expected != 0 && group->length >= expected)
            flush(*group, sink);
    }

    return used > 0;
}

} /* namespace ui::external_app::dab_rx::dab */
