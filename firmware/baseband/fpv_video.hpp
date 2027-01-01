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

/* Analog FM video (5.8 GHz FPV) to a small picture, in black and white or
 * (NTSC) in colour, cheap enough for the M4 at 20 MS/s (10 cycles a sample).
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
 * Colour is on the same signal at 3.58 MHz, which the values above are made
 * not to see. It is read a second time from the samples themselves, which
 * stay where they arrived for two more buffers: the single steps between
 * every second sample (0.1 us, 2 dB down at 3.58 MHz) against a table of
 * that frequency counted from the line's sync edge. Eight samples give one
 * cell of colour, 36 cells a line; the burst after the sync pulse, read the
 * same way, says which way the table's phase lies on this line and how strong
 * full colour is. That is 310 samples looked up for a line, where the grey
 * picture needs all 636, and it is done only for every second line of the
 * picture, only on lines that are not being drawn, and a few cells at a
 * time in what is left of each call's time: the eye does not miss what is
 * left out. See chroma_ask() and chroma_step().
 *
 * Plain C++, no firmware headers: the same file builds on a PC, to run
 * recordings through it. */

#ifndef __FPV_VIDEO_H__
#define __FPV_VIDEO_H__

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "fpv_colour.hpp"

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

/* One row of colour cells for two lines of the picture; for four where
 * memory is short (a HackRF One's M4 has 88 kB). */
#ifndef FPV_CHROMA_LINE_SHIFT
#define FPV_CHROMA_LINE_SHIFT 1
#endif
constexpr uint32_t kChromaShift = FPV_CHROMA_LINE_SHIFT;
constexpr size_t kChromaLines = 240 >> kChromaShift;

/* What a row can need: its pixels, then its colour. */
constexpr size_t kRowBytes = kWideWidth + kChromaBytes;

/* With the picture's number, when the row's colour is to be used. */
constexpr uint8_t kRowColour = 0x80;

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
    uint8_t colour{0};        // how much of the colour is shown, percent: 100 on a clean signal, 0 with no burst or in noise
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
        build_taps();
        memset(chroma_, 0, sizeof(chroma_));
    }

    void set_polarity(const Polarity p) {
        polarity_ = p;
        if (p != Polarity::Auto) inverted_ = (p == Polarity::Inverted);
    }

    /* From the next field on. */
    void set_layout(const Layout layout) { layout_wanted_ = layout; }

    /* From the next field on, and only while the signal is NTSC. */
    void set_colour(const bool on) { colour_wanted_ = on; }

    const Status& status() const { return status_; }

    /* A clock and a budget, both in the clock's units (CPU cycles on the M4).
     * Lines are not all the same work, and a sample buffer holds now one, now
     * two of them; whatever is not started within `budget` of feed() being
     * called waits for the next call, so that no call runs much longer than
     * the average. The wide picture has its own budget: its rows cost more.
     * Colour is read after the lines, a piece at a time (the burst, then
     * each cell), and no piece is started later than `budget_colour`: what
     * is left waits for the next call, or is dropped when its samples are
     * gone, and those cells keep the colour they had.
     * Without a clock every line is decoded as soon as it is in. */
    void set_budget(uint32_t (*const clock)(), const uint32_t budget, const uint32_t budget_wide, const uint32_t budget_colour) {
        clock_ = clock;
        budget_ = budget;
        budget_wide_ = budget_wide;
        budget_colour_ = budget_colour;
    }

    /* Samples were lost: those of the next feed() do not follow on those of
     * the last. The samples kept for colour are let go, since they are no
     * longer where they are counted to be (and the oldest of them is being
     * written over), and with them the colour of the lines that are waiting
     * or were cut in two; those cells keep the colour they had. The lines
     * themselves find their place again as after any other disturbance. */
    void gap() {
        blocks_[0].count = 0;
        blocks_[1].count = 0;
        jobs_ = 0;
        gap_fill_ = static_cast<int32_t>(fill_);
    }

    /* samples: I, Q, I, Q ... signed bytes, `count` of them complex, a
     * multiple of 4, at most 2048. For colour they must stay readable, where
     * they are, until two more calls have returned (the M4's sample buffers
     * do: four of them are filled in turn). The rows leave through `sink`:
     *   bool begin_field()        is the field that starts now to be drawn?
     *                             (asked for the small picture only)
     *   uint8_t* claim()          kRowBytes bytes on a word boundary for the
     *                             next row, or nullptr: that row is left out
     *   void commit(uint8_t row, uint8_t kind)
     *                             the claimed row is written; row 0 is the top.
     *                             kind: the Layout, plus kRowColour when the
     *                             kChromaCells bytes after the pixels count
     * True when a field that was drawn from its first line has just ended. */
    template <class Sink>
    bool feed(const void* const samples, const size_t count, Sink& sink) {
        const uint32_t t0 = clock_ ? clock_() : 0;
        t0_ = t0;
        const size_t values = count / 4;
        blocks_[2] = blocks_[1];
        blocks_[1] = blocks_[0];
        blocks_[0] = {static_cast<const sample_t*>(samples), sample_count_, static_cast<uint32_t>(count)};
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
                gap_fill_ = gap_fill_ > drop ? gap_fill_ - drop : 0;
            }
        }
        lum_first_ = (sample_count_ >> 2) - static_cast<uint32_t>(fill_);
        sample_count_ += static_cast<uint32_t>(count);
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
        while (jobs_ && (!clock_ || clock_() - t0 <= budget_colour_)) {
            if (!chroma_step(job_[0])) {
                job_[0] = job_[1];
                jobs_--;
            }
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
    uint32_t budget_colour_{0};
    uint32_t t0_{0};   /* the clock when this feed() began */
    bool hold_{false}; /* keep a row whose line has no pulse */

    /* Colour. A step is the turn of the phase from one sample to the next:
     * 0.05 us. Every sample is looked at, though the colour alone would be
     * content with every second one: a transmitter that carries sound sends
     * it on a carrier at 6.5 or 6.0 MHz, two or three times the size of the
     * burst, and at every second sample 6.5 MHz cannot be told from 3.5.
     * The sums are also made blind to those two: see store_taps(). Value V
     * of lum_ ends on sample 4V. */
    static constexpr size_t kBurstTaps = 28;   /* 5 cycles of the burst's 9 */
    static constexpr uint32_t kBurstAt = 119;  /* its first sample, from the sync edge */
    static constexpr size_t kCellTaps = 10;    /* 1.8 cycles, in the middle of a cell */
    static constexpr uint32_t kCellMiddle = 9; /* first sample of those, within the cell's 28 */
    static constexpr int32_t kTapScale = 127;

    struct Block {
        const sample_t* p;
        uint32_t first; /* number of its first sample, counted from the start */
        uint32_t count;
    };
    Block blocks_[3]{}; /* this call's samples and those of the two before */
    uint32_t sample_count_{0};
    uint32_t lum_first_{0}; /* number of the value in lum_[0] */
    int32_t gap_fill_{0};   /* values in lum_ below this are from before samples were lost: see gap() */

    uint32_t taps_burst_[kBurstTaps]; /* cos in the low half, sin in the high */
    uint32_t taps_cell_[kChromaCells * kCellTaps];
    float gain_u_{0.0f}, gain_v_{0.0f};
    float burst_per_depth_{0.0f}; /* what a burst of the usual size sums to, for a sync pulse 1 deep */
    alignas(4) int8_t chroma_[kChromaLines][kChromaBytes];

    float burst_usual_{0.0f}; /* the burst's size, squared: the last field's mean */
    float burst_sum_{0.0f};   /* this field's */
    float burst_off_{0.0f};   /* and how far its lines were from the last mean */
    float strength_{1.0f};    /* 1: full colour; less in noise */

    bool colour_{false};
    bool colour_wanted_{false};
    /* The lines whose colour is being read, the older first. */
    struct Job {
        uint32_t burst;   /* the burst's first sample */
        uint32_t first;   /* the first cell's */
        uint32_t flat[2]; /* a bit for each cell that lies on even grey */
        int32_t depth;    /* of the sync pulse, when the line was placed */
        int32_t uc, us, vc, vs;
        int8_t* cells;
        int8_t u, v;   /* of the cell before */
        uint8_t next;  /* cell; kBurstNext: the burst is still to be read */
        bool backward; /* from the line's end to its start */
    };
    static constexpr uint32_t kCellsAtOnce = 4;
    static constexpr uint8_t kBurstNext = 0xff;
    Job job_[2]{};
    uint8_t jobs_{0};
    uint8_t asked_{0};

    bool chroma_blank_{true};
    /* Which lines of chroma_ hold this signal's colour. Giving the colour up
     * clears these and not the store: 8.6 kB set to zero in one go is more
     * than two buffers' time, and the samples of those are then lost. */
    alignas(4) uint8_t chroma_live_[kChromaLines]{};
    uint8_t ntsc_missed_{0}; /* fields in a row not counted as NTSC */

    void chroma_forget() {
        for (auto& live : chroma_live_) live = 0;
        chroma_blank_ = true;
    }

    /* Finding which way up the signal is: see end_field(). */
    static constexpr uint8_t kLockGood = 80;
    static constexpr uint8_t kPoorFields = 60;
    static constexpr uint16_t kUnproven = 300;
    uint8_t poor_fields_{0};
    uint16_t poor_sum_{0};
    uint16_t since_good_{0xFFFF}; /* fields since one with its lines in place */
    uint8_t other_lock_{0};       /* what the other way gave when it was tried; 0: not known */
    bool trying_{false};          /* the other way is being tried now */
    bool measured_{false};        /* burst_usual_ is of this signal */
    uint16_t chroma_tried_{0};    /* this field */
    uint16_t chroma_found_{0};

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
                        uint8_t kind = static_cast<uint8_t>(layout_);
                        const uint32_t cells = static_cast<uint32_t>(vline_ - active_first_) >> kChromaShift;
                        if (colour_ && cells < kChromaLines && chroma_live_[cells]) {
                            const word_t* from = reinterpret_cast<const word_t*>(chroma_[cells]);
                            word_t* to = reinterpret_cast<word_t*>(out + kWideWidth);
                            for (size_t n = kChromaBytes / 4; n; n--) *to++ = *from++;
                            kind |= kRowColour;
                        }
                        sink.commit(static_cast<uint8_t>(row_), kind);
                    }
                }
                row_++;
            }
        }

        /* Colour: one row of cells for every two lines of the picture (or
         * four), from a line of it that is not being drawn. Of the small
         * picture those are the fields left out: the first line of each two.
         * Of the wide one each field draws every second line, and any of the
         * others will do: there is not the time for all of them, and which
         * ones get it changes from field to field. */
        if (colour_ && placed && vline_ >= active_first_) {
            const uint32_t active = vline_ - active_first_;
            const uint32_t cells = active >> kChromaShift;
            bool wanted;
            if (layout_ == Layout::Small)
                wanted = !drawing_ && (active & ((1u << kChromaShift) - 1)) == 0;
            else
                wanted = ((active & 1) != 0) != odd_;
            if (wanted && cells < kChromaLines && jobs_ < 2) chroma_ask((pos_q8_ + 128) >> 8, chroma_[cells]);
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
    static constexpr int32_t kWideLead = kChromaLead; /* kWideStepQ16: 250 / 304 */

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

    /* The table: for every step that is read, the subcarrier's cosine and
     * sine at that step, counted from the line's sync edge. One sample turns
     * it by 3.579545 MHz / 20 MHz of a turn. */
    void build_taps() {
        constexpr float kCos = 0.43158499f, kSin = 0.90207228f;
        constexpr uint32_t kPitch = 4 * kCellValues; /* samples from cell to cell */
        float c = 1.0f, s = 0.0f;
        float wc[kBurstTaps], ws[kBurstTaps];
        float gain_burst = 0.0f, gain_cells = 0.0f;
        const uint32_t first_cell = 4 * (59 - kChromaLead) + kCellMiddle; /* NTSC: picture_at_ */
        const uint32_t end = first_cell + kPitch * (kChromaCells - 1) + kCellTaps;
        for (uint32_t k = 0; k < end; k++) {
            if (k >= kBurstAt && k < kBurstAt + kBurstTaps) {
                wc[k - kBurstAt] = c;
                ws[k - kBurstAt] = s;
                if (k == kBurstAt + kBurstTaps - 1) gain_burst = store_taps(taps_burst_, wc, ws, kBurstTaps);
            }
            if (k >= first_cell) {
                const uint32_t in = (k - first_cell) % kPitch;
                if (in < kCellTaps) {
                    wc[in] = c;
                    ws[in] = s;
                    if (in == kCellTaps - 1) gain_cells += store_taps(&taps_cell_[((k - first_cell) / kPitch) * kCellTaps], wc, ws, kCellTaps);
                }
            }
            const float n = c * kCos - s * kSin;
            s = s * kCos + c * kSin;
            c = n;
        }
        /* The burst is 20 of the 100 units from black to white, and lies
         * along -U. A cell's sum, turned back by the burst's and divided by
         * its size, times this, is U or V in 128ths of that range; times
         * 2^20, to keep it in whole numbers. */
        const float scale = 128.0f * 0.2f * 1048576.0f * gain_burst / (gain_cells / static_cast<float>(kChromaCells));
        gain_u_ = -scale;
        gain_v_ = scale;
        /* The burst is half as large as the sync pulse is deep. A step is a
         * sixth of the time a grey value is taken over, and a wave at the
         * burst's frequency shows in it 0.533 / 6.75 of its size; a little
         * more is found on real signals. */
        burst_per_depth_ = 0.085f * gain_burst;
    }

    /* Returns what a wave of size 1 at the table's frequency sums to.
     *   A sum must not see three things: the level the colour rides on (the
     * grey itself), and the sound carriers at 6.5 and 6.0 MHz. What the taps
     * have in common with those five shapes (a level, and a cosine and a sine
     * for each carrier) is taken out of them: least squares, five unknowns. */
    static float store_taps(uint32_t* const taps, float* const wc, float* const ws, const size_t n) {
        constexpr size_t kBlind = 5;
        static constexpr float kTurn[2][2] = {{-0.45399050f, 0.89100652f}, {-0.30901699f, 0.95105652f}}; /* a sample's, at 6.5 and 6.0 MHz */
        float g[kBlind][kBlind + 2] = {};
        float b[kBlind];
        float e[2][2];
        const auto shapes = [&b, &e](const bool restart) {
            b[0] = 1.0f;
            for (size_t f = 0; f < 2; f++) {
                if (restart) {
                    e[f][0] = 1.0f;
                    e[f][1] = 0.0f;
                }
                b[1 + 2 * f] = e[f][0];
                b[2 + 2 * f] = e[f][1];
                const float turned = e[f][0] * kTurn[f][0] - e[f][1] * kTurn[f][1];
                e[f][1] = e[f][1] * kTurn[f][0] + e[f][0] * kTurn[f][1];
                e[f][0] = turned;
            }
        };
        for (size_t k = 0; k < n; k++) {
            shapes(k == 0);
            for (size_t i = 0; i < kBlind; i++) {
                for (size_t j = 0; j < kBlind; j++) g[i][j] += b[i] * b[j];
                g[i][kBlind] += b[i] * wc[k];
                g[i][kBlind + 1] += b[i] * ws[k];
            }
        }
        for (size_t i = 0; i < kBlind; i++) {
            const float d = 1.0f / g[i][i];
            for (size_t j = 0; j < kBlind + 2; j++) g[i][j] *= d;
            for (size_t r = 0; r < kBlind; r++) {
                if (r == i) continue;
                const float f = g[r][i];
                for (size_t j = 0; j < kBlind + 2; j++) g[r][j] -= f * g[i][j];
            }
        }
        for (size_t k = 0; k < n; k++) {
            shapes(k == 0);
            for (size_t i = 0; i < kBlind; i++) {
                wc[k] -= g[i][kBlind] * b[i];
                ws[k] -= g[i][kBlind + 1] * b[i];
            }
        }
        int32_t sc = 0, ss = 0, power = 0;
        int16_t c[kBurstTaps], s[kBurstTaps];
        for (size_t k = 0; k < n; k++) {
            const float fc = wc[k] * kTapScale, fs = ws[k] * kTapScale;
            c[k] = static_cast<int16_t>(fc < 0 ? fc - 0.5f : fc + 0.5f);
            s[k] = static_cast<int16_t>(fs < 0 ? fs - 0.5f : fs + 0.5f);
            sc += c[k];
            ss += s[k];
        }
        c[n / 2] = static_cast<int16_t>(c[n / 2] - sc); /* what the rounding left */
        s[n / 2] = static_cast<int16_t>(s[n / 2] - ss);
        for (size_t k = 0; k < n; k++) {
            power += c[k] * c[k] + s[k] * s[k];
            taps[k] = (static_cast<uint32_t>(static_cast<uint16_t>(s[k])) << 16) | static_cast<uint16_t>(c[k]);
        }
        return static_cast<float>(power) / (2.0f * kTapScale);
    }

    /* N steps from sample p on against N taps. */
    template <size_t N>
    __attribute__((always_inline)) inline void sum_steps(const sample_t* p, const uint32_t* taps, int32_t& c, int32_t& s) const {
        const uint8_t* const tab = phase_;
        uint32_t prev = tab[p[0] >> 1];
        int32_t ac = 0, as = 0;
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
        /* By hand, eight instructions a step and no loop: the compiler does
         * not use the multiply that takes a tap's upper half as it lies. Two
         * steps a turn, the second with the two registers the other way
         * round, so the phase a step ended on is never moved. */
        static_assert(N % 2 == 0, "two steps a turn");
        static_assert(sizeof(sample_t) == 2, "a sample is two bytes on");
        uint32_t next, w;
        // clang-format off
#define FPV_STEP(A, B)                    \
    "ldrh " A ", [%[p], #2]!\n"           \
    "ldr %[w], [%[taps]], #4\n"           \
    "lsr " A ", " A ", #1\n"              \
    "ldrb " A ", [%[tab], " A "]\n"       \
    "sub " B ", " A ", " B "\n"           \
    "sxtb " B ", " B "\n"                 \
    "smlabb %[ac], " B ", %[w], %[ac]\n"  \
    "smlabt %[as], " B ", %[w], %[as]\n"
        __asm__ volatile(".rept %c[n]\n"
                         FPV_STEP("%[next]", "%[prev]")
                         FPV_STEP("%[prev]", "%[next]")
                         ".endr\n"
                         : [p] "+r"(p), [taps] "+r"(taps), [prev] "+r"(prev), [ac] "+r"(ac), [as] "+r"(as), [next] "=&r"(next), [w] "=&r"(w)
                         : [tab] "r"(tab), [n] "i"(N / 2)
                         : "cc", "memory");
#undef FPV_STEP
        // clang-format on
#else
        for (size_t k = 0; k < N; k++) {
            const uint32_t phase = tab[p[k + 1] >> 1];
            const int32_t step = static_cast<int8_t>(phase - prev);
            prev = phase;
            const int32_t w = static_cast<int32_t>(taps[k]);
            ac += static_cast<int16_t>(step) * static_cast<int16_t>(w);
            as += static_cast<int16_t>(step) * (w >> 16);
        }
#endif
        c = ac;
        s = as;
    }

    /* N steps from sample number `first` on, wherever the samples are now.
     * False when they are gone, or not all in yet. */
    template <size_t N>
    bool steps(const uint32_t first, const uint32_t* const taps, int32_t& c, int32_t& s) const {
        for (size_t b = 0; b < 3; b++) {
            const Block& block = blocks_[b];
            const uint32_t at = first - block.first;
            if (at >= block.count) continue;
            if (at + N < block.count) {
                sum_steps<N>(block.p + at, taps, c, s);
                return true;
            }
            if (b == 0) return false;
            /* Across two buffers: put the samples side by side first. */
            sample_t both[N + 1];
            for (size_t k = 0; k <= N; k++) {
                const uint32_t i = at + static_cast<uint32_t>(k);
                both[k] = i < block.count ? block.p[i] : blocks_[b - 1].p[i - block.count];
            }
            sum_steps<N>(both, taps, c, s);
            return true;
        }
        return false;
    }

    /* Asks for the colour of the line whose sync edge is at lum_[at], into
     * `cells`. Only what needs the grey values is done here, while they are
     * in reach: colour needs its place in the line free of fine detail. An
     * edge or lettering inside a cell has 3.58 MHz of its own, and would show
     * as colour that is not there; such a cell takes the colour of the one
     * before it. Three of the cell's seven values are asked. */
    void chroma_ask(const int32_t at, int8_t* const cells) {
        /* A line that began before samples were lost is not where its sync
         * edge says. */
        if (at < gap_fill_) return;
        Job& job = job_[jobs_++];
        const uint32_t edge = 4 * (lum_first_ + static_cast<uint32_t>(at)); /* in samples */
        job.burst = edge + kBurstAt;
        job.first = edge + 4 * (picture_at_ - kChromaLead) + kCellMiddle;
        job.cells = cells;
        job.next = kBurstNext;
        /* A line that is not finished has its first cells renewed and not
         * its last: every other one starts from the end. */
        job.backward = (asked_++ & 1) != 0;
        job.u = 0;
        job.v = 0;
        const int32_t depth = porch_ / kPorchLen - tip_ / kSyncLen;
        job.depth = depth > 1 ? depth : 1; /* and 40 of the 100 units from black to white */
        const int16_t* grey = &lum_[at + picture_at_ - kChromaLead];
        for (size_t half = 0; half < 2; half++) {
            uint32_t flat = 0;
            for (size_t k = 0; k < kChromaCells / 2; k++) {
                const int32_t a = grey[0] - grey[3], b = grey[3] - grey[6];
                grey += kCellValues;
                if ((a < 0 ? -a : a) + (b < 0 ? -b : b) < depth) flat |= 1u << k;
            }
            job.flat[half] = flat;
        }
    }

    /* The next piece of a line's colour: its burst, or four cells. False when
     * the line is done with: finished, without a burst to speak of, or its
     * samples gone.
     *   The burst and each cell are summed against the table. The burst's
     * sum is where the table's phase lies on this line; a cell's sum, turned
     * back by it, has -U and V as its two parts. Dividing by the burst's size
     * makes full colour the same whatever the signal's deviation. Nothing
     * here depends on which way up the signal is read: a signal turned over
     * turns the burst over with it. */
    bool chroma_step(Job& job) {
        if (job.next == kBurstNext) {
            int32_t bc, bs;
            if (!steps<kBurstTaps>(job.burst, taps_burst_, bc, bs)) return false;
            chroma_tried_++;

            /* A burst of the usual size is 40 units peak to peak where the
             * sync pulse is 40 deep. Less than a third: none, or lost in
             * noise. */
            const float size2 = static_cast<float>(bc) * static_cast<float>(bc) + static_cast<float>(bs) * static_cast<float>(bs);
            const float usual = burst_per_depth_ * static_cast<float>(job.depth);
            if (size2 < usual * usual * 0.1f || size2 > usual * usual * 9.0f) return false;
            chroma_found_++;

            /* How steady the burst is from line to line says how much noise
             * the colour carries: see end_field(). */
            const float off = size2 - burst_usual_;
            burst_sum_ += size2;
            burst_off_ += off < 0 ? -off : off;
            if (strength_ <= 0.0f) return false;

            const float fu = strength_ * gain_u_ / size2, fv = strength_ * gain_v_ / size2;
            job.uc = static_cast<int32_t>(fu * static_cast<float>(bc));
            job.us = static_cast<int32_t>(fu * static_cast<float>(bs));
            job.vc = static_cast<int32_t>(-fv * static_cast<float>(bs));
            job.vs = static_cast<int32_t>(fv * static_cast<float>(bc));
            job.next = 0;
            /* Cells from before the colour was last given up are not this
             * signal's: the line starts from none. */
            const size_t line = static_cast<size_t>(job.cells - chroma_[0]) / kChromaBytes;
            if (!chroma_live_[line]) {
                word_t* to = reinterpret_cast<word_t*>(job.cells);
                for (size_t n = kChromaBytes / 4; n; n--) *to++ = 0;
                chroma_live_[line] = 1;
            }
            chroma_blank_ = false;
            return true;
        }

        /* Where the samples of these cells are. All in one buffer: read
         * where they lie; else cell by cell, which also looks across two. */
        const uint32_t from = job.next;
        const uint32_t low = job.backward ? kChromaCells - kCellsAtOnce - from : from;
        constexpr uint32_t kPitch = 4 * kCellValues; /* samples from cell to cell */
        const uint32_t first = job.first + kPitch * low;
        const sample_t* p = nullptr;
        for (size_t b = 0; b < 3; b++) {
            const uint32_t at = first - blocks_[b].first;
            if (at < blocks_[b].count) {
                if (at + kPitch * (kCellsAtOnce - 1) + kCellTaps < blocks_[b].count) p = blocks_[b].p + at;
                break;
            }
        }
        for (uint32_t n = 0; n < kCellsAtOnce; n++) {
            const uint32_t k = job.backward ? kChromaCells - 1 - (from + n) : from + n;
            const uint32_t* const taps = &taps_cell_[k * kCellTaps];
            int32_t cc, cs;
            if (p)
                sum_steps<kCellTaps>(p + kPitch * (k - low), taps, cc, cs);
            else if (!steps<kCellTaps>(job.first + kPitch * k, taps, cc, cs))
                return false;
            if (job.flat[k >= kChromaCells / 2] & (1u << (k % (kChromaCells / 2)))) {
                int32_t u = static_cast<int32_t>((static_cast<int64_t>(cc) * job.uc + static_cast<int64_t>(cs) * job.us) >> 20);
                int32_t v = static_cast<int32_t>((static_cast<int64_t>(cc) * job.vc + static_cast<int64_t>(cs) * job.vs) >> 20);
                u = u > 127 ? 127 : u < -127 ? -127
                                             : u;
                v = v > 127 ? 127 : v < -127 ? -127
                                             : v;
                job.u = static_cast<int8_t>(u);
                job.v = static_cast<int8_t>(v);
            }
            /* Half of what was there and half of what is: the noise of one
             * reading is plain to see, and colour may lag a frame. */
            int8_t* const cell = &job.cells[2 * k];
            cell[0] = static_cast<int8_t>((cell[0] + job.u) >> 1);
            cell[1] = static_cast<int8_t>((cell[1] + job.v) >> 1);
        }
        job.next = static_cast<uint8_t>(from + kCellsAtOnce);
        return job.next < kChromaCells;
    }

    static_assert(kChromaCells % kCellsAtOnce == 0, "a line's cells go in whole groups");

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
            if (polarity_ == Polarity::Auto) {
                inverted_ = !inverted_;
                /* Back from a try that found nothing: that is now known.
                 * With no try on, the signal has gone, and with it all
                 * that was known of either way. */
                other_lock_ = trying_ ? 1 : 0;
                trying_ = false;
                poor_fields_ = 0;
                poor_sum_ = 0;
            }
        }
        /* Fields are also counted in a picture read the wrong way up, out of
         * its bright parts, with about half of the lines in place. So when
         * no good field has been seen for five seconds, and a second's worth
         * of fields has been poor, the other way is tried once and the
         * better of the two kept. */
        if (polarity_ == Polarity::Auto) {
            if (std != Standard::None && lock >= kLockGood) {
                since_good_ = 0;
                poor_fields_ = 0;
                poor_sum_ = 0;
                other_lock_ = 0;
                trying_ = false;
            } else {
                if (since_good_ < 0xFFFF) since_good_++;
                if (std != Standard::None) poor_sum_ = static_cast<uint16_t>(poor_sum_ + lock);
                if (++poor_fields_ >= kPoorFields) {
                    if (poor_sum_ != 0) {
                        const uint8_t mean = poor_sum_ >= kPoorFields ? static_cast<uint8_t>(poor_sum_ / kPoorFields) : 1;
                        if (trying_) {
                            if (other_lock_ > mean) {
                                inverted_ = !inverted_;
                                other_lock_ = mean;
                            }
                            trying_ = false;
                        } else if (other_lock_ == 0 && since_good_ >= kUnproven) {
                            inverted_ = !inverted_;
                            other_lock_ = mean;
                            trying_ = true;
                        }
                    }
                    poor_fields_ = 0;
                    poor_sum_ = 0;
                }
            }
        }

        /* Colour. A field in which the burst was mostly missing (a camera
         * without colour, or a signal too weak for it) leaves the picture grey. */
        if (colour_) {
            if (chroma_tried_ >= 16) {
                /* Noise in the colour shows as coloured streaks, which look
                 * worse than the grey noise they sit on. The burst's size,
                 * squared, wanders from line to line by about 1.6 times the
                 * noise's share of it: up to a fifth, full colour; from a
                 * half on, none. */
                const bool found = chroma_found_ * 2u >= chroma_tried_;
                float strength = 0.0f;
                if (found && burst_sum_ > 0.0f) {
                    strength = (0.5f - burst_off_ / burst_sum_) * (1.0f / 0.3f);
                    if (strength > 1.0f) strength = 1.0f;
                    if (strength < 0.0f) strength = 0.0f;
                    burst_usual_ = burst_sum_ / static_cast<float>(chroma_found_);
                }
                /* The first field with a burst only measures it. A field
                 * without one counts as no colour, however many follow:
                 * a camera that goes over to black and white fades to
                 * grey, and what was learnt of its burst is kept for when
                 * it comes back. */
                if (found && !measured_) {
                    strength = strength_;
                    measured_ = true;
                }
                strength_ += (strength - strength_) * 0.25f;
                status_.colour = static_cast<uint8_t>(strength_ * 100.0f);
                if (strength_ < 0.02f && !chroma_blank_) chroma_forget();
            }
        } else {
            status_.colour = 0;
        }
        chroma_tried_ = 0;
        chroma_found_ = 0;
        burst_sum_ = 0.0f;
        burst_off_ = 0.0f;
        /* One field that is not counted as NTSC is not the end of the signal:
         * its colour stays for a fifth of a second. */
        if (std == Standard::NTSC)
            ntsc_missed_ = 0;
        else if (ntsc_missed_ < 255)
            ntsc_missed_++;
        const bool colour = colour_wanted_ && (std == Standard::NTSC || (colour_ && ntsc_missed_ < 12));
        if (colour != colour_) {
            if (!chroma_blank_) chroma_forget();
            colour_ = colour;
            jobs_ = 0;
            measured_ = false;
            strength_ = 0.0f;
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
