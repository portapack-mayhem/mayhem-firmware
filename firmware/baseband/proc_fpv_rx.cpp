/*
 * Copyright (C) 2026 Villu Sepman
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

#include "proc_fpv_rx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstddef>
#include <memory>

namespace {

/* The rows the M0 reads. Static: the ring must not move. */
alignas(4) FpvRxRows rows{};

static_assert(FpvRxRows::small_width == fpv::kWidth && FpvRxRows::small_height == fpv::kHeight, "the small picture");
static_assert(FpvRxRows::wide_width == fpv::kWideWidth && FpvRxRows::wide_height == fpv::kWideHeight, "the wide picture");
static_assert(FpvRxRows::row_bytes == fpv::kRowBytes && FpvRxRows::row_bytes % 4 == 0, "a row of the ring holds a row of either");
static_assert(FpvRxRows::colour_bytes == fpv::kChromaBytes && FpvRxRows::wide_width % 4 == 0, "and its colour, on a word boundary");
static_assert(FpvRxRows::kind_colour == fpv::kRowColour, "the mark of a row with colour");
static_assert(offsetof(FpvRxRows, pixels) % 4 == 0, "rows are written a word at a time");
static_assert(fpv::kHeight <= 256 && fpv::kWideHeight <= 256, "a row number is one byte");

/* Where the decoder puts its rows. Of the small picture every other field is
 * drawn: the two fields of a frame lie half a line apart, and one of them is
 * all 180 rows need. */
struct RowSink {
    bool begin_field() {
        draw_ = !draw_;
        return draw_;
    }
    uint8_t* claim() {
        const uint32_t head = rows.head;
        return (head - rows.tail) < FpvRxRows::slots ? rows.pixels[head % FpvRxRows::slots] : nullptr;
    }
    void commit(const uint8_t row, const uint8_t kind) {
        const uint32_t head = rows.head;
        rows.y[head % FpvRxRows::slots] = row;
        rows.kind[head % FpvRxRows::slots] = kind;
        rows.head = head + 1;
    }
    bool draw_{false};
} sink;

/* The M4's cycle counter (DWT_CYCCNT). */
uint32_t cycles_now() {
    return *reinterpret_cast<volatile uint32_t*>(0xE0001004u);
}

/* Of the 20,480 cycles one buffer has at 200 MHz, about 10,000 go to the
 * discriminator. No new line is started later than this; the slowest line (a
 * search) is about 3,600, so no buffer should pass 19,000. An ordinary line
 * is 700, drawn 2,400, and 1.6 arrive per buffer. */
constexpr uint32_t kLineBudget = 15000;
/* A row of the wide picture is 304 pixels, about 3,900 with its line, and at
 * most every other line is one: after an ordinary line there is still time
 * for it, after one of its own kind there is not. Measured: no buffer over
 * 18,200 either way, where buffers start to be lost a little above 19,000
 * (the rest of the 20,480 goes to the threads around this one). */
constexpr uint32_t kLineBudgetWide = 12000;
/* Colour is read in pieces of about 650 (four cells of a line's 36), after
 * the lines, in what is left of the buffer's time, and no piece is started
 * later than this. Not measured on the device yet: by the count of the
 * compiled instructions a whole line's colour is about 6,500. */
constexpr uint32_t kColourBudget = 16000;
/* Should a buffer be lost all the same while colour is on, colour gives way:
 * this much less each time, down to where only the lightest buffers have any
 * left for it. It is set back when the app sends its settings again. */
constexpr uint32_t kColourBudgetStep = 500;
constexpr uint32_t kColourBudgetLeast = 13000;

}  // namespace

FpvRxProcessor::FpvRxProcessor() {
    *reinterpret_cast<volatile uint32_t*>(0xE000EDFCu) |= (1u << 24);  // DEMCR.TRCENA
    *reinterpret_cast<volatile uint32_t*>(0xE0001000u) |= 1u;          // DWT_CTRL.CYCCNTENA
    since_ = cycles_now();
    colour_budget_ = kColourBudget;
    decoder_.set_budget(cycles_now, kLineBudget, kLineBudgetWide, colour_budget_);
    baseband_thread.start();
}

/* One pair of neighbouring samples in every 128. Between two messages the sums
 * stay inside 32 bits: at most 16 pairs * kQuietBuffers * 2 * 127^2. */
void FpvRxProcessor::measure(const buffer_c8_t& buffer) {
    constexpr size_t kStride = 128;
    uint32_t power = 0;
    int32_t cross = 0, dot = 0;
    for (size_t i = 0; i + 1 < buffer.count; i += kStride) {
        const int32_t ia = buffer.p[i].real(), qa = buffer.p[i].imag();
        const int32_t ib = buffer.p[i + 1].real(), qb = buffer.p[i + 1].imag();
        power += ia * ia + qa * qa;
        cross += ia * qb - ib * qa;
        dot += ia * ib + qa * qb;
    }
    power_sum_ += power;
    cross_sum_ += cross;
    dot_sum_ += dot;
    pairs_ += buffer.count / kStride;
}

void FpvRxProcessor::execute(const buffer_c8_t& buffer) {
    const uint32_t t0 = cycles_now();
    /* A buffer that was not taken in time is gone: this one does not follow
     * on the one before it. */
    const uint16_t missed_now = shared_memory.m4_buffer_missed;
    if (missed_now != missed_seen_) {
        missed_seen_ = missed_now;
        decoder_.gap();
    }
    const bool picture = decoder_.feed(buffer.p, buffer.count, sink);
    measure(buffer);
    const uint32_t used = cycles_now() - t0;

    used_sum_ += used;
    if (used > used_peak_) used_peak_ = used;
    buffers_++;

    /* Between two sets of figures the M0 is only told that rows are waiting. */
    if (!picture && buffers_ < kQuietBuffers) {
        const uint32_t head = rows.head;
        if (head - told_ >= kTellRows) {
            const FpvRxFrameMessage tell{&rows};
            if (shared_memory.application_queue.push(tell)) told_ = head;
        }
        return;
    }

    /* The figures: with every picture, and after a tenth of a second without
     * one (nothing to lock to), so that the app is never left waiting. */
    const auto& status = decoder_.status();
    FpvRxFrameMessage message{&rows};
    message.figures = 1;
    message.picture = picture ? 1 : 0;
    message.power = pairs_ >= 16 ? power_sum_ / (pairs_ / 16) : 0;
    message.fm_cross = cross_sum_;
    message.fm_dot = dot_sum_;
    power_sum_ = 0;
    cross_sum_ = 0;
    dot_sum_ = 0;
    pairs_ = 0;
    message.field_lines = status.field_lines;
    message.standard = static_cast<uint8_t>(status.standard);
    message.inverted = status.inverted;
    message.line_lock = status.line_lock;
    message.colour = status.colour;
    if (status.standard != fpv::Standard::None) {
        /* Sync tip to white is 3.5 times tip to back porch, so the middle is
         * 0.75 of that above the back porch; a unit of the decoder's is
         * 13.02 kHz (fpv::Status). */
        const int32_t mid = (4 * status.black + 3 * static_cast<int32_t>(status.depth)) * 3333 / 1024;
        message.mid = static_cast<int16_t>(mid > 32767 ? 32767 : mid < -32767 ? -32767
                                                                              : mid);
    }

    /* Share of the time since the last figures spent decoding, and the slowest
     * buffer against the average time one buffer has. */
    const uint32_t elapsed = (t0 + used) - since_;
    const uint32_t per_buffer = buffers_ ? elapsed / buffers_ : 0;
    message.load = elapsed >= 100 ? static_cast<uint8_t>(used_sum_ / (elapsed / 100)) : 0;
    const uint32_t peak = per_buffer >= 100 ? used_peak_ / (per_buffer / 100) : 0;
    message.load_peak = peak > 255 ? 255 : static_cast<uint8_t>(peak);
    const uint32_t missed = shared_memory.m4_buffer_missed;
    const uint32_t lost = missed - missed_base_;
    message.dropped = lost > 0xffff ? 0xffff : static_cast<uint16_t>(lost);
    missed_base_ = missed;
    if (lost && colour_ && colour_budget_ > kColourBudgetLeast) {
        colour_budget_ -= kColourBudgetStep;
        decoder_.set_budget(cycles_now, kLineBudget, kLineBudgetWide, colour_budget_);
    }
    used_sum_ = 0;
    used_peak_ = 0;
    buffers_ = 0;
    since_ = t0 + used;

    if (shared_memory.application_queue.push(message)) told_ = rows.head;
}

void FpvRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::FpvRx) {
        const auto& config = *reinterpret_cast<const FpvRxConfigureMessage*>(message);
        decoder_.set_polarity(static_cast<fpv::Polarity>(config.polarity <= 2 ? config.polarity : 0));
        decoder_.set_layout(static_cast<fpv::Layout>(config.layout <= 2 ? config.layout : 0));
        colour_ = config.colour != 0;
        decoder_.set_colour(colour_);
        colour_budget_ = kColourBudget;
        decoder_.set_budget(cycles_now, kLineBudget, kLineBudgetWide, colour_budget_);
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<FpvRxProcessor>()};
    event_dispatcher.run();
    return 0;
}
