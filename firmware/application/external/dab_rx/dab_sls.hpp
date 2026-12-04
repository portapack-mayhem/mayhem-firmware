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

/* Slideshow (M0, HackRF Pro): MOT objects from X-PAD data groups
 * (EN 300 401 5.3.3, EN 301 234, TS 101 499). */

#ifndef __DAB_SLS_H__
#define __DAB_SLS_H__

#include <cstddef>
#include <cstdint>

namespace ui::external_app::dab_rx::dab {

/* What became of an object once its last segment arrived. */
enum class SlideOutcome : uint8_t {
    None,         // nothing completed
    Saved,        // a new slide, now the station's
    Unchanged,    // the slide on show again, or one already refused
    Undecodable,  // a JPEG the decoder refuses (progressive among them)
    Unsupported,  // any other image
};

/* Where an object's body goes while it arrives. Segments come out of order
 * and lost ones return a carousel round later, so the store is written at
 * offsets; the M0 has no RAM for a whole slide, the SD card does. */
struct SlideStore {
    virtual ~SlideStore() = default;

    /* A new object: drop whatever the store held. */
    virtual bool begin_object() = 0;
    virtual bool write(uint32_t offset, const uint8_t* data, size_t length) = 0;
    /* All segments are in; jpeg: it claims to be one. */
    virtual SlideOutcome end_object(bool jpeg) = 0;
    /* Dropped half-way. */
    virtual void abort_object() = 0;
};

class MotAssembler {
   public:
    void reset();

    /* A data group as XpadParser assembled it, CRC included. */
    SlideOutcome push_group(const uint8_t* data, size_t length, SlideStore& store);

   private:
    /* Body segments tracked per object; 512-byte segments give 128 KB. */
    static constexpr size_t kMaxSegments = 256;
    static constexpr uint32_t kMaxBodyBytes = 64 * 1024;

    void on_header(uint16_t tid, const uint8_t* core, SlideStore& store);
    SlideOutcome on_body(uint16_t tid, uint16_t segment, bool last, const uint8_t* data, size_t length, SlideStore& store);
    void drop_object(SlideStore& store);

    /* The object in flight, by transport ID. Repeats come under new IDs and
     * new names on air; the store compares their content instead. */
    bool object_open_{false};
    bool object_jpeg_{false};
    uint16_t object_tid_{0};
    uint16_t segment_size_{0};
    uint16_t segment_count_{0};
    uint32_t body_size_{0};
    uint8_t received_[kMaxSegments / 8]{};

    /* The last object completed. Some stations repeat a slide under the same
     * transport ID; that is not fetched again. */
    uint32_t done_size_{0};
    uint16_t done_tid_{0};
};

} /* namespace ui::external_app::dab_rx::dab */

#endif /*__DAB_SLS_H__*/
