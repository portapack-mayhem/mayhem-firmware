/*
 * tx_guard - decides whether Satellite TX may key up.
 *
 * What it checks, in order:
 *   - deny list (satellite, GNSS, distress, aero bands) - always wins
 *   - the whole signal, not just the centre, sits inside a band of the region,
 *     over all of its Doppler walk
 *   - bandwidth class of the region, where there is one
 *   - length of one transmission (60 s, 1 s in the US/CA 433 MHz rows;
 *     continuous TX up to 15 min, in a lab region only)
 *   - duty cycle per hour and the silent period after a burst
 *
 * This is here to stop mistakes, not to stop anybody who edits the source.
 * No Mayhem includes, so it also builds on a PC.
 *
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#ifndef SATELLITE_TX_TX_GUARD_HPP
#define SATELLITE_TX_TX_GUARD_HPP

#include "tx_regions.hpp"

#include <cstdint>

namespace ui::external_app::satellite_tx::guard {

enum class Verdict : uint8_t {
    Allowed = 0,
    BadRegion,
    Denied,
    OutOfBand,
    TooWide,
    TooLong,
    DutyCycle,
    Wait,  // silent period or duty-cycle window: try again later
};

// Highest TX VGA gain for the region. Antenna regions: ERP limit (1 mW at most)
// minus the worst-case HackRF output with the amp off (+4 dBm at 47 dB), minus
// 6 dB of margin. Only lab regions may use the amp.
constexpr uint8_t tx_gain_cap_db(uint8_t region_index) {
    return region_index < region_count ? regions[region_index].tx_gain_cap_db : 0;
}
inline constexpr uint32_t airtime_cap_ms = 60000;
inline constexpr uint32_t continuous_cap_ms = 900000;
inline constexpr uint32_t duty_window_ms = 3600000;

// 64-bit on purpose: freq - bw/2 must not wrap for silly inputs.
constexpr int64_t hz(uint32_t khz) {
    return (int64_t)khz * 1000;
}

struct Span {
    int64_t lo;
    int64_t hi;
};

constexpr Span span_of(int64_t freq_hz, uint32_t bw_hz) {
    return {freq_hz - (int64_t)(bw_hz / 2), freq_hz + (int64_t)(bw_hz / 2)};
}

constexpr Verdict check_frequency(int64_t freq_hz, uint32_t bw_hz, uint8_t region_index) {
    if (region_index >= region_count) return Verdict::BadRegion;
    const Region& region = regions[region_index];
    const Span s = span_of(freq_hz, bw_hz);

    for (uint8_t i = 0; i < deny_count; i++)
        if (s.lo <= hz(deny_list[i].hi_khz) && s.hi >= hz(deny_list[i].lo_khz))
            return Verdict::Denied;

    if (s.lo < hz(region.band.lo_khz) || s.hi > hz(region.band.hi_khz)) return Verdict::OutOfBand;

    if (region.max_bw_hz != 0 && bw_hz > region.max_bw_hz) return Verdict::TooWide;
    return Verdict::Allowed;
}

// Doppler: the carrier starts offset_hz away and walks drift_hz_s x airtime
// during the burst. The walk plus the signal is checked as one wide signal,
// so the deny list and the band edges see both ends; a bandwidth class
// counts the walk too.
struct Sweep {
    int64_t freq_hz;  // middle of the walk
    uint32_t bw_hz;
};

constexpr Sweep sweep(int64_t freq_hz, uint32_t bw_hz, int32_t offset_hz, int32_t drift_hz_s, uint32_t airtime_ms) {
    // a burst over the cap is refused anyway; this keeps the walk in 32 bits
    const int32_t walk = drift_hz_s * (int32_t)(airtime_ms < airtime_cap_ms ? airtime_ms : airtime_cap_ms) / 1000;
    // an odd walk loses half a hertz on each side when halved: give 1 back
    const uint32_t width = (uint32_t)(walk < 0 ? -walk : walk) + ((walk & 1) ? 2 : 0);
    return {freq_hz + offset_hz + walk / 2, bw_hz + width};
}

// Pulls a frequency to the nearest spot where the signal fits in the region.
// If the signal is wider than the band there is nothing to pull to, and
// the frequency comes back untouched (check_frequency will then refuse it).
constexpr int64_t clamp_to_region(int64_t freq_hz, uint32_t bw_hz, uint8_t region_index) {
    if (region_index >= region_count) return freq_hz;
    const Region& region = regions[region_index];
    const int64_t half = bw_hz / 2;
    const int64_t lo = hz(region.band.lo_khz) + half;
    const int64_t hi = hz(region.band.hi_khz) - half;
    if (lo > hi) return freq_hz;
    return freq_hz < lo ? lo : (freq_hz > hi ? hi : freq_hz);
}

// Same, but on a 5 kHz grid: the clamp can leave the frequency at something
// like 434.789750 MHz, which nobody wants to type into a receiver. 5 kHz and
// not 12.5 kHz, because 433.920 is not on the 12.5 kHz raster.
inline constexpr int64_t channel_step_hz = 5000;

constexpr int64_t snap_to_region(int64_t freq_hz, uint32_t bw_hz, uint8_t region_index) {
    const int64_t f = clamp_to_region(freq_hz, bw_hz, region_index);
    const int64_t down = (f / channel_step_hz) * channel_step_hz;
    const int64_t up = down + channel_step_hz;
    const bool down_ok = check_frequency(down, bw_hz, region_index) == Verdict::Allowed;
    const bool up_ok = check_frequency(up, bw_hz, region_index) == Verdict::Allowed;
    if (down_ok && (!up_ok || f - down <= up - f)) return down;
    if (up_ok) return up;
    return f;  // band narrower than the grid step: keep the off-grid point
}

// ms of airtime per hour, 0 = unlimited
constexpr uint32_t duty_budget_ms(uint8_t region_index) {
    if (region_index >= region_count) return 0;
    return (duty_window_ms / 100) * regions[region_index].duty_pct;
}

constexpr uint32_t max_tx_ms(uint8_t region_index) {
    if (region_index >= region_count || regions[region_index].max_tx_ms == 0) return airtime_cap_ms;
    return regions[region_index].max_tx_ms;
}

// The app stops the radio itself this long after the burst should have
// ended, in case the baseband's "done" message never arrives.
constexpr uint32_t tx_timeout_margin_ms = 500;

constexpr bool tx_overdue(uint32_t now_ms, uint32_t start_ms, uint32_t airtime_ms) {
    return (uint32_t)(now_ms - start_ms) >= airtime_ms + tx_timeout_margin_ms;
}

// The baseband answers a setup it takes with a TXProgress from its first
// buffer. No answer for a second: it refused, and the radio would only
// carry silence until the timeout above (15 min in continuous TX).
inline constexpr uint32_t tx_answer_ms = 1000;
constexpr bool tx_unanswered(uint32_t now_ms, uint32_t start_ms, bool answered) {
    return !answered && (uint32_t)(now_ms - start_ms) >= tx_answer_ms;
}

// Required silence after a burst. The rules say "30 times the duration of
// the transmission" without saying which one, so take the longer of the two.
constexpr uint32_t gap_ms(uint8_t region_index, uint32_t last_airtime_ms, uint32_t next_airtime_ms) {
    if (region_index >= region_count) return 0;
    const Region& r = regions[region_index];
    const uint32_t longest = last_airtime_ms > next_airtime_ms ? last_airtime_ms : next_airtime_ms;
    const uint32_t by_factor = (uint32_t)r.gap_factor * longest;
    return by_factor > r.min_gap_ms ? by_factor : r.min_gap_ms;
}

// Bookkeeping for the duty cycle and the silent period.
// Known shortcuts: the hour is a fixed window that starts with the first
// burst (not a sliding one), and all of this is forgotten when the app
// closes.
struct TxAccount {
    uint32_t window_start_ms{0};
    uint32_t used_ms{0};
    bool started{false};

    uint32_t last_start_ms{0};
    uint32_t last_airtime_ms{0};
    uint8_t last_region{0};
    bool has_last{false};

    // how long to wait before a burst of airtime_ms may start; 0 = go
    constexpr uint32_t wait_ms(uint32_t now_ms, uint32_t airtime_ms, uint8_t region_index) {
        uint32_t wait = 0;

        const uint32_t budget = duty_budget_ms(region_index);
        if (started && (uint32_t)(now_ms - window_start_ms) >= duty_window_ms) {
            started = false;
            used_ms = 0;
        }
        if (budget != 0 && started && used_ms + airtime_ms > budget)
            wait = duty_window_ms - (uint32_t)(now_ms - window_start_ms);

        // The silence is owed by the last burst, so its region sets the gap
        // even after a switch to a region with no such rule.
        if (has_last) {
            const uint32_t since_start = (uint32_t)(now_ms - last_start_ms);
            const uint32_t gap = gap_ms(last_region, last_airtime_ms, airtime_ms);
            uint32_t gap_wait = 0;
            if (since_start < last_airtime_ms)  // asked during the transmission
                gap_wait = (last_airtime_ms - since_start) + gap;
            else if (since_start - last_airtime_ms < gap)
                gap_wait = gap - (since_start - last_airtime_ms);
            if (gap_wait > wait) wait = gap_wait;
        }
        return wait;
    }

    // The TX ended (STOP, a region change, the end): only the time on air
    // counts, for the gap and the hourly budget.
    constexpr void end(uint32_t now_ms) {
        const uint32_t on_air = (uint32_t)(now_ms - last_start_ms);
        if (!has_last || on_air >= last_airtime_ms) return;
        const uint32_t unused = last_airtime_ms - on_air;
        used_ms = used_ms > unused ? used_ms - unused : 0;
        last_airtime_ms = on_air;
    }

    constexpr void add(uint32_t now_ms, uint32_t airtime_ms, uint8_t region_index) {
        if (!started) {
            started = true;
            window_start_ms = now_ms;
            used_ms = 0;
        }
        used_ms += airtime_ms;
        last_start_ms = now_ms;
        last_airtime_ms = airtime_ms;
        last_region = region_index;
        has_last = true;
    }
};

// Continuous TX is for the bench: only a lab region allows it, and then
// for 15 minutes.
constexpr Verdict check_tx(
    int64_t freq_hz,
    uint32_t bw_hz,
    uint8_t region_index,
    uint32_t airtime_ms,
    bool continuous = false) {
    const Verdict v = check_frequency(freq_hz, bw_hz, region_index);
    if (v != Verdict::Allowed) return v;
    if (continuous && !regions[region_index].lab) return Verdict::TooLong;
    if (airtime_ms > (continuous ? continuous_cap_ms : max_tx_ms(region_index))) return Verdict::TooLong;
    const uint32_t budget = duty_budget_ms(region_index);
    if (budget != 0 && airtime_ms > budget) return Verdict::DutyCycle;
    return Verdict::Allowed;
}

}  // namespace ui::external_app::satellite_tx::guard

#endif  // SATELLITE_TX_TX_GUARD_HPP
