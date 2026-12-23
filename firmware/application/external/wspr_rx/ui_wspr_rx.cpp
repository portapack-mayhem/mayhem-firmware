/*
 * Copyright (C) 2026 Ivan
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

#include "ui_wspr_rx.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "rtc_time.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::wspr_rx {

// Show NO STATUS after two WSPR slots plus a margin without a heartbeat.
static constexpr uint32_t STATUS_STALE_TIMEOUT_S = 300;

void WSPRRxView::focus() {
    field_frequency.focus();
}

WSPRRxView::~WSPRRxView() {
    rtc_time::signal_tick_second -= tick_token_;
    receiver_model.disable();
    audio::output::stop();
    baseband::shutdown();
}

WSPRRxView::WSPRRxView(NavigationView& nav)
    : nav_{nav} {
    // Check for stale receiver status once a second.
    tick_token_ = rtc_time::signal_tick_second += [this]() {
        this->on_tick_second();
    };
    status_last_tick_ = chTimeNow();

    add_children({&field_rf_amp,
                  &field_lna,
                  &field_vga,
                  &rssi,
                  &channel,
                  &field_volume,
                  &field_frequency,
                  &options_band,
                  &button_restart,
                  &button_clear_list,
                  &text_status,
                  &station_list,
                  &text_empty,
                  &text_last_packet});

    /* Before NavigationView assigns the real rect: lay out for the screen
     * below the status strip. */
    apply_layout(UI_POS_MAXWIDTH, UI_POS_HEIGHT_REMAINING(1));

    channel.set_overload_threshold(-3);

    // RX RESTART: start a new capture session on the baseband. The producer
    // resets at its next buffer boundary and the decode thread adopts the new
    // generation; the table and N counts are preserved. Guarded while in
    // flight: the button reads WAIT and drops extra presses until the matching
    // restart_ack status arrives. Only this request id completes this press.
    button_restart.on_select = [this](Button&) {
        if (session_gate_.pending()) return;
        request_session_restart();
    };

    button_clear_list.on_select = [this](Button&) {
        station_table_.reset();
        /* The list keeps its remembered selection: the stock view owns its
         * table and offers no way to reset it. */
        station_list.set_dirty();
        update_empty_state();
        last_line_.clear(text_last_packet);
    };

    // Focus hand-off from the list: Left returns to the upper controls.
    station_list.on_left = [this]() {
        button_clear_list.focus();
    };

    field_frequency.set_step(100);

    /* Going through the frequency field rather than the model keeps the two in step:
     * the field retunes the receiver itself and redraws with the new dial. */
    options_band.on_change = [this](size_t, OptionsField::value_t v) {
        if (v != 0)
            field_frequency.set_value(v);
    };
    field_frequency.updated = [this](rf::Frequency f) {
        options_band.set_by_value(f);
        /* The dial is already applied to the receiver model (BoundFrequencyField
         * calls set_target_frequency before this callback). Any retune - inside
         * one band or across bands - closes the old capture session: the new
         * session must not inherit the old matrix, accumulated weights or FIR
         * history. */
        request_session_restart();
    };
    options_band.set_by_value(receiver_model.target_frequency());

    // A previous spectrum view must not leave the LO on the dial: the
    // WSPR decimator always removes the fs/4 offset. Capture mode selects
    // that RF policy without sending AM/FM configuration to this processor.
    receiver_model.set_modulation(ReceiverModel::Mode::Capture);
    receiver_model.set_hidden_offset(0);
    baseband::run_image(portapack::spi_flash::image_tag_wspr_rx);

    // Capture the full WSPR sub-band; the M4 channel filter narrows it.
    receiver_model.set_sampling_rate(sampling_rate);
    receiver_model.set_baseband_bandwidth(baseband_bandwidth);
    receiver_model.enable();

    audio::output::start();
}

void WSPRRxView::set_parent_rect(Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    apply_layout(new_parent_rect.width(), new_parent_rect.height());
}

void WSPRRxView::apply_layout(Dim width, Dim height) {
    const auto l = wspr_layout::layout(width, height);

    /* A child the layout left out stays hidden: Text and the header would
     * still draw into an empty rect. */
    const auto place = [](Widget& child, const Rect rect) {
        child.set_parent_rect(rect);
        child.hidden(rect.is_empty());
    };

    place(rssi, l.rssi);
    place(channel, l.channel);
    place(button_restart, l.button_restart);
    place(button_clear_list, l.button_clear_list);
    place(text_status, l.status);
    place(station_list, l.stations);
    place(text_last_packet, l.last);

    text_empty.set_parent_rect(l.empty);
    update_empty_state();
}

void WSPRRxView::request_session_restart() {
    /* Monotonic id per request. A retune that happens while a request is in
     * flight simply supersedes the expected id: the M4 may coalesce resets, but
     * the ACK always carries the newest id it actually serviced, and only an
     * exact match re-opens packet acceptance. */
    const uint16_t id = ++restart_request_seq_;
    session_gate_.request(id);
    button_restart.set_text("WAIT");
    baseband::request_wspr_restart(id);
}

void WSPRRxView::on_packet(const WSPRPacketMessage* message) {
    if (message->callsign[0] == '\0')
        return;

    /* While a restart is in flight, reports already queued from the old
     * session are discarded. After the ACK, a report from any other
     * generation is discarded too. This is independent of message adjacency
     * or queue order. */
    if (!session_gate_.packet_allowed(message->session_id))
        return;

    const uint32_t now_s = chTimeNow() / CH_FREQUENCY;
    if (station_table_.report(message->callsign, message->grid, message->dbm,
                              message->snr_db, now_s, message->start_br,
                              message->session_id, receiver_model.target_frequency(),
                              message->early_report)) {
        station_list.set_dirty();
        update_empty_state();
        last_line_.report(text_last_packet, message->callsign, message->grid,
                          message->dbm);
    }
}

void WSPRRxView::on_status(const WSPRRxStatusMessage* message) {
    const char* state_name = "FILLING";
    switch (message->state) {
        case WSPRRxStatusMessage::SyncState::Filling:
            state_name = "FILLING";
            break;
        case WSPRRxStatusMessage::SyncState::Decoding:
            state_name = "DECODING";
            break;
        case WSPRRxStatusMessage::SyncState::Receiving:
            state_name = "RECEIVING";
            break;
    }

    /* Compact STATUS line, e.g. "RECEIVING r123". */
    std::snprintf(status_buf_, sizeof(status_buf_), "%s r%u", state_name,
                  (unsigned)message->ring_rows);
    if (status_stale_shown_ || std::strcmp(status_buf_, status_prev_) != 0) {
        std::strcpy(status_prev_, status_buf_);
        text_status.set(status_buf_);
    }
    text_status.set_style(Theme::getInstance()->fg_light);

    /* A status arrived: clear the staleness override. */
    status_last_tick_ = chTimeNow();
    status_stale_shown_ = false;

    /* Session gate: ONLY the status that acknowledges our exact request id
     * proves the restart completed. A status arriving for any other reason
     * (including one from the previous session still in the queue) does not. */
    if (session_gate_.on_status(message->session_id, message->restart_ack)) {
        button_restart.set_text("RX RESTART");
    }
}

void WSPRRxView::on_tick_second() {
    if (status_stale_shown_)
        return;

    const uint32_t age_s = (chTimeNow() - status_last_tick_) / CH_FREQUENCY;
    if (age_s > STATUS_STALE_TIMEOUT_S) {
        status_stale_shown_ = true;
        text_status.set("NO STATUS");
        text_status.set_style(Theme::getInstance()->fg_red);
    }
}

/* Called for every report: hidden() only dirties when the flag changes. */
void WSPRRxView::update_empty_state() {
    text_empty.hidden(station_table_.count() != 0 || station_list.hidden());
}

}  // namespace ui::external_app::wspr_rx
