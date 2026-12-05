/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2020 euquiq
 * Copyright (C) 2023 gullradriel, Nilorea Studio Inc.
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

#include "ui_looking_glass_app.hpp"
#include "convert.hpp"
#include "file_reader.hpp"
#include "file.hpp"
#include "string_format.hpp"
#include "audio.hpp"
#include "file_path.hpp"
#include "event_m0.hpp"
#include "radio.hpp"

#include <algorithm>

using namespace portapack;

namespace ui {

namespace {

void insertion_sort_i16(int16_t* arr, uint8_t n) {
    for (uint8_t i = 1; i < n; i++) {
        const int16_t key = arr[i];
        int8_t j = static_cast<int8_t>(i) - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
}

std::string format_snr_db(int16_t snr_cdb) {
    const int32_t snr_db = (static_cast<int32_t>(snr_cdb) + 50) / 100;
    return "+" + to_string_dec_int(snr_db) + "dB";
}

}  // namespace

void GlassView::focus() {
    range_presets.focus();
}

GlassView::~GlassView() {
    sweep.stop();
    audio::output::stop();
    radio::set_fast_retune(false);
    receiver_model.set_sampling_rate(3072000);  // Just a hack to avoid hanging other apps
    receiver_model.disable();
    baseband::shutdown();
}

// Function to map the value from one range to another
int32_t GlassView::map(int32_t value, int32_t fromLow, int32_t fromHigh, int32_t toLow, int32_t toHigh) {
    return toLow + ((value - fromLow) * (toHigh - toLow) + (fromHigh - fromLow) / 2) / (fromHigh - fromLow);
}

void GlassView::update_display_beep() {
    if (beep_enabled) {
        button_beep_squelch.set_style(Theme::getInstance()->fg_green);
        // bip+XXdB (8 chars)
        button_beep_squelch.set_text("bip+" + to_string_dec_uint(static_cast<uint32_t>(beep_squelch), 2, '0') + "dB");
        receiver_model.set_headphone_volume(receiver_model.headphone_volume());  // WM8731 hack.
    } else {
        button_beep_squelch.set_style(Theme::getInstance()->bg_darkest);
        button_beep_squelch.set_text("bip OFF ");
    }
}

void GlassView::manage_beep_audio() {
    if (beep_enabled) {
        audio::set_rate(audio::Rate::Hz_24000);
        audio::output::start();
    } else {
        baseband::request_beep_stop();
        audio::output::stop();
    }
}

rf::Frequency GlassView::get_freq_from_bin_pos(uint16_t pos) {
    // The sweep may start a little above f_min near 0 Hz, ask it.
    return sweep.point_freq(pos);
}

rf::Frequency GlassView::get_peak_freq(uint16_t pos) {
    const rf::Frequency base_freq = get_freq_from_bin_pos(pos);
    if (pos == 0 || pos + 1 >= points)
        return base_freq;

    const int32_t vl = smooth_cdb[pos - 1];
    const int32_t vm = smooth_cdb[pos];
    const int32_t vr = smooth_cdb[pos + 1];
    if (vl == spec_an::kNoData || vm == spec_an::kNoData || vr == spec_an::kNoData)
        return base_freq;

    // 3-point integer parabolic peak interpolation (clamped to +/- half bin).
    const int32_t den = 2 * (2 * vm - vl - vr);
    if (den <= 0)
        return base_freq;

    const int32_t offset_pct = std::clamp<int32_t>(((vr - vl) * 100) / den, -50, 50);
    const int64_t bin_hz = static_cast<int64_t>(looking_glass_range) / std::max<int64_t>(points - 1, 1);
    const int64_t refined = static_cast<int64_t>(base_freq) + (bin_hz * offset_pct) / 100;
    return static_cast<rf::Frequency>(std::max<int64_t>(refined, 0));
}

void GlassView::set_marker_pos(uint16_t pos, rf::Frequency exact_freq) {
    if (points == 0)
        return;
    marker_pixel_index = std::min<uint16_t>(pos, points - 1);
    marker = (exact_freq > 0) ? exact_freq : get_freq_from_bin_pos(marker_pixel_index);
    field_marker.set_text(to_string_short_freq(marker));
    update_marker_snr_text();
    update_peak_stats_text();
    plot_marker(marker_pixel_index);  // Refresh marker on screen
}

void GlassView::on_marker_change(int8_t delta) {
    if (points == 0)
        return;
    int32_t next_pos = static_cast<int32_t>(marker_pixel_index) + delta;
    if (next_pos < 0)
        next_pos += points;
    else if (next_pos >= points)
        next_pos -= points;

    set_marker_pos(static_cast<uint16_t>(next_pos));
}

void GlassView::select_next_peak() {
    if (peak_count == 0)
        return;

    if (!peak_cycle_started) {
        peak_cycle_index = 0;
        peak_cycle_started = true;
    } else {
        peak_cycle_index = (peak_cycle_index + 1) % peak_count;
    }

    const PeakEntry& pk = peaks[peak_cycle_index];
    set_marker_pos(pk.x, pk.freq);
}

void GlassView::update_marker_snr_text() {
    if (marker_pixel_index >= points || smooth_cdb[marker_pixel_index] == spec_an::kNoData) {
        if (last_marker_snr_db != -2) {
            last_marker_snr_db = -2;
            text_marker_snr.set_style(Theme::getInstance()->fg_light);
            text_marker_snr.set(" --dB  ");
        }
        return;
    }

    const int16_t snr_db = static_cast<int16_t>((static_cast<int32_t>(snr_cdb[marker_pixel_index]) + 50) / 100);
    if (snr_db == last_marker_snr_db)
        return;

    last_marker_snr_db = snr_db;
    if (snr_db >= 15) {
        text_marker_snr.set_style(Theme::getInstance()->fg_green);
    } else if (snr_db >= 6) {
        text_marker_snr.set_style(Theme::getInstance()->fg_yellow);
    } else {
        text_marker_snr.set_style(Theme::getInstance()->fg_light);
    }
    text_marker_snr.set("+" + to_string_dec_int(snr_db) + "dB");
}

void GlassView::update_peak_stats_text() {
    std::string stats;
    if (peak_count == 0) {
        stats = "NO PEAK (>6dB)";
    } else {
        // Show the ranked peak the marker is currently sitting on, otherwise #1.
        uint8_t idx = 0;
        for (uint8_t i = 0; i < peak_count; i++) {
            const int32_t dist = static_cast<int32_t>(peaks[i].x) - static_cast<int32_t>(marker_pixel_index);
            if (dist >= -1 && dist <= 1) {
                idx = i;
                break;
            }
        }
        const PeakEntry& pk = peaks[idx];
        const int8_t decimals = (pk.freq >= 1000 * MHZ_DIV) ? 1 : 2;
        const std::string rank = "#" + to_string_dec_uint(idx + 1);
        const std::string freq_str = to_string_rounded_freq(pk.freq, decimals);
        const std::string snr_str = format_snr_db(pk.snr_cdb);
        stats = rank + " " + freq_str + "M " + snr_str;
        if (stats.size() > 16) {
            stats = rank + " " + freq_str + " " + snr_str;
        }
    }

    if (stats != last_peak_stats) {
        last_peak_stats = stats;
        freq_stats.set(stats);
    }
}

void GlassView::compute_snr_and_peaks() {
    if (points == 0)
        return;

    // 1. Estimate global noise floor from 32 evenly spaced bins (25th percentile), IIR-smoothed.
    constexpr uint8_t kFloorSamples = 32;
    int16_t sample_buf[kFloorSamples];
    uint8_t sample_count = 0;
    for (uint8_t i = 0; i < kFloorSamples; i++) {
        const uint16_t idx = static_cast<uint16_t>((static_cast<uint32_t>(i) * (points - 1)) / (kFloorSamples - 1));
        if (smooth_cdb[idx] != spec_an::kNoData)
            sample_buf[sample_count++] = smooth_cdb[idx];
    }
    if (sample_count > 0) {
        insertion_sort_i16(sample_buf, sample_count);
        const int16_t raw_floor = sample_buf[sample_count / 4];
        if (!noise_floor_valid) {
            noise_floor_cdb = raw_floor;
            noise_floor_valid = true;
        } else {
            noise_floor_cdb = static_cast<int16_t>((3 * static_cast<int32_t>(noise_floor_cdb) + raw_floor) / 4);
        }
    }

    // 2. Per-bin OS-CFAR local noise floor (guard +/-3 px clears 200 kHz WFM channels at 87-108 MHz;
    //    8 training cells each side, 30th percentile resists adjacent strong stations).
    constexpr int16_t kGuard = 3;
    constexpr int16_t kTrain = 8;
    int16_t win[kTrain * 2];

    for (uint16_t x = 0; x < points; x++) {
        if (smooth_cdb[x] == spec_an::kNoData) {
            if (live_frequency_view != 2)
                snr_cdb[x] = 0;
            continue;
        }

        uint8_t n = 0;
        const int16_t l_begin = std::max<int16_t>(0, static_cast<int16_t>(x) - kGuard - kTrain);
        const int16_t l_end = static_cast<int16_t>(x) - kGuard;
        for (int16_t k = l_begin; k < l_end; k++) {
            if (smooth_cdb[k] != spec_an::kNoData)
                win[n++] = smooth_cdb[k];
        }

        const int16_t r_begin = static_cast<int16_t>(x) + kGuard + 1;
        const int16_t r_end = std::min<int16_t>(static_cast<int16_t>(points), static_cast<int16_t>(x) + kGuard + kTrain + 1);
        for (int16_t k = r_begin; k < r_end; k++) {
            if (smooth_cdb[k] != spec_an::kNoData)
                win[n++] = smooth_cdb[k];
        }

        int16_t local_floor = noise_floor_cdb;
        if (n > 0) {
            insertion_sort_i16(win, n);
            local_floor = win[(n * 3) / 10];
        }

        const int32_t diff = static_cast<int32_t>(smooth_cdb[x]) - static_cast<int32_t>(local_floor);
        const int16_t cur_snr = static_cast<int16_t>(std::clamp<int32_t>(diff, 0, 12000));
        if (live_frequency_view == 2) {
            if (cur_snr > snr_cdb[x])
                snr_cdb[x] = cur_snr;
        } else {
            snr_cdb[x] = cur_snr;
        }
    }

    // 3. Greedy non-maximum suppression to collect Top-K high-SNR local peaks.
    const int16_t min_peak_snr = std::max<int16_t>(snr_gate_cdb, 600);  // At least +6 dB SNR
    peak_count = 0;
    for (uint8_t p = 0; p < kMaxPeaks; p++) {
        int16_t best_snr = min_peak_snr - 1;
        int32_t best_x = -1;

        for (uint16_t x = 0; x < points; x++) {
            const int16_t s = snr_cdb[x];
            if (s <= best_snr)
                continue;
            if ((x > 0 && s < snr_cdb[x - 1]) || (x + 1 < points && s < snr_cdb[x + 1]))
                continue;

            bool too_close = false;
            for (uint8_t j = 0; j < peak_count; j++) {
                const int32_t d = static_cast<int32_t>(x) - static_cast<int32_t>(peaks[j].x);
                if (d > -kPeakMinSep && d < kPeakMinSep) {
                    too_close = true;
                    break;
                }
            }
            if (too_close)
                continue;

            best_snr = s;
            best_x = x;
        }

        if (best_x < 0)
            break;

        const uint16_t px = static_cast<uint16_t>(best_x);
        peaks[peak_count++] = {px, best_snr, get_peak_freq(px)};
    }
}

uint8_t GlassView::cdb_to_level(int16_t cdb, int16_t local_snr_cdb) const {
    if (cdb == spec_an::kNoData)
        return 0;
    if (snr_gate_cdb > 0 && local_snr_cdb < snr_gate_cdb)
        return 0;

    const int32_t rel = static_cast<int32_t>(cdb) - static_cast<int32_t>(noise_floor_cdb);
    if (rel <= 0)
        return 0;
    return static_cast<uint8_t>(std::clamp<int32_t>((rel * 255) / kDisplaySpanCdb, 0, 255));
}

void GlassView::start_sweep() {
    if (!sweep_enabled)
        return;  // the constructor is still setting up the fields

    spec_an::Sweep::Params params{};
    params.start = f_min;
    params.span = looking_glass_range;
    params.points = points;
    params.rbw_idx = (mode == LOOKING_GLASS_SLOWSCAN) ? 4 : 0;  // 0: auto, 4: N = 2048
    params.avg = std::max<uint16_t>(trigger / 8, 1);            // FFTs power-averaged per tune
    // A range that fits one tune would otherwise flood the M0 with replies
    // and freeze the UI.
    params.frame_paced = true;

    std::fill(sweep_cdb.begin(), sweep_cdb.end(), spec_an::kNoData);
    std::fill(line_cdb.begin(), line_cdb.end(), spec_an::kNoData);
    std::fill(smooth_cdb.begin(), smooth_cdb.end(), spec_an::kNoData);
    std::fill(snr_cdb.begin(), snr_cdb.end(), 0);
    line_ready = false;
    noise_floor_valid = false;
    peak_count = 0;
    peak_cycle_index = 0;
    peak_cycle_started = false;
    last_marker_snr_db = -1;
    last_peak_stats.clear();

    sweep.start(params);
    if (paused)
        sweep.stop();
}

void GlassView::reset_live_view() {
    std::fill(smooth_cdb.begin(), smooth_cdb.end(), spec_an::kNoData);
    std::fill(snr_cdb.begin(), snr_cdb.end(), 0);
    noise_floor_valid = false;
    peak_count = 0;
    peak_cycle_index = 0;
    peak_cycle_started = false;
    last_marker_snr_db = -1;
    last_peak_stats.clear();

    // Clear spectrum area in peak/level view.
    const int spectrum_height = screen_height - spectrum_y;
    if (live_frequency_view == 2)
        display.fill_rectangle({{0, spectrum_y}, {screen_width, spectrum_height}}, {0, 0, 0});
    update_marker_snr_text();
    update_peak_stats_text();
}

void GlassView::on_slice(const SpecAnSliceMessage& message) {
    if (!sweep.sweeping()) return;  // late reply after a pause or hide
    const int16_t* const src = sweep.accept(message);
    if (!src) return;

    const uint16_t end = std::min<uint16_t>(message.px_end, points);
    for (uint16_t x = message.px_begin; x < end; x++) {
        const int16_t cdb = src[x];
        if (cdb != spec_an::kNoData && cdb > sweep_cdb[x])
            sweep_cdb[x] = cdb;
    }
    if (message.last) {
        // Only whole sweeps reach the screen: a line taken mid sweep would show
        // the slices not yet measured as black, at a phase that drifts with the
        // frame rate (diagonal stripes in the waterfall). A sweep missing a
        // slice is dropped the same way.
        const bool complete = sweep.sweep_complete();
        for (uint16_t x = 0; x < points; x++) {
            if (complete && sweep_cdb[x] != spec_an::kNoData &&
                (!line_ready || sweep_cdb[x] > line_cdb[x]))
                line_cdb[x] = sweep_cdb[x];
            sweep_cdb[x] = spec_an::kNoData;
        }
        if (complete)
            line_ready = true;
    }
}

void GlassView::on_frame_sync() {
    sweep.on_frame();
    if (line_ready)
        draw_line();
}

void GlassView::draw_line() {
    // Update smoothed trace before computing SNR and peaks.
    const int32_t integrate = (live_frequency_view > 0) ? live_frequency_integrate : 2;
    for (uint16_t xpos = 0; xpos < points; xpos++) {
        const int16_t cdb = line_cdb[xpos];
        if (cdb != spec_an::kNoData) {
            if (smooth_cdb[xpos] == spec_an::kNoData) {
                smooth_cdb[xpos] = cdb;
            } else {
                smooth_cdb[xpos] = static_cast<int16_t>((integrate * static_cast<int32_t>(smooth_cdb[xpos]) + cdb) / (integrate + 1));
            }
        }
    }

    compute_snr_and_peaks();

    for (uint16_t xpos = 0; xpos < points; xpos++) {
        const int16_t wf_cdb = (line_cdb[xpos] != spec_an::kNoData) ? line_cdb[xpos] : smooth_cdb[xpos];
        const uint8_t wf_level = cdb_to_level(wf_cdb, snr_cdb[xpos]);
        spectrum_row[xpos] = gradient.lut[wf_level];
        spectrum_data[xpos] = cdb_to_level(smooth_cdb[xpos], snr_cdb[xpos]);
        line_cdb[xpos] = spec_an::kNoData;
    }
    line_ready = false;

    if (beep_enabled && peak_count > 0) {
        const int32_t best_snr_db = peaks[0].snr_cdb / 100;
        if (best_snr_db >= beep_squelch && chTimeNow() - last_beep >= 250) {
            const int32_t pitch = map(std::clamp<int32_t>(best_snr_db, 0, 45), 0, 45, 400, 2600);
            baseband::request_audio_beep(pitch, 24000, 250);
            last_beep = chTimeNow();
        }
    }

    update_marker_snr_text();
    update_peak_stats_text();

    if (live_frequency_view > 0) {
        const int spectrum_height = screen_height - spectrum_y;
        const Color crosshair_color{70, 25, 25};
        for (uint16_t xpos = 0; xpos < points; xpos++) {
            const int16_t point = map(spectrum_data[xpos], 0, 255, 0, spectrum_height);
            // Clear above bar in live level view (fixed height: spectrum_height - point).
            if (live_frequency_view != 2) {
                const Color bg = (xpos == marker_pixel_index) ? crosshair_color : Color{0, 0, 0};
                display.fill_rectangle({{xpos, spectrum_y}, {1, spectrum_height - point}}, bg);
            }
            if (point > 0) {
                display.fill_rectangle({{xpos, screen_height - point}, {1, point}}, gradient.lut[spectrum_data[xpos]]);
            }
            // Let the sweep advance while we draw: retune requests wait in the queue otherwise.
            if ((xpos & 31) == 31)
                EventDispatcher::pump_application_queue();
        }
        // Draw SNR reference grid lines (+10 dB, +20 dB, +30 dB above noise floor, and active SNR gate).
        if (show_snr_guides) {
            const Color grid_color{64, 64, 64};
            for (int32_t db_cdb = 1000; db_cdb <= 3000; db_cdb += 1000) {
                const int16_t y = static_cast<int16_t>(screen_height - map(db_cdb, 0, kDisplaySpanCdb, 0, spectrum_height));
                if (y >= spectrum_y && y < screen_height)
                    display.fill_rectangle({{0, y}, {screen_width, 1}}, grid_color);
            }
            if (snr_gate_cdb > 0) {
                const int16_t gate_y = static_cast<int16_t>(screen_height - map(snr_gate_cdb, 0, kDisplaySpanCdb, 0, spectrum_height));
                if (gate_y >= spectrum_y && gate_y < screen_height)
                    display.fill_rectangle({{0, gate_y}, {screen_width, 1}}, Theme::getInstance()->fg_cyan->foreground);
            }
        }
    } else {
        display.draw_pixels({{0, display.scroll(1)}, {screen_width, 1}}, spectrum_row);  // new line at top, one less var, speedier
    }

    plot_marker(marker_pixel_index);
}

void GlassView::on_hide() {
    sweep.stop();
    line_ready = false;
    display.scroll_disable();
}

void GlassView::on_show() {
    if (live_frequency_view == 0) {
        display.scroll_set_area(spectrum_y, screen_height - 1);  // Restart scroll on the correct coordinates
    } else {
        display.scroll_disable();
    }
    plot_marker(marker_pixel_index);
    if (!paused) {
        std::fill(sweep_cdb.begin(), sweep_cdb.end(), spec_an::kNoData);
        sweep.resume();
    }
}

bool GlassView::on_touch(const TouchEvent event) {
    if (points == 0)
        return false;

    if (event.type == TouchEvent::Type::Start && event.point.y() < marker_bar_y)
        return false;

    if (event.type == TouchEvent::Type::End)
        return true;

    const int16_t raw_x = std::clamp<int16_t>(event.point.x(), 0, static_cast<int16_t>(points - 1));
    if (event.type == TouchEvent::Type::Start) {
        // Snap tap to the strongest local SNR peak within +/-8 px if >= +6 dB.
        constexpr int16_t kSnapRadius = 8;
        const int16_t lo = std::max<int16_t>(0, raw_x - kSnapRadius);
        const int16_t hi = std::min<int16_t>(static_cast<int16_t>(points - 1), raw_x + kSnapRadius);
        int16_t best_x = raw_x;
        int16_t best_snr = 599;
        for (int16_t x = lo; x <= hi; x++) {
            if (snr_cdb[x] > best_snr) {
                best_snr = snr_cdb[x];
                best_x = x;
            }
        }
        const rf::Frequency freq = (best_snr >= 600) ? get_peak_freq(static_cast<uint16_t>(best_x)) : 0;
        set_marker_pos(static_cast<uint16_t>(best_x), freq);
    } else if (event.type == TouchEvent::Type::Move) {
        set_marker_pos(static_cast<uint16_t>(raw_x));
    }
    return true;
}

void GlassView::on_range_changed() {
    reset_live_view();
    f_min = field_frequency_min.value();
    f_max = field_frequency_max.value();
    f_min = f_min * MHZ_DIV;  // Transpose into full frequency realm
    f_max = f_max * MHZ_DIV;
    if (f_max <= f_min)
        f_max = f_min + MHZ_DIV;
    looking_glass_range = f_max - f_min;
    search_span = looking_glass_range / MHZ_DIV;

    receiver_model.set_squelch_level(0);
    start_sweep();  // sets the sample rate and bandwidth for the range

    on_marker_change(0);  // after start_sweep: the marker frequency comes from the sweep
    update_range_field();
}

void GlassView::plot_marker(uint16_t pos) {
    portapack::display.fill_rectangle({0, marker_bar_y, screen_width, marker_bar_height}, Theme::getInstance()->bg_darkest->background);

    // Draw Top-K high-SNR peak ticks along the bottom half of the marker bar.
    for (uint8_t i = 0; i < peak_count; i++) {
        const int16_t px = static_cast<int16_t>(peaks[i].x);
        const Color tick_color = (i == 0)  ? Theme::getInstance()->fg_green->foreground
                                 : (i < 5) ? Theme::getInstance()->fg_cyan->foreground
                                           : Theme::getInstance()->fg_yellow->foreground;
        const Dim tick_h = (i == 0) ? 5 : (i < 5) ? 4
                                                  : 3;
        const int16_t half_w = (i < 5) ? 1 : 0;
        const int16_t x0 = std::max<int16_t>(0, px - half_w);
        const int16_t x1 = std::min<int16_t>(screen_width - 1, px + half_w);
        portapack::display.fill_rectangle({x0, static_cast<Coord>(marker_bar_y + marker_bar_height - tick_h), static_cast<Dim>(x1 - x0 + 1), tick_h}, tick_color);
    }

    // Draw red marker triangle on top (clamped to screen bounds to avoid unsigned underflow).
    const int16_t p = std::clamp<int16_t>(static_cast<int16_t>(pos), 0, screen_width - 1);
    const Color red = Theme::getInstance()->fg_red->foreground;
    const int16_t t0 = std::max<int16_t>(0, p - 2);
    const int16_t t1 = std::min<int16_t>(screen_width - 1, p + 2);
    const int16_t m0 = std::max<int16_t>(0, p - 1);
    const int16_t m1 = std::min<int16_t>(screen_width - 1, p + 1);
    portapack::display.fill_rectangle({t0, marker_bar_y, static_cast<Dim>(t1 - t0 + 1), 3}, red);
    portapack::display.fill_rectangle({m0, marker_bar_y + 3, static_cast<Dim>(m1 - m0 + 1), 3}, red);
    portapack::display.fill_rectangle({p, marker_bar_y + 6, 1, 4}, red);
}

void GlassView::update_min(int32_t v) {
    int32_t min_size = steps;
    if (locked_range)
        min_size = search_span;
    if (min_size < 1)
        min_size = 1;
    if (v > LOOKING_GLASS_MAX_FREQ_MHZ - min_size) {
        v = LOOKING_GLASS_MAX_FREQ_MHZ - min_size;
    }
    if (v > (field_frequency_max.value() - min_size))
        field_frequency_max.set_value(v + min_size, false);
    if (locked_range)
        field_frequency_max.set_value(v + min_size, false);
    else
        field_frequency_min.set_value(v, false);
}

void GlassView::update_max(int32_t v) {
    int32_t min_size = steps;
    if (locked_range)
        min_size = search_span;
    if (min_size < 1)
        min_size = 1;
    if (v < min_size) {
        v = min_size;
    }
    if (v > LOOKING_GLASS_MAX_FREQ_MHZ) {
        v = LOOKING_GLASS_MAX_FREQ_MHZ;
    }
    if (v < (field_frequency_min.value() + min_size))
        field_frequency_min.set_value(v - min_size, false);
    if (locked_range)
        field_frequency_min.set_value(v - min_size, false);
    else
        field_frequency_max.set_value(v, false);
}

void GlassView::update_range_field() {
    if (!locked_range) {
        field_range.set_style(Theme::getInstance()->bg_darkest);
        field_range.set_text(" " + to_string_dec_uint(search_span) + " ");
    } else {
        field_range.set_style(Theme::getInstance()->fg_red);
        field_range.set_text(">" + to_string_dec_uint(search_span) + "<");
    }
}

GlassView::GlassView(
    NavigationView& nav)
    : nav_(nav) {
    baseband::run_image(portapack::spi_flash::image_tag_wideband_spectrum);
    // The sweep waits for the M4 to discard samples until the synthesizers settle.
    radio::set_fast_retune(true);
    receiver_model.set_squelch_level(0);
    receiver_model.enable();

    points = std::min<uint16_t>(screen_width, spec_an::kPoints);
    sweep_cdb.assign(points, spec_an::kNoData);
    line_cdb.assign(points, spec_an::kNoData);
    smooth_cdb.assign(points, spec_an::kNoData);
    snr_cdb.assign(points, 0);
    spectrum_row.resize(screen_width);
    spectrum_data.resize(screen_width);
    if (!gradient.load_file(default_gradient_file)) {
        gradient.set_default();
    }

    add_children({&labels,
                  &field_frequency_min,
                  &field_frequency_max,
                  &field_lna,
                  &field_vga,
                  &field_range,
                  &scan_type,
                  &view_config,
                  &level_integration,
                  &field_volume,
                  &filter_config,
                  &field_rf_amp,
                  &range_presets,
                  &button_beep_squelch,
                  &field_marker,
                  &text_marker_snr,
                  &field_trigger,
                  &button_marker_minus,
                  &button_marker_plus,
                  &button_peak,
                  &button_jump,
                  &button_rst,
                  &button_rssi,
                  &freq_stats,
                  &button_play});

    load_presets();  // Load available presets from TXT files (or default).
    preset_index = clip<uint8_t>(preset_index, 0, presets_db.size());

    field_frequency_min.set_value(f_min / MHZ_DIV);
    field_frequency_min.on_change = [this](int32_t v) {
        range_presets.set_selected_index(0);  // Manual
        update_min(v);
        on_range_changed();
    };
    field_frequency_min.on_select = [this, &nav](NumberField& field) {
        auto new_view = nav_.push<FrequencyKeypadView>(field_frequency_min.value() * MHZ_DIV);
        new_view->on_changed = [this, &field](rf::Frequency f) {
            field_frequency_min.set_value(f / MHZ_DIV);
        };
    };

    field_frequency_max.set_value(f_max / MHZ_DIV);
    field_frequency_max.on_change = [this](int32_t v) {
        range_presets.set_selected_index(0);  // Manual
        update_max(v);
        on_range_changed();
    };
    field_frequency_max.on_select = [this, &nav](NumberField& field) {
        auto new_view = nav_.push<FrequencyKeypadView>(field_frequency_max.value() * MHZ_DIV);
        new_view->on_changed = [this, &field](rf::Frequency f) {
            field_frequency_max.set_value(f / MHZ_DIV);
        };
    };

    /*steps_config.on_change = [this](size_t, OptionsField::value_t v) {
        field_frequency_min.set_step(v);
        field_frequency_max.set_step(v);
        steps = v;
    };
    steps_config.set_selected_index(0);  // 1 Mhz step.*/

    scan_type.on_change = [this](size_t, OptionsField::value_t v) {
        mode = v;
        on_range_changed();
    };
    if (mode > LOOKING_GLASS_SLOWSCAN)
        mode = LOOKING_GLASS_FASTSCAN;  // older settings may hold the removed single pass mode
    scan_type.set_selected_index(mode);

    view_config.on_change = [this](size_t, OptionsField::value_t v) {
        reset_live_view();  // Clear between changes.
        live_frequency_view = v;

        switch (v) {
            case 0:  // SPEC (Waterfall)
                level_integration.hidden(true);
                button_rssi.hidden(true);
                display.fill_rectangle({{0, spectrum_y}, {screen_width, screen_height - spectrum_y}}, {0, 0, 0});
                display.scroll_set_area(spectrum_y, screen_height - 1);
                break;

            case 1:  // LEVEL
                display.scroll_disable();
                display.fill_rectangle({{0, spectrum_y}, {screen_width, screen_height - spectrum_y}}, {0, 0, 0});
                level_integration.hidden(false);
                button_rssi.hidden(false);
                break;

            case 2:  // PEAK
            default:
                display.scroll_disable();
                display.fill_rectangle({{0, spectrum_y}, {screen_width, screen_height - spectrum_y}}, {0, 0, 0});
                level_integration.hidden(false);
                button_rssi.hidden(false);
                break;
        }

        plot_marker(marker_pixel_index);
        set_dirty();
    };
    view_config.set_selected_index(live_frequency_view);

    level_integration.on_change = [this](size_t, OptionsField::value_t v) {
        reset_live_view();
        live_frequency_integrate = v;
    };
    level_integration.set_selected_index(live_frequency_integrate);

    filter_config.on_change = [this](size_t ix, OptionsField::value_t v) {
        reset_live_view();
        snr_gate_cdb = static_cast<int16_t>(v);
        filter_index = ix;
    };
    if (filter_index >= 5)
        filter_index = 0;
    filter_config.set_selected_index(filter_index);

    range_presets.on_change = [this](size_t ix, OptionsField::value_t v) {
        preset_index = ix;
        if (ix == 0) return;  // Don't update range for "Manual".

        // NB: Don't trigger updates, presets directly set the range
        // values without applying step or range lock.
        field_frequency_min.set_value(presets_db[v].min, false);
        field_frequency_max.set_value(presets_db[v].max, false);
        on_range_changed();
    };
    range_presets.set_selected_index(preset_index);

    field_marker.on_encoder_change = [this](TextField&, EncoderEvent delta) {
        on_marker_change(delta);
    };

    field_marker.on_select = [this](TextField&) {
        // Launch Audio with marker frequency.
        launch_audio(marker);
    };

    field_trigger.on_change = [this](int32_t v) {
        trigger = v;
        start_sweep();
    };
    field_trigger.set_value(trigger);

    field_range.on_select = [this](TextField&) {
        locked_range = !locked_range;
        update_range_field();
    };

    button_marker_minus.on_select = [this](Button&) {
        on_marker_change(-1);
    };

    button_marker_plus.on_select = [this](Button&) {
        on_marker_change(1);
    };

    button_peak.on_select = [this](Button&) {
        select_next_peak();
    };

    button_jump.on_select = [this](Button&) {
        // Launch Audio on the selected marker frequency (or top peak if marker unset).
        launch_audio(marker > 0 ? marker : (peak_count > 0 ? peaks[0].freq : 0));
    };

    button_rst.on_select = [this](Button&) {
        reset_live_view();
    };

    button_rssi.on_select = [this](Button& button) {
        show_snr_guides = !show_snr_guides;
        if (show_snr_guides) {
            button.set_style(Theme::getInstance()->fg_green);
        } else {
            button.set_style(Theme::getInstance()->bg_darkest);
        }
        reset_live_view();
    };

    button_play.on_select = [this](ImageButton&) {
        paused = !paused;
        if (paused) {
            button_play.set_foreground(Theme::getInstance()->fg_green->foreground);
            button_play.set_background(Theme::getInstance()->fg_green->background);
            sweep.stop();
            button_play.set_bitmap(&bitmap_play);
        } else {
            button_play.set_foreground(Theme::getInstance()->fg_red->foreground);
            button_play.set_background(Theme::getInstance()->fg_red->background);
            std::fill(sweep_cdb.begin(), sweep_cdb.end(), spec_an::kNoData);
            sweep.resume();
            button_play.set_bitmap(&bitmap_stop);
        }
    };

    if (live_frequency_view == 0) {
        display.scroll_set_area(spectrum_y, screen_height - 1);
    }

    // trigger: number of FFTs power-averaged per tune is trigger / 8 (at least 1).
    marker_pixel_index = points / 2;
    sweep_enabled = true;
    on_range_changed();  // Force a UI update, starts the sweep.

    beep_squelch = std::clamp<int32_t>(beep_squelch, 3, 45);

    button_beep_squelch.on_select = [this](ButtonWithEncoder& button) {
        (void)button;
        beep_enabled = 1 - beep_enabled;
        manage_beep_audio();
        update_display_beep();
    };

    button_beep_squelch.on_change = [this]() {
        int32_t new_beep_squelch = beep_squelch + button_beep_squelch.get_encoder_delta();
        beep_squelch = std::clamp<int32_t>(new_beep_squelch, 3, 45);
        button_beep_squelch.set_encoder_delta(0);
        update_display_beep();
    };

    manage_beep_audio();
    update_display_beep();
}

void GlassView::on_freqchg(int64_t freq) {
    const int64_t width = std::max<int64_t>(abs(field_frequency_max.value() - field_frequency_min.value()), 1);
    const int64_t center = freq / MHZ_DIV;  // freq is in Hz, the fields in MHz
    range_presets.set_selected_index(0);    // Manual
    // Keep the width: clamp the low end so the whole range fits, then derive the high end.
    const int64_t lo = std::clamp<int64_t>(center - width / 2, 0, std::max<int64_t>(LOOKING_GLASS_MAX_FREQ_MHZ - width, 0));
    update_min(lo);
    update_max(lo + width);
    on_range_changed();
}

void GlassView::load_presets() {
    presets_db.clear();

    // Add the "Manual" entry.
    presets_db.push_back({0, 0, "Manual"});

    scan_root_files(looking_glass_dir, u"*.TXT", [this](const std::filesystem::path& path) {
        if (path.empty() || path.native()[0] == u'.')
            return;

        File presets_file;
        auto error = presets_file.open(looking_glass_dir / path);
        if (!error) {
            auto reader = FileLineReader(presets_file);
            for (const auto& line : reader) {
                if (line.length() == 0 || line[0] == '#')
                    continue;

                auto cols = split_string(line, ',');
                if (cols.size() != 3)
                    continue;

                preset_entry entry{};
                parse_int(cols[0], entry.min);
                parse_int(cols[1], entry.max);
                entry.label = trimr(cols[2]);

                if (entry.max == 0 || entry.min >= entry.max)
                    continue;  // Invalid line.

                presets_db.emplace_back(std::move(entry));
            }
        }
    });

    populate_presets();
}

void GlassView::populate_presets() {
    using option_t = std::pair<std::string, int32_t>;
    using options_t = std::vector<option_t>;
    options_t entries;

    for (const auto& preset : presets_db)
        entries.emplace_back(preset.label, entries.size());

    range_presets.set_options(std::move(entries));
}

void GlassView::launch_audio(rf::Frequency center_freq) {
    if (center_freq == 0)
        return;
    receiver_model.set_target_frequency(center_freq);
    auto settings = receiver_model.settings();

    // Auto-select modulation and default channel step based on common band allocation.
    if (center_freq < 530'000) {
        // LW / VLF / NDB
        settings.mode = ReceiverModel::Mode::AMAudio;
        settings.frequency_step = (center_freq >= 148'000 && center_freq <= 285'000) ? 9'000 : 1'000;
    } else if (center_freq < 1'710'000) {
        // MW AM broadcast
        settings.mode = ReceiverModel::Mode::AMAudio;
        settings.frequency_step = 9'000;
    } else if (center_freq < 30'000'000) {
        // HF shortwave broadcast / amateur / CB
        settings.mode = ReceiverModel::Mode::AMAudio;
        settings.frequency_step = 5'000;
    } else if (center_freq < 65'000'000) {
        // VHF low band
        settings.mode = ReceiverModel::Mode::NarrowbandFMAudio;
        settings.frequency_step = 12'500;
    } else if (center_freq <= 108'000'000) {
        // FM broadcast (OIRT 65-74, JP 76-95, ITU 87-108 MHz)
        settings.mode = ReceiverModel::Mode::WidebandFMAudio;
        settings.frequency_step = 100'000;
    } else if (center_freq < 137'000'000) {
        // VHF Airband
        settings.mode = ReceiverModel::Mode::AMAudio;
        settings.frequency_step = 25'000;
    } else if (center_freq < 225'000'000) {
        // VHF NFM (2m ham, walkie-talkie, marine, weather, rail)
        settings.mode = ReceiverModel::Mode::NarrowbandFMAudio;
        settings.frequency_step = 12'500;
    } else if (center_freq < 400'000'000) {
        // UHF Airband
        settings.mode = ReceiverModel::Mode::AMAudio;
        settings.frequency_step = 25'000;
    } else if (center_freq <= 520'000'000) {
        // UHF NFM (70cm ham, 409MHz public walkie-talkie, FRS/GMRS/PMR)
        settings.mode = ReceiverModel::Mode::NarrowbandFMAudio;
        settings.frequency_step = 12'500;
    } else {
        settings.mode = ReceiverModel::Mode::NarrowbandFMAudio;
        settings.frequency_step = 25'000;
    }

    nav_.replace<AnalogAudioView>(settings);  // Jump into audio view
}

}  // namespace ui
