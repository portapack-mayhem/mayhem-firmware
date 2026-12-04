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

/* Slideshow on screen (HackRF Pro): one file per station on the SD card,
 * overwritten by each new slide, decoded straight to the LCD. */

#ifndef __UI_DAB_SLIDE_H__
#define __UI_DAB_SLIDE_H__

#include "dab_sls.hpp"
#include "file.hpp"
#include "ui_widget.hpp"

#include <cstdint>

namespace ui::external_app::dab_rx {

/* DAB/<SId>.JPG, assembled as DAB/<SId>.TMP. It replaces the station's slide
 * only once whole, new and decodable, so the last good one stays until then. */
class SlideFileStore : public dab::SlideStore {
   public:
    SlideFileStore() = default;
    /* Leaving the app mid-slide: no .TMP left on the card. */
    ~SlideFileStore() override { abandon(); }
    SlideFileStore(const SlideFileStore&) = delete;
    SlideFileStore& operator=(const SlideFileStore&) = delete;

    /* Abandons an object in flight for the previous station. */
    void set_station(uint32_t sid);

    bool begin_object() override;
    bool write(uint32_t offset, const uint8_t* data, size_t length) override;
    dab::SlideOutcome end_object(bool jpeg) override;
    void abort_object() override { abandon(); }

   private:
    void abandon();
    bool refused(uint32_t hash) const;

    File file_{};
    uint32_t sid_{0};
    bool open_{false};

    /* By content: a carousel repeats each slide under a new name. The one on
     * show is hashed from its file on first need. */
    uint32_t shown_hash_{0};
    bool shown_known_{false};
    bool shown_exists_{false};
    /* The last two refused: enough for a carousel that mixes one in. */
    uint32_t refused_[2]{};
};

class SlideView : public Widget {
   public:
    explicit SlideView(Rect parent_rect)
        : Widget{parent_rect} {}
    SlideView(const SlideView&) = delete;
    SlideView& operator=(const SlideView&) = delete;

    /* Shows the station's saved slide, if it has one. 0: none picked. */
    void set_station(uint32_t sid);
    /* A new slide: shown, or refused (the last one stays, a note under it). */
    void on_slide(dab::SlideOutcome outcome);

    void paint(Painter& painter) override;

   private:
    /* bottom: where the image ends, for the note under it. */
    bool draw_slide(Rect area, Coord& bottom);

    uint32_t sid_{0};
    bool has_slide_{false};
    const char* skipped_{nullptr};
};

} /* namespace ui::external_app::dab_rx */

#endif /*__UI_DAB_SLIDE_H__*/
