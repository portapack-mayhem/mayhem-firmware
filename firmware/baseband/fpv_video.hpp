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

/* Analog FM video (5.8 GHz FPV) to a small black-and-white picture, cheap
 * enough for the M4 at 20 MS/s (10 cycles a sample).
 *
 * No channel filter and no arithmetic on the samples: a table gives the phase
 * of every second sample, and a value is how far the phase turned over six
 * samples (three steps of two). That is the frequency, whatever the signal's
 * strength. A value every four samples: 5 M values a second, a null at
 * 3.33 MHz (the colour subcarrier at 3.58 MHz is 23 dB down), 263 values
 * across the visible line. The steps add up to the phase at the end minus
 * the phase at the start, so skipping every second sample costs no noise;
 * it only halves the range a step can be read in, to +-5 MHz.
 *
 * Using only the phase matters indoors: reflections make the signal several
 * times stronger at one end of the channel than at the other, and that
 * changes as things move. A detector whose output grows with the strength
 * turns it into drifting brightness and contrast.
 *
 * Lines are found by their sync pulse: the lowest 24-value sum near where the
 * flywheel expects it (anywhere in the line after twelve lines without one).
 * The field is found by its broad pulses: 262/263 lines is NTSC, 312/313 PAL.
 * Once the standard is known a field that shows no broad pulses ends where it
 * should, and a line whose pulse is missing keeps the previous field's row:
 * a burst from another transmitter then freezes a band instead of filling it
 * with noise.
 *
 * The picture is not kept here. Each row is handed over as soon as its line
 * is decoded, and whoever takes the rows draws them: what is on the screen is
 * the only copy.
 *
 * Plain C++, no firmware headers: the same file builds on a PC, to run
 * recordings through it. */

#ifndef __FPV_VIDEO_H__
#define __FPV_VIDEO_H__

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fpv {

/* The small picture: the middle 240 values of a line, and the field's lines
 * brought down to 180 rows. Every other field is drawn. */
constexpr size_t kWidth = 240;
constexpr size_t kHeight = 180;

/* The wide picture, for a screen turned on its side: 250 values stretched to
 * 304 pixels, and 240 rows. Every field is drawn, but only every second row
 * of it: the even rows from one field, the odd rows from the next. A camera's
 * two fields lie half a line apart, so the rows fall into place, each row is
 * renewed 30 times a second, and a line is drawn only every other line. */
constexpr size_t kWideWidth = 304;
constexpr size_t kWideHeight = 240;

constexpr size_t kRowBytes = kWideWidth; /* what a row can need */

enum class Layout : uint8_t { Small = 0,
                              Wide = 1,
                              WideReversed = 2 /* the end of the line first */ };

enum class Standard : uint8_t { None = 0,
                                NTSC = 1,
                                PAL = 2 };

enum class Polarity : uint8_t { Auto = 0,
                                Normal = 1,
                                Inverted = 2 };

struct Status {
    Standard standard{Standard::None};
    bool inverted{false};
    uint8_t line_lock{0};     // lines of the last field placed by their own pulse, percent
    uint16_t field_lines{0};  // lines in the last field
    uint32_t depth{0};        // sync tip to back porch, mid-picture: 256 = 3.33 MHz
    int32_t black{0};         // back porch level there
};

/* The high word of a * b. Asked for by name on the M4: left to itself the
 * compiler makes three instructions of it, and this is once per pixel. */
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
__attribute__((always_inline)) static inline int32_t mul_hi(const int32_t a, const int32_t b) {
    int32_t r;
    __asm__("smmul %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
}
#else
static inline int32_t mul_hi(const int32_t a, const int32_t b) {
    return static_cast<int32_t>((static_cast<int64_t>(a) * b) >> 32);
}
#endif

/* 0..255 */
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
__attribute__((always_inline)) static inline uint32_t usat8(const int32_t v) {
    uint32_t r;
    __asm__("usat %0, #8, %1" : "=r"(r) : "r"(v));
    return r;
}
#else
static inline uint32_t usat8(const int32_t v) {
    return v < 0 ? 0u : v > 255 ? 255u
                                : static_cast<uint32_t>(v);
}
#endif

class VideoDecoder {
   public:
    typedef uint16_t __attribute__((may_alias, aligned(1))) sample_t; /* I low, Q high */
    typedef uint32_t __attribute__((may_alias)) word_t;

    VideoDecoder() {
        /* The phase of every sample value, a full turn = 256. Indexed by the
         * sample as it lies in memory, shifted right once: Q whole, I without
         * its lowest bit (half the table, and the error is far below that of
         * the 8-bit samples themselves). atan by a short polynomial, 0.2
         * degrees off at most: no maths library on the M4. */
        for (uint32_t k = 0; k < kPhases; k++) {
            const float x = static_cast<float>(2 * static_cast<int8_t>((k & 0x7f) << 1) + 1);
            const float y = static_cast<float>(2 * static_cast<int8_t>(k >> 7));
            const float ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
            const float r = ax > ay ? ay / ax : ax / ay;
            float t = r * (0.7853982f + 0.273f * (1.0f - r)); /* 0 .. pi/4 */
            if (ay > ax) t = 1.5707963f - t;
            if (x < 0) t = 3.1415927f - t;
            if (y < 0) t = -t;
            phase_[k] = static_cast<uint8_t>(static_cast<int32_t>(t * 40.743665f + 256.5f));
        }
    }

    void set_polarity(const Polarity p) {
        polarity_ = p;
        if (p != Polarity::Auto) inverted_ = (p == Polarity::Inverted);
    }

    /* From the next field on. */
    void set_layout(const Layout layout) { layout_wanted_ = layout; }

    const Status& status() const { return status_; }

    /* A clock and a budget, both in the clock's units (CPU cycles on the M4).
     * Lines are not all the same work, and a sample buffer holds now one, now
     * two of them; whatever is not started within `budget` of feed() being
     * called waits for the next call, so that no call runs much longer than
     * the average. The wide picture has its own budget: its rows cost more.
     * Without a clock every line is decoded as soon as it is in. */
    void set_budget(uint32_t (*const clock)(), const uint32_t budget, const uint32_t budget_wide) {
        clock_ = clock;
        budget_ = budget;
        budget_wide_ = budget_wide;
    }

    /* samples: I, Q, I, Q ... signed bytes, `count` of them complex, a
     * multiple of 4, at most 2048. The rows leave through `sink`:
     *   bool begin_field()        is the field that starts now to be drawn?
     *                             (asked for the small picture only)
     *   uint8_t* claim()          kRowBytes bytes on a word boundary for the
     *                             next row, or nullptr: that row is left out
     *   void commit(uint8_t row, uint8_t layout)
     *                             the claimed row is written; row 0 is the top
     * True when a field that was drawn from its first line has just ended. */
    template <class Sink>
    bool feed(const void* const samples, const size_t count, Sink& sink) {
        const uint32_t t0 = clock_ ? clock_() : 0;
        const size_t values = count / 4;
        /* Too far behind (no signal, and the budget spent on searching): let
         * lines go, and with them the rest of this field's picture. What is
         * kept, and so what the move below costs, stays small. */
        while (static_cast<int32_t>(fill_) - (pos_q8_ >> 8) > kBacklogMax) {
            pos_q8_ += period_q8_;
            vline_++;
            drawing_ = false;
        }
        if (fill_ + values > kCap) {
            /* Keep what the next line can still ask for. */
            const int32_t drop = ((pos_q8_ >> 8) - kKeepBefore) & ~1;
            if (drop > 0) {
                fill_ -= drop;
                /* By hand: the library's memmove goes byte by byte here.
                 * drop is made even, so that both ends are on a word. */
                const word_t* from = reinterpret_cast<const word_t*>(&lum_[drop]);
                word_t* to = reinterpret_cast<word_t*>(&lum_[0]);
                for (size_t n = (fill_ + 15) / 16; n; n--) {
                    const uint32_t a = from[0], b = from[1], c = from[2], d = from[3];
                    const uint32_t e = from[4], f = from[5], g = from[6], h = from[7];
                    from += 8;
                    to[0] = a;
                    to[1] = b;
                    to[2] = c;
                    to[3] = d;
                    to[4] = e;
                    to[5] = f;
                    to[6] = g;
                    to[7] = h;
                    to += 8;
                }
                pos_q8_ -= drop << 8;
            }
        }
        discriminate(static_cast<const sample_t*>(samples), values);

        searched_ = false;
        bool field_done = false;
        bool first = true;
        const uint32_t budget = layout_ == Layout::Small ? budget_ : budget_wide_;
        while ((pos_q8_ >> 8) + kLineNeed <= static_cast<int32_t>(fill_)) {
            if (!first && clock_ && clock_() - t0 > budget) break;
            first = false;
            if (line(sink)) field_done = true;
        }
        return field_done;
    }

   private:
    /* One value is four samples: 0.2 us at 20 MS/s. */
    static constexpr int32_t kPeriodNtscQ8 = 81351; /* 63.556 us = 317.78 values */
    static constexpr int32_t kPeriodMinQ8 = 316 * 256;
    static constexpr int32_t kPeriodMaxQ8 = 322 * 256; /* PAL: 64 us = 320 values */

    static constexpr int32_t kSyncLen = 24; /* line sync is 4.7 us = 23.5 values */
    static constexpr int32_t kPorchAt = 27; /* back porch, burst included: 5.4 .. 8.6 us */
    static constexpr int32_t kPorchLen = 16;
    static constexpr int32_t kTrack = 16;   /* +-3.2 us around the flywheel */
    static constexpr int32_t kBroadAt = 72; /* a quarter line in: inside a broad pulse */
    static constexpr int32_t kBroadLen = 16;

    static constexpr uint8_t kLostAfter = 12; /* lines without their pulse before a search */

    static constexpr int32_t kKeepBefore = 176;                 /* half a line back, for the search */
    static constexpr int32_t kLineNeed = 352;                   /* pos + this must be in the buffer */
    static constexpr size_t kCap = 4096;                        /* room for lines that have to wait */
    static constexpr int32_t kBacklogMax = kLineNeed + 3 * 320; /* three of them at most */

    static constexpr uint32_t kPhases = 32768;

    alignas(4) int16_t lum_[kCap + 16]; /* the copy above may run fifteen values over */
    size_t fill_{0};
    uint32_t prev_phase_{0}; /* of the last sample used */
    int32_t prev_step_{0};   /* and the step that led to it */
    uint8_t phase_[kPhases];

    int32_t pos_q8_{kKeepBefore << 8};
    int32_t period_q8_{kPeriodNtscQ8};
    int32_t tip_{0};   /* sync tip level, times kSyncLen */
    int32_t porch_{0}; /* back porch level, times kPorchLen */
    uint8_t missed_{255};
    uint8_t broad_run_{0};

    uint16_t vline_{0};      /* lines since the broad pulses ended */
    uint16_t field_good_{0}; /* lines of this field placed by their pulse */
    uint16_t row_{0};
    uint16_t row_acc_{0};
    uint16_t active_first_{17};
    uint16_t active_lines_{240};
    uint16_t field_short_{0}; /* 262 or 312 once the standard is known, else 0 */
    uint16_t last_lines_{0};
    uint8_t picture_at_{59}; /* first of the 240 values shown, from the sync edge */
    uint8_t coasted_{0};     /* fields in a row ended by count, not by their pulses */
    bool drawing_{false};
    bool searched_{false}; /* a search has run in this feed() */

    uint32_t (*clock_)(){nullptr};
    uint32_t budget_{0};
    uint32_t budget_wide_{0};
    bool hold_{false}; /* keep a row whose line has no pulse */

    Layout layout_{Layout::Small};
    Layout layout_wanted_{Layout::Small};
    uint16_t height_{kHeight}; /* rows of the picture being drawn */
    bool odd_{false};          /* wide: this field brings the odd rows */

    Polarity polarity_{Polarity::Auto};
    bool inverted_{false};
    uint8_t bad_fields_{0};
    Status status_{};

    /* Four samples in, one value out: how far the phase turned over the
     * last six samples, in 256ths of a turn. Only the phase is looked at, so
     * the signal's strength, which indoors changes across the channel and
     * from second to second, does not reach the picture (a limiter), and the
     * value is the frequency itself, not its sine. Six samples: 0.3 us, which
     * also takes out most of the colour subcarrier.
     *   The phase is taken from every second sample. Between two of them it
     * can turn by half a turn either way before the step is read wrongly:
     * +-5 MHz, where the video swings 4 MHz either side of the carrier. With
     * (b - a) the sign is that of the frequency; (a - b) turns it over.
     * This loop is most of the M4's work: about 16 cycles a value. */
    template <bool Inverted>
    __attribute__((always_inline)) inline void discriminate_loop(const sample_t* p, int16_t* out, size_t values) {
        const uint8_t* const tab = phase_;
        uint32_t prev = prev_phase_;
        int32_t step = prev_step_;
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
        /* Four values a turn, by hand: the compiler's loop is 17 instructions
         * a value, this is 12 and the loads follow each other (two in a row
         * take three cycles, not four). A value leaves the phase it ended on
         * in B and its last step in A, and the next one is written with the
         * registers the other way round, so nothing is moved. */
        // clang-format off
#define FPV_VALUE(A, B, PREV, STEP, AT0, AT1, SUB0, SUB1) \
    "ldrh " A ", [%[p], #" AT0 "]\n"                       \
    "ldrh " B ", [%[p], #" AT1 "]\n"                       \
    "lsr " A ", " A ", #1\n"                               \
    "lsr " B ", " B ", #1\n"                               \
    "ldrb " A ", [%[tab], " A "]\n"                        \
    "ldrb " B ", [%[tab], " B "]\n"                        \
    SUB0 "\n"                                              \
    SUB1 "\n"                                              \
    "sxtb " A ", " A "\n"                                  \
    "sxtab " PREV ", " A ", " PREV "\n"                    \
    "add " PREV ", " PREV ", " STEP "\n"                   \
    "strh " PREV ", [%[out]], #2\n"
/* the steps: (this - before) and (next - this), or turned over */
#define FPV_VALUE_N(A, B, PREV, STEP, AT0, AT1) \
    FPV_VALUE(A, B, PREV, STEP, AT0, AT1, "sub " PREV ", " A ", " PREV, "sub " A ", " B ", " A)
#define FPV_VALUE_I(A, B, PREV, STEP, AT0, AT1) \
    FPV_VALUE(A, B, PREV, STEP, AT0, AT1, "sub " PREV ", " PREV ", " A, "sub " A ", " A ", " B)
#define FPV_FOUR(V)                                     \
    "1:\n"                                              \
    V("%[c]", "%[d]", "%[prev]", "%[step]", "0", "4")   \
    V("%[step]", "%[prev]", "%[d]", "%[c]", "8", "12")  \
    V("%[c]", "%[d]", "%[prev]", "%[step]", "16", "20") \
    V("%[step]", "%[prev]", "%[d]", "%[c]", "24", "28") \
    "add %[p], %[p], #32\n"                             \
    "subs %[n], %[n], #1\n"                             \
    "bne 1b\n"
        // clang-format on
        size_t n = values >> 2;
        values &= 3;
        if (n) {
            uint32_t c, d;
            if (Inverted)
                __asm__ volatile(FPV_FOUR(FPV_VALUE_I)
                                 : [p] "+r"(p), [out] "+r"(out), [n] "+r"(n), [prev] "+r"(prev), [step] "+r"(step), [c] "=&r"(c), [d] "=&r"(d)
                                 : [tab] "r"(tab)
                                 : "cc", "memory");
            else
                __asm__ volatile(FPV_FOUR(FPV_VALUE_N)
                                 : [p] "+r"(p), [out] "+r"(out), [n] "+r"(n), [prev] "+r"(prev), [step] "+r"(step), [c] "=&r"(c), [d] "=&r"(d)
                                 : [tab] "r"(tab)
                                 : "cc", "memory");
        }
#undef FPV_FOUR
#undef FPV_VALUE_I
#undef FPV_VALUE_N
#undef FPV_VALUE
#endif
        for (; values; values--) {
            const uint32_t a = tab[p[0] >> 1], b = tab[p[2] >> 1];
            p += 4;
            const int32_t d0 = static_cast<int8_t>(Inverted ? prev - a : a - prev);
            const int32_t d1 = static_cast<int8_t>(Inverted ? a - b : b - a);
            *out++ = static_cast<int16_t>(step + d0 + d1);
            prev = b;
            step = d1;
        }
        prev_phase_ = prev;
        prev_step_ = step;
    }

    void discriminate(const sample_t* const p, const size_t values) {
        if (inverted_)
            discriminate_loop<true>(p, &lum_[fill_], values);
        else
            discriminate_loop<false>(p, &lum_[fill_], values);
        fill_ += values;
    }

    static int32_t sum(const int16_t* p, int32_t n) {
        int32_t s = 0;
        while (n--) s += *p++;
        return s;
    }

    /* Lowest kSyncLen-value sum with its start in [from, to]. */
    static int32_t lowest(const int16_t* const lum, const int32_t from, const int32_t to, int32_t& at) {
        int32_t s = sum(&lum[from], kSyncLen);
        int32_t best = s;
        at = from;
        for (int32_t k = from + 1; k <= to; k++) {
            s += lum[k + kSyncLen - 1] - lum[k - 1];
            if (s < best) {
                best = s;
                at = k;
            }
        }
        return best;
    }

    /* One line starting at the expected sync edge. True at the end of a drawn field. */
    template <class Sink>
    bool line(Sink& sink) {
        const int32_t p = pos_q8_ >> 8;
        /* The search of a whole line costs more than drawing one: once per
         * feed(), and a line that is searched for is not drawn. */
        /* The vertical interval is nine lines without a full line pulse:
         * coast through it. A search in there lands anywhere inside a broad
         * pulse, or half a line off on an equalizing pulse, and the field
         * then counts a line short or long. */
        const bool lost = missed_ >= kLostAfter;
        const bool searching = lost && !searched_;
        if (searching) searched_ = true;
        const int32_t reach = searching ? (period_q8_ >> 9) : kTrack;

        int32_t at;
        const int32_t low = lowest(lum_, p - reach, p + reach, at);
        const int32_t porch = sum(&lum_[at + kPorchAt], kPorchLen);
        /* Depths times 48, to compare a 24-value sum with a 16-value one in integers. */
        const int32_t depth48 = porch * 3 - low * 2;
        const int32_t ref48 = porch_ * 3 - tip_ * 2;

        const int32_t mid = (tip_ / kSyncLen + porch_ / kPorchLen) / 2;
        const bool broad = sum(&lum_[p + kBroadAt], kBroadLen) < mid * kBroadLen;

        bool placed = false;
        if (searching) {
            /* Take it as it is; the next lines confirm it or the search runs again. */
            if (depth48 > 0) {
                pos_q8_ = at << 8;
                tip_ = low;
                porch_ = porch;
                missed_ = 0;
            }
        } else if (!broad && depth48 * 2 > ref48 && (low - tip_) * 8 < ref48) {
            /* A full-depth pulse at tip level (within a quarter of the depth:
             * ref48 / 48 * 24 / 4); equalizing pulses, half as long, fail that. */
            int32_t frac = 0;
            if (at > p - reach && at < p + reach) {
                const int32_t before = low + lum_[at - 1] - lum_[at + kSyncLen - 1];
                const int32_t after = low + lum_[at + kSyncLen] - lum_[at];
                const int32_t curve = before + after - 2 * low;
                if (curve > 0) frac = ((before - after) * 128) / curve;
            }
            const int32_t err = ((at << 8) + frac) - pos_q8_;
            pos_q8_ += err / 2;
            period_q8_ += err / 64;
            if (period_q8_ < kPeriodMinQ8) period_q8_ = kPeriodMinQ8;
            if (period_q8_ > kPeriodMaxQ8) period_q8_ = kPeriodMaxQ8;
            tip_ += (low - tip_) / 8;
            porch_ += (porch - porch_) / 8;
            missed_ = 0;
            placed = true;
        } else if (missed_ < 255) {
            missed_++;
        }
        if (placed) field_good_++;

        /* The field: the first line after the broad pulses is line 0. With the
         * standard known the pulses count only where a field should end, and a
         * field without them ends by count, a line or two late, and carries
         * those lines over. */
        bool field_done = false;
        if (broad) {
            if (broad_run_ < 255) broad_run_++;
        } else {
            const uint16_t earliest = field_short_ ? field_short_ - 2 : 100;
            if (broad_run_ >= 2 && vline_ >= earliest) {
                coasted_ = 0;
                field_done = end_field(sink, vline_, 0);
            }
            broad_run_ = 0;
        }
        if (!field_done) {
            if (field_short_) {
                if (vline_ >= field_short_ + 2 && broad_run_ == 0) {
                    const uint16_t lines = (last_lines_ == field_short_) ? field_short_ + 1 : field_short_;
                    if (coasted_ < 255) coasted_++;
                    field_done = end_field(sink, lines, vline_ - lines);
                }
            } else if (vline_ > 340) {
                field_done = end_field(sink, vline_, 0); /* no field sync at all: roll */
            }
        }

        if (drawing_ && vline_ >= active_first_ && row_ < height_) {
            row_acc_ += height_;
            if (row_acc_ >= active_lines_) {
                row_acc_ -= active_lines_;
                const bool mine = layout_ == Layout::Small || ((row_ & 1) != 0) == odd_;
                if (mine && (placed || (!hold_ && !lost))) {
                    uint8_t* const out = sink.claim();
                    if (out) {
                        const int32_t at = (pos_q8_ + 128) >> 8;
                        if (layout_ == Layout::Small)
                            draw(out, at);
                        else if (layout_ == Layout::Wide)
                            draw_wide<false>(out, at);
                        else
                            draw_wide<true>(out, at);
                        sink.commit(static_cast<uint8_t>(row_), static_cast<uint8_t>(layout_));
                    }
                }
                row_++;
            }
        }

        if (vline_ == 130) {
            const int32_t depth = porch_ / kPorchLen - tip_ / kSyncLen;
            status_.depth = depth > 0 ? depth : 0;
            status_.black = porch_ / kPorchLen;
        }
        vline_++;
        pos_q8_ += period_q8_;
        return field_done;
    }

    /* out is on a word boundary, and kWidth is a multiple of 4. */
    void draw(uint8_t* const out, const int32_t p) {
        const int32_t black = porch_ / kPorchLen;
        int32_t depth = black - tip_ / kSyncLen;
        if (depth < 1) depth = 1;
        /* White is 2.5 sync depths above the back porch: 255 * 2^24 / (2.5 * depth). */
        const int32_t gain = static_cast<int32_t>(1711276032u / static_cast<uint32_t>(depth));
        const int32_t black8 = black * 256;
        const int16_t* v = &lum_[p + picture_at_];
        word_t* o = reinterpret_cast<word_t*>(out);
        for (size_t x = 0; x < kWidth / 4; x++) {
            const int32_t a = v[0] * 256 - black8, b = v[1] * 256 - black8;
            const int32_t c = v[2] * 256 - black8, d = v[3] * 256 - black8;
            v += 4;
            *o++ = usat8(mul_hi(a, gain)) |
                   (usat8(mul_hi(b, gain)) << 8) |
                   (usat8(mul_hi(c, gain)) << 16) |
                   (usat8(mul_hi(d, gain)) << 24);
        }
    }

    /* The wide row: 250 values, from five left of the small picture's edge,
     * over 304 pixels; a pixel takes the value nearest to it. Reversed, the
     * row is written from its end, for a screen turned the other way. */
    static constexpr int32_t kWideLead = 5;
    static constexpr uint32_t kWideStepQ16 = 53895; /* 250 / 304 */

    template <bool Reversed>
    void draw_wide(uint8_t* const out, const int32_t p) {
        const int32_t black = porch_ / kPorchLen;
        int32_t depth = black - tip_ / kSyncLen;
        if (depth < 1) depth = 1;
        const int32_t gain = static_cast<int32_t>(1711276032u / static_cast<uint32_t>(depth));
        const int32_t black8 = black * 256;
        const int16_t* const v = &lum_[p + picture_at_ - kWideLead];
        word_t* o = reinterpret_cast<word_t*>(Reversed ? out + kWideWidth : out);
        uint32_t at = kWideStepQ16 / 2;
        for (size_t x = 0; x < kWideWidth / 4; x++) {
            const int32_t a = v[at >> 16] * 256 - black8;
            at += kWideStepQ16;
            const int32_t b = v[at >> 16] * 256 - black8;
            at += kWideStepQ16;
            const int32_t c = v[at >> 16] * 256 - black8;
            at += kWideStepQ16;
            const int32_t d = v[at >> 16] * 256 - black8;
            at += kWideStepQ16;
            const uint32_t pa = usat8(mul_hi(a, gain)), pb = usat8(mul_hi(b, gain));
            const uint32_t pc = usat8(mul_hi(c, gain)), pd = usat8(mul_hi(d, gain));
            if (Reversed)
                *--o = pd | (pc << 8) | (pb << 16) | (pa << 24);
            else
                *o++ = pa | (pb << 8) | (pc << 16) | (pd << 24);
        }
    }

    template <class Sink>
    bool end_field(Sink& sink, const uint16_t lines, const uint16_t carry) {
        const bool done = drawing_;

        Standard std = Standard::None;
        if (lines == 262 || lines == 263) std = Standard::NTSC;
        if (lines == 312 || lines == 313) std = Standard::PAL;
        if (coasted_ >= 12) std = Standard::None; /* half a second on the count alone: let go */

        const uint32_t good = field_good_ < lines ? field_good_ : lines; /* carried lines count for the next field */
        const uint8_t lock = static_cast<uint8_t>((good * 100) / (lines ? lines : 1));
        status_.standard = std;
        status_.field_lines = lines;
        status_.line_lock = lock;
        status_.inverted = inverted_;

        if (std == Standard::PAL) {
            active_first_ = 21; /* not tried on a PAL camera */
            active_lines_ = 288;
            picture_at_ = 62;
            field_short_ = 312;
        } else if (std == Standard::NTSC) {
            active_first_ = 17; /* two more than the standard says: what small FPV cameras send */
            active_lines_ = 240;
            picture_at_ = 59;
            field_short_ = 262;
        } else {
            field_short_ = 0;
            coasted_ = 0;
        }
        hold_ = (std != Standard::None) && lock >= 50;

        if (std != Standard::None) {
            bad_fields_ = 0;
        } else if (++bad_fields_ >= 24) {
            /* Nothing that looks like a field for 0.4 s: try the other way up. */
            bad_fields_ = 0;
            if (polarity_ == Polarity::Auto) inverted_ = !inverted_;
        }

        last_lines_ = lines;
        vline_ = carry;
        field_good_ = 0;
        row_ = 0;
        row_acc_ = 0;
        layout_ = layout_wanted_;
        if (layout_ == Layout::Small) {
            height_ = kHeight;
            drawing_ = sink.begin_field();
        } else {
            height_ = kWideHeight;
            odd_ = !odd_;
            drawing_ = true;
        }
        return done;
    }
};

} /* namespace fpv */

#endif /* __FPV_VIDEO_H__ */
