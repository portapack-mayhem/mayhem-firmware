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

#include "dab_sls.hpp"
#include "dab/dab_common.hpp"

#include <cstring>

namespace ui::external_app::dab_rx::dab {

namespace {

/* MSC data group types (EN 300 401 5.3.3.1). */
constexpr uint8_t kGroupMotHeader = 3;
constexpr uint8_t kGroupMotBody = 4;

/* MOT content type image (EN 301 234 6.2.2), subtype JFIF. */
constexpr uint8_t kContentImage = 2;
constexpr uint16_t kSubtypeJfif = 1;

/* Header core: body size 28 | header size 13 | content type 6 | subtype 9. */
constexpr size_t kHeaderCoreBytes = 7;

}  // namespace

void MotAssembler::reset() {
    object_open_ = false;
    done_size_ = 0;
}

void MotAssembler::drop_object(SlideStore& store) {
    if (object_open_)
        store.abort_object();
    object_open_ = false;
}

SlideOutcome MotAssembler::push_group(const uint8_t* data, size_t length, SlideStore& store) {
    if (data == nullptr || length < 4)
        return SlideOutcome::None;

    /* Byte 0: extension 1 | CRC 1 | segment 1 | user access 1 | type 4. */
    const uint8_t flags = data[0];
    if (flags & 0x40) {
        if (length < 6)
            return SlideOutcome::None;
        const uint16_t crc = static_cast<uint16_t>(::dab::crc16_ccitt(data, length - 2) ^ 0xFFFF);
        if (crc != static_cast<uint16_t>((data[length - 2] << 8) | data[length - 1]))
            return SlideOutcome::None;
        length -= 2;
    }

    const uint8_t type = flags & 0x0F;
    if ((type != kGroupMotHeader && type != kGroupMotBody) || !(flags & 0x20) || !(flags & 0x10))
        return SlideOutcome::None;

    /* Session header: last 1 | segment number 15, then the user access field
     * (rfa 3 | transport ID flag 1 | length 4, transport ID, end user address). */
    size_t i = 2 + ((flags & 0x80) ? 2 : 0);
    if (i + 3 > length)
        return SlideOutcome::None;
    const bool last = (data[i] & 0x80) != 0;
    const uint16_t segment = static_cast<uint16_t>(((data[i] & 0x7F) << 8) | data[i + 1]);
    i += 2;
    const uint8_t access = data[i];
    const size_t access_length = access & 0x0F;
    if (!(access & 0x10) || access_length < 2 || i + 1 + access_length > length)
        return SlideOutcome::None;
    const uint16_t tid = static_cast<uint16_t>((data[i + 1] << 8) | data[i + 2]);
    i += 1 + access_length;

    /* Segmentation header: repetition count 3 | segment size 13. */
    if (i + 2 > length)
        return SlideOutcome::None;
    const size_t size = static_cast<size_t>(((data[i] & 0x1F) << 8) | data[i + 1]);
    i += 2;
    if (size == 0 || i + size > length)
        return SlideOutcome::None;
    const uint8_t* const payload = &data[i];

    if (type == kGroupMotBody)
        return on_body(tid, segment, last, payload, size, store);

    /* The core is all that is needed, and it opens the header's first segment. */
    if (segment == 0 && size >= kHeaderCoreBytes)
        on_header(tid, payload, store);
    return SlideOutcome::None;
}

void MotAssembler::on_header(uint16_t tid, const uint8_t* h, SlideStore& store) {
    /* The object's header again: keep what has arrived. */
    if (object_open_ && tid == object_tid_)
        return;

    const uint32_t body_size = (static_cast<uint32_t>(h[0]) << 20) | (static_cast<uint32_t>(h[1]) << 12) |
                               (static_cast<uint32_t>(h[2]) << 4) | (h[3] >> 4);
    const uint8_t content_type = (h[5] >> 1) & 0x3F;
    const uint16_t subtype = static_cast<uint16_t>(((h[5] & 1) << 8) | h[6]);
    if (content_type != kContentImage || (tid == done_tid_ && body_size == done_size_))
        return;

    drop_object(store);
    if (body_size == 0 || body_size > kMaxBodyBytes || !store.begin_object())
        return;

    object_open_ = true;
    object_jpeg_ = (subtype == kSubtypeJfif);
    object_tid_ = tid;
    body_size_ = body_size;
    segment_size_ = 0;
    segment_count_ = 0;
    std::memset(received_, 0, sizeof(received_));
}

SlideOutcome MotAssembler::on_body(uint16_t tid, uint16_t segment, bool last, const uint8_t* data, size_t length, SlideStore& store) {
    if (!object_open_ || tid != object_tid_ || segment >= kMaxSegments || length > body_size_)
        return SlideOutcome::None;

    /* Every segment but the last has the same size; the last ends the body. */
    uint32_t offset;
    if (last) {
        offset = body_size_ - static_cast<uint32_t>(length);
        segment_count_ = static_cast<uint16_t>(segment + 1);
    } else {
        if (segment_size_ == 0)
            segment_size_ = static_cast<uint16_t>(length);
        if (length != segment_size_) {
            drop_object(store);
            return SlideOutcome::None;
        }
        offset = static_cast<uint32_t>(segment) * segment_size_;
        if (offset + length > body_size_) {
            drop_object(store);
            return SlideOutcome::None;
        }
    }
    if (segment_count_ == 0 && segment_size_ != 0)
        segment_count_ = static_cast<uint16_t>((body_size_ + segment_size_ - 1) / segment_size_);
    if (segment_count_ > kMaxSegments) {
        drop_object(store);
        return SlideOutcome::None;
    }

    uint8_t& bits = received_[segment >> 3];
    const uint8_t bit = static_cast<uint8_t>(1u << (segment & 7));
    if (bits & bit)
        return SlideOutcome::None;
    if (!store.write(offset, data, length)) {
        drop_object(store);
        return SlideOutcome::None;
    }
    bits |= bit;

    if (segment_count_ == 0)
        return SlideOutcome::None;
    for (uint16_t s = 0; s < segment_count_; s++) {
        if (!(received_[s >> 3] & (1u << (s & 7))))
            return SlideOutcome::None;
    }

    object_open_ = false;
    done_tid_ = object_tid_;
    done_size_ = body_size_;
    return store.end_object(object_jpeg_);
}

} /* namespace ui::external_app::dab_rx::dab */
