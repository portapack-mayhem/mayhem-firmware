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

/* Fine tuning and gain that look after themselves, for the FPV Video app.
 * Both are fed the figures the M4 sends with every picture and say what to
 * set. Plain C++ with no firmware headers, so that the same file runs
 * against recordings on a PC. */

#ifndef __FPV_AUTO_H__
#define __FPV_AUTO_H__

#include <cstdint>

#ifndef FPV_CODE
#define FPV_CODE /* see fpv_colour.hpp */
#endif

namespace fpv {

/* Fine tuning. The decoder reads frequencies up to 5 MHz either side of the
 * tuned one, and a picture swings about 5.3 MHz from sync tip to white: with
 * the middle of that swing on the tuned frequency there is 2.3 MHz to spare
 * at both ends, and with it half a megahertz off the whites begin to come
 * out black. A channel's frequency is the transmitter's carrier, which is
 * near the middle but not on it, and transmitters are not exact either.
 * The M4 says where the middle is, from the levels of the sync tip and the
 * back porch, which do not change with the picture. */
class AutoTune {
   public:
    static constexpr int32_t kDeadband = 120;  /* kHz: closer than this is left alone */
    static constexpr int32_t kStepFirst = 500; /* the most at once before a step has been seen to work */
    static constexpr int32_t kStepMost = 2000; /* and after */
    static constexpr int32_t kFineMost = 3000; /* the furthest from the set frequency */
    static constexpr uint8_t kAverage = 8;     /* sets of figures to one reading: a quarter of a second; two readings to a step */
    static constexpr uint8_t kSettle = 4;      /* sets of figures left out after a step */
    static constexpr uint8_t kLostMost = 30;   /* without a picture after a step: take it back */

    /* A new frequency was set: start from it, and from knowing nothing of
     * the transmitter there. Which way it has its sync was learnt from the
     * last one, and the two need not agree. */
    FPV_CODE void reset() {
        sense_ = 1;
        known_ = false;
        fine_ = 0;
        pending_ = 0;
        stepped_ = 0;
        lost_ = 0;
        sum_ = 0;
        n_ = 0;
        wait_ = kSettle;
    }

    /* How far to tune from the set frequency, kHz. */
    int32_t fine_khz() const { return fine_; }

    /* One set of figures. locked: there is a picture; mid_khz: the middle of
     * its swing against the tuned frequency, sync counted as the low end.
     * True when fine_khz() has changed. */
    FPV_CODE bool update(const bool locked, const int32_t mid_khz) {
        if (wait_) {
            wait_--;
            return false;
        }
        if (!locked) {
            sum_ = 0;
            n_ = 0;
            /* The picture went with the last step and has not come back:
             * that step is undone. */
            if (stepped_ && ++lost_ >= kLostMost) {
                fine_ -= sense_ * stepped_;
                stepped_ = 0;
                lost_ = 0;
                wait_ = kSettle;
                return true;
            }
            return false;
        }
        lost_ = 0;
        sum_ += mid_khz;
        if (++n_ < kAverage) return false;
        const int32_t err = sum_ / kAverage;
        sum_ = 0;
        n_ = 0;

        /* Which way is up? Sync is the low end of the signal on the air, so
         * a middle that reads high wants a higher frequency, on a receiver
         * that mirrors the band as well: the decoder has turned the signal
         * over by then. Should a transmitter have it the other way round,
         * the first step makes the reading worse instead of better, and the
         * sense is turned. Until a step has been seen to work, steps are
         * small enough for the picture to survive a wrong one. */
        if (stepped_) {
            const int32_t moved = err - before_;
            const int32_t size = moved < 0 ? -moved : moved;
            const int32_t asked = stepped_ < 0 ? -stepped_ : stepped_;
            if (size * 2 > asked) {
                if ((moved > 0) == (stepped_ > 0)) sense_ = -sense_;
                known_ = true;
            }
            stepped_ = 0;
            pending_ = 0;
        }

        /* Two readings one after the other have to say the same: one alone
         * can be a moment's disturbance. The smaller of them is believed. */
        const bool off = err >= kDeadband || err <= -kDeadband;
        const bool agreed = off && pending_ != 0 && (pending_ > 0) == (err > 0);
        const int32_t first = pending_;
        pending_ = off ? err : 0;
        if (!agreed) return false;
        pending_ = 0;
        if ((first < 0 ? -first : first) < (err < 0 ? -err : err)) return step_by(first);
        return step_by(err);
    }

   private:
    FPV_CODE bool step_by(const int32_t err) {
        const int32_t most = known_ ? kStepMost : kStepFirst;
        const int32_t step = err > most ? most : err < -most ? -most
                                                             : err;
        int32_t fine = fine_ + sense_ * step;
        fine = fine > kFineMost ? kFineMost : fine < -kFineMost ? -kFineMost
                                                                : fine;
        if (fine == fine_) return false;
        stepped_ = (fine - fine_) * sense_;
        before_ = err;
        fine_ = fine;
        wait_ = kSettle;
        return true;
    }

    int32_t fine_{0};
    int32_t sum_{0};
    int32_t pending_{0}; /* a reading outside the dead band, waiting for the next to agree */
    int32_t before_{0};  /* the reading the last step was taken on */
    int32_t stepped_{0}; /* what that step should take off the reading; 0: nothing to check */
    int8_t sense_{1};
    bool known_{false};
    uint8_t n_{0};
    uint8_t wait_{kSettle};
    uint8_t lost_{0};
};

/* Gain. The samples are 8 bits: too little gain and the signal is a few
 * coarse steps, too much and it is cut off at the top. An FM signal has one
 * size all the time, so its mean power says where it stands. Only the last
 * amplifier (VGA, 2 dB steps) is moved: the first ones set the noise and
 * stay where the user put them. */
class AutoGain {
   public:
    /* Mean I^2 + Q^2, times 16 as the M4 sends it, of a signal 60 high of the
     * 127 there are: room above for the reflections that add to it. */
    static constexpr uint32_t kTarget = 60 * 60 * 16;
    static constexpr int32_t kVgaMost = 62;
    static constexpr uint8_t kAverage = 8;
    static constexpr uint8_t kSettle = 3;

    FPV_CODE void reset() {
        sum_ = 0;
        n_ = 0;
        wait_ = kSettle;
    }

    /* One set of figures: the VGA gain to have, dB. Left alone while the
     * signal is 40 to 90 high (3.5 dB either side of the aim: it comes and
     * goes by that much as a drone moves), else brought to within 1 dB of
     * the aim, 16 dB at once at most. */
    FPV_CODE int32_t update(const uint32_t power, const int32_t vga) {
        if (wait_) {
            wait_--;
            return vga;
        }
        sum_ += power;
        if (++n_ < kAverage) return vga;
        uint32_t p = sum_ / kAverage;
        sum_ = 0;
        n_ = 0;

        int32_t steps = 0;
        if (p > kTarget * 9 / 4) { /* 90 high */
            while (p > kTarget * 5 / 4 && steps > -8) {
                p = p / 1000 * 631 + p % 1000 * 631 / 1000; /* 2 dB less */
                steps--;
            }
        } else if (p < kTarget * 4 / 9) { /* 40 high */
            while (p < kTarget * 4 / 5 && steps < 8) {
                p = p / 1000 * 1585 + p % 1000 * 1585 / 1000 + 1;
                steps++;
            }
        }
        int32_t want = (vga & ~1) + 2 * steps;
        want = want > kVgaMost ? kVgaMost : want < 0 ? 0
                                                     : want;
        if (want != vga) wait_ = kSettle;
        return want;
    }

   private:
    uint32_t sum_{0};
    uint8_t n_{0};
    uint8_t wait_{kSettle};
};

}  // namespace fpv

#endif /* __FPV_AUTO_H__ */
