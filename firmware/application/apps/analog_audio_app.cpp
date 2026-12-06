/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
 * Copyright (C) 2026 gullradriel, Nilorea Studio Inc.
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

#include "analog_audio_app.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "file.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "string_format.hpp"
#include "ui_freqman.hpp"
#include "utility.hpp"
#include "radio.hpp"

#include <algorithm>

using namespace portapack;
using namespace tonekey;

namespace ui {

namespace {

// The classic SPEC sums 2 * (SP + 1) samples per FFT input coherently: its
// noise sits 50 log10((SP + 1) / 33) units (5 per dB) off the sweep's power
// scale, which matches the classic at SP 32. Applied to the engine's lines so
// the background looks the same, near black at low SP.
constexpr int8_t spec_level_offset[64] = {
    -76, -61, -52, -46, -41, -37, -34, -31, -28, -26, -24, -22, -20, -19, -17, -16,
    -14, -13, -12, -11, -10, -9, -8, -7, -6, -5, -4, -4, -3, -2, -1, -1,
    0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 9, 10, 10, 11, 11, 11, 12, 12, 13, 13, 13, 14, 14, 14};

constexpr uint8_t zoom_filter_offset(const OptionsField::value_t zoom_option) {
    return zoom_option == (int)AMSpectrumZoomOption::X1 ? 0 : 6;
}

constexpr AMConfigureMessage::Zoom_waterfall zoom_spectrum_factor(
    const OptionsField::value_t zoom_option) {
    switch ((AMSpectrumZoomOption)zoom_option) {
        case AMSpectrumZoomOption::X2:
            return AMConfigureMessage::Zoom_waterfall::ZOOM_x_2;
        case AMSpectrumZoomOption::X3:
            return AMConfigureMessage::Zoom_waterfall::ZOOM_x_3;
        case AMSpectrumZoomOption::X4:
            return AMConfigureMessage::Zoom_waterfall::ZOOM_x_4;
        default:
            return AMConfigureMessage::Zoom_waterfall::ZOOM_x_1;
    }
}

struct QuickStepDef {
    const char* label_a;
    rf::Frequency step_a;
    const char* label_b;
    rf::Frequency step_b;
    uint16_t width_240;
};

constexpr QuickStepDef kQuickSteps[] = {
    {"1k", 1'000, "0.1k", 100, 36},
    {"5k", 5'000, nullptr, 0, 24},
    {"9k", 9'000, "10k", 10'000, 30},
    {"12.5", 12'500, "6.25", 6'250, 38},
    {"25k", 25'000, "8.33", 8'333, 38},
    {"100k", 100'000, "50k", 50'000, 38},
    {"1M", 1'000'000, "500k", 500'000, 36},
};

}  // namespace

/* AMOptionsView *********************************************************/

AMOptionsView::AMOptionsView(
    AnalogAudioView* view,
    Rect parent_rect,
    const Style* style)
    : View{parent_rect} {
    set_style(style);

    add_children({
        &label_config,
        &options_config,
        &zoom_config,
        &label_squelch,
        &field_squelch,
    });

    field_squelch.set_value(receiver_model.am_squelch_level());
    field_squelch.on_change = [](int32_t v) {
        receiver_model.set_am_squelch_level(v);
    };

    zoom_config.on_change = [this, view](size_t, OptionsField::value_t n) {
        receiver_model.set_am_configuration(
            view->get_previous_AM_mode_option() + zoom_filter_offset(n),
            zoom_spectrum_factor(n));
        view->set_zoom_factor(AM_MODULATION, n);
        view->set_previous_zoom_option(n);
    };

    // restore zoom selection
    zoom_config.set_by_value(view->get_zoom_factor(AM_MODULATION));

    freqman_set_bandwidth_option(AM_MODULATION, options_config);  // freqman.cpp to the options_config, only allowing 5 modes  freqman_bandwidths[AM]  {"DSB 9k", 0},  {"DSB 6k", 1},  {"USB+3k", 2}, {"LSB-3k", 3}, {"CW", 4},
    options_config.set_by_value(receiver_model.am_configuration() - zoom_filter_offset(view->get_previous_zoom_option()));
    options_config.on_change = [this, view](size_t, OptionsField::value_t n) {
        receiver_model.set_am_configuration(
            n + zoom_filter_offset(view->get_previous_zoom_option()),
            zoom_spectrum_factor(view->get_previous_zoom_option()));
        view->set_previous_AM_mode_option(n);
    };
}

/* NBFMOptionsView *******************************************************/

NBFMOptionsView::NBFMOptionsView(
    Rect parent_rect,
    const Style* style)
    : View{parent_rect} {
    set_style(style);

    add_children({&label_config,
                  &options_config,
                  &text_squelch,
                  &field_squelch});

    freqman_set_bandwidth_option(NFM_MODULATION, options_config);  // adding the common message from freqman.cpp to the options_config
    options_config.set_by_value(receiver_model.nbfm_configuration());
    options_config.on_change = [this](size_t, OptionsField::value_t n) {
        receiver_model.set_nbfm_configuration(n);
    };

    field_squelch.set_value(receiver_model.squelch_level());
    field_squelch.on_change = [this](int32_t v) {
        receiver_model.set_squelch_level(v);
    };
}

/* WFMOptionsView *******************************************************/

WFMOptionsView::WFMOptionsView(
    AnalogAudioView* view,
    Rect parent_rect,
    const Style* style)
    : View{parent_rect} {
    set_style(style);

    add_children({
        &label_config,
        &options_config,
        &options_stereo,
        &text_stereo_status,
        &text_rds_ps,
    });

    text_rds_ps.set_style(Theme::getInstance()->fg_cyan);

    freqman_set_bandwidth_option(WFM_MODULATION, options_config);  // adding the common message from freqman.cpp to the options_config
    options_config.set_by_value(receiver_model.wfm_configuration());
    options_config.on_change = [this](size_t, OptionsField::value_t n) {
        receiver_model.set_wfm_configuration(n);
    };

    options_stereo.set_by_value(view->get_wfm_stereo() ? 1 : 0);
    options_stereo.on_change = [view](size_t, OptionsField::value_t v) {
        view->set_wfm_stereo(v != 0);
    };
}

void WFMOptionsView::update_stereo_status(bool enabled, bool locked, uint8_t blend_pct) {
    if (!enabled) {
        text_stereo_status.set("");
        return;
    }
    if (locked) {
        text_stereo_status.set_style(Theme::getInstance()->fg_green);
        text_stereo_status.set("ST " + to_string_dec_uint(blend_pct) + "%");
    } else {
        text_stereo_status.set_style(Theme::getInstance()->fg_light);
        text_stereo_status.set("ST --");
    }
}

void WFMOptionsView::update_rds_ps(const std::string& ps) {
    text_rds_ps.set(ps);
}

/* WFMAMAptOptionsView *******************************************************/

WFMAMAptOptionsView::WFMAMAptOptionsView(
    Rect parent_rect,
    const Style* style)
    : View{parent_rect} {
    set_style(style);

    add_children({
        &label_config,
        &options_config,
    });

    freqman_set_bandwidth_option(WFMAM_MODULATION, options_config);  // adding the common message from freqman.cpp to the options_config
    options_config.set_by_value(receiver_model.wfmam_configuration());
    options_config.on_change = [this](size_t, OptionsField::value_t n) {
        receiver_model.set_wfmam_configuration(n);
    };
}

/* AMFMAptOptionsView *********************************************************/

AMFMAptOptionsView::AMFMAptOptionsView(
    AnalogAudioView* view,
    Rect parent_rect,
    const Style* style)
    : View{parent_rect} {
    set_style(style);

    add_children({
        &label_config,
        &options_config,
        &zoom_config,
    });

    freqman_set_bandwidth_option(AMFM_MODULATION, options_config);  // adding the common message from freqman.cpp to the options_config
    receiver_model.set_amfm_configuration(5);                       // Fix index 5 manually, not from freqman: set to  RX AM (USB+FM) mode to demod audio tone, and get Wefax_APT signal.
    options_config.set_by_value(receiver_model.amfm_configuration());

    zoom_config.on_change = [this, view](size_t, OptionsField::value_t n) {
        receiver_model.set_amfm_configuration(
            5 + zoom_filter_offset(n),
            zoom_spectrum_factor(n));
        view->set_zoom_factor(AMFM_MODULATION, n);
    };

    // restore zoom selection
    zoom_config.set_by_value(view->get_zoom_factor(AMFM_MODULATION));
}

/* SPECOptionsView *******************************************************/

SPECOptionsView::SPECOptionsView(
    AnalogAudioView* view,
    Rect parent_rect,
    const Style* style)
    : View{parent_rect} {
    set_style(style);

    add_children({
        &label_config,
        &options_config,
        &text_speed,
        &field_speed,
        &options_sweep,
        &text_rx_cal,
        &field_rx_iq_phase_cal,
    });

    options_config.set_selected_index(view->get_spec_bw_index());
    options_config.on_change = [this, view](size_t n, OptionsField::value_t bw) {
        view->set_spec_bw(n, bw);
    };

    field_speed.set_value(view->get_spec_trigger());
    field_speed.on_change = [this, view](int32_t v) {
        view->set_spec_trigger(v);
    };

    options_sweep.set_by_value(view->get_spec_sweep());
    options_sweep.on_change = [this, view](size_t, OptionsField::value_t v) {
        view->set_spec_sweep(v);
    };

    field_rx_iq_phase_cal.set_range(0, hackrf_r9 ? 63 : 31);                       // max2839 has 6 bits [0..63],  max2837 has 5 bits [0..31]
    field_rx_iq_phase_cal.set_value(view->get_spec_iq_phase_calibration_value());  // using  accessor function of AnalogAudioView to read iq_phase_calibration_value from rx_audio.ini
    field_rx_iq_phase_cal.on_change = [this, view](int32_t v) {
        view->set_spec_iq_phase_calibration_value(v);  // using  accessor function of AnalogAudioView to write inside SPEC submenu, register value to max283x and save it to rx_audio.ini
    };

    view->set_spec_iq_phase_calibration_value(view->get_spec_iq_phase_calibration_value());  // initialize iq_phase_calibration in radio
}

/* PralineOptionsView *******************************************************/

#ifdef PRALINE
PralineOptionsView::PralineOptionsView(Rect parent_rect, const Style* style) {
    set_style(style);
    set_parent_rect(parent_rect);
    add_children({&label_sr, &options_sr, &label_dc, &options_dc,
                  &label_qi, &options_qi, &label_qs, &options_qs});

    // READ the current state from hardware
    fpga_reg_1 = radio::debug::fpga::register_read(1);

    // INITIALIZE UI WIDGETS based on read bits
    options_dc.set_by_value((fpga_reg_1 & 0x01) ? 1 : 0);  // Bit 0
    options_qi.set_by_value((fpga_reg_1 & 0x02) ? 1 : 0);  // Bit 1
    options_qs.set_by_value((fpga_reg_1 & 0x04) ? 1 : 0);  // Bit 2
    options_sr.set_value(receiver_model.sampling_rate());

    options_sr.on_change = [this](int32_t v) {
        receiver_model.set_sampling_rate(static_cast<uint32_t>(v));
        if (on_sampling_rate_changed)
            on_sampling_rate_changed();
    };
    options_dc.on_change = [this](size_t, OptionsField::value_t v) {
        if (v)
            fpga_reg_1 |= 0x01;
        else
            fpga_reg_1 &= ~0x01;
        update_fpga_ctrl();
    };

    options_qi.on_change = [this](size_t, OptionsField::value_t v) {
        if (v)
            fpga_reg_1 |= 0x02;
        else
            fpga_reg_1 &= ~0x02;
        update_fpga_ctrl();
    };

    options_qs.on_change = [this](size_t, OptionsField::value_t v) {
        if (v)
            fpga_reg_1 |= 0x04;
        else
            fpga_reg_1 &= ~0x04;
        update_fpga_ctrl();
    };
}

void PralineOptionsView::update_fpga_ctrl() {
    radio::debug::fpga::register_write(1, fpga_reg_1);
}
#endif

/* AnalogAudioView *******************************************************/

AnalogAudioView::AnalogAudioView(
    NavigationView& nav)
    : nav_(nav) {
    // A baseband image _must_ be running before add waterfall view.
    baseband::run_image(portapack::spi_flash::image_tag_wideband_spectrum);

    add_children({&rssi,
                  &channel,
                  &audio,
                  &field_frequency,
                  &field_lna,
                  &field_vga,
                  &options_modulation,
                  &field_volume,
                  &text_ctcss,
                  &record_view,
#ifdef PRALINE
                  &waterfall,
                  &button_pro
#else
                  &waterfall
#endif
    });

    // Filename Datetime and Frequency
    record_view.set_filename_date_frequency(true);

    text_rds_bar.set_style(Theme::getInstance()->fg_cyan);
    text_rds_bar.hidden(true);
    add_child(&text_rds_bar);
    std::memset(rds_ps, ' ', 8);
    rds_ps[8] = '\0';
    std::memset(rds_rt, ' ', 64);
    rds_rt[64] = '\0';

    // Flat quick-step bar on row 3; tapping an already-active button toggles its secondary step.
    Coord step_x = 0;
    for (size_t i = 0; i < kStepButtonCount; i++) {
        const Dim bw = (i + 1 == kStepButtonCount)
                           ? static_cast<Dim>(screen_width - step_x)
                           : static_cast<Dim>((static_cast<uint32_t>(kQuickSteps[i].width_240) * screen_width) / 240);
        step_buttons[i].set_parent_rect({step_x, UI_POS_Y(3), bw, UI_POS_HEIGHT(1)});
        step_buttons[i].set_text(kQuickSteps[i].label_a);
        step_buttons[i].on_select = [this, i](Button&) {
            const auto& def = kQuickSteps[i];
            const uint8_t bit = static_cast<uint8_t>(1U << i);
            const bool is_alt = (step_alt_mask & bit) != 0 && def.step_b != 0;
            const rf::Frequency shown_step = is_alt ? def.step_b : def.step_a;
            rf::Frequency next_step = shown_step;
            if (receiver_model.frequency_step() == shown_step && def.step_b != 0) {
                step_alt_mask ^= bit;
                next_step = is_alt ? def.step_a : def.step_b;
            }
            this->on_frequency_step_changed(next_step);
            this->field_frequency.focus();
        };
        add_child(&step_buttons[i]);
        step_x += bw;
    }

    field_frequency.set_snap_to_step(true);
    update_step_buttons(receiver_model.frequency_step());

    field_frequency.on_show_options = [this]() {
        this->on_show_options_frequency();
    };
    field_frequency.changing = [this](rf::Frequency frequency) {
        return this->on_frequency_changed(frequency);
    };
    field_frequency.entered = [this](rf::Frequency frequency) {
        this->set_frequency_absolute(frequency);
    };

    field_lna.on_show_options = [this]() {
        this->on_show_options_rf_gain();
    };

    field_vga.on_show_options = [this]() {
        this->on_show_options_rf_gain();
    };

    auto modulation = receiver_model.modulation();

    // This app doesn't handle "Capture" mode.
    if (modulation == ReceiverModel::Mode::Capture)
        modulation = ReceiverModel::Mode::SpectrumAnalysis;

    options_modulation.set_by_value(toUType(modulation));
    options_modulation.on_change = [this](size_t, OptionsField::value_t v) {
        this->on_modulation_changed(static_cast<ReceiverModel::Mode>(v));
    };
    options_modulation.on_show_options = [this]() {
        this->on_show_options_modulation();
    };

    record_view.on_error = [&nav](std::string message) {
        nav.display_modal("Error", message);
    };

    waterfall.on_select = [this](int32_t offset) {
        field_frequency.on_encoder(offset);
    };
    waterfall.set_live_tuning(true);
    waterfall.on_frame_sync = [this]() {
        this->on_waterfall_frame();
    };

    // SPEC with the spectrum analyzer engine: a new centre is a new sweep.
    // WFM: reset M4 RDS decoder and clear stale RDS text whenever tuning to a new frequency.
    field_frequency.updated = [this](rf::Frequency) {
        if (spec_an_sweep)
            start_spec_sweep();
        if (receiver_model.modulation() == ReceiverModel::Mode::WidebandFMAudio) {
            rds_generation++;
            baseband::reset_wfm_rds(rds_generation);
            reset_rds_state();
        }
    };

#ifdef PRALINE
    button_pro.on_select = [this](Button&) { this->on_show_options_praline(); };
#endif

    audio::output::start();

    // This call starts the correct baseband image to run
    // and sets the radio up as necessary for the given modulation.
    receiver_model.set_wfm_stereo(wfm_stereo != 0);
    sliding_center_frequency = receiver_model.target_frequency();
    on_modulation_changed(modulation);
}

AnalogAudioView::AnalogAudioView(
    NavigationView& nav,
    ReceiverModel::settings_t override)
    : AnalogAudioView(nav) {
    // Settings to override when launched from another app (versus from AppSettings .ini file)
    // TODO: Which other settings make sense to override?
    set_frequency_absolute(override.frequency_app_override);
    on_frequency_step_changed(override.frequency_step);
    options_modulation.set_by_value(toUType(override.mode));
}

size_t AnalogAudioView::get_spec_bw_index() {
    return spec_bw_index;
}

void AnalogAudioView::set_spec_bw(size_t index, uint32_t bw) {
    spec_bw_index = index;
    spec_bw = bw;

    if (spec_an_sweep) {
        start_spec_sweep();  // picks its own sampling rate and filter
        return;
    }

    baseband::set_spectrum(bw, spec_trigger);
    receiver_model.set_sampling_rate(bw);
    receiver_model.set_baseband_bandwidth(bw / 2);
}

uint8_t AnalogAudioView::get_zoom_factor(uint8_t mode) {  // define accessor functions inside AnalogAudioView to read zoom value
    if (mode == AM_MODULATION)
        return zoom_factor_am;
    else if (mode == AMFM_MODULATION)
        return zoom_factor_amfm;
    return 0;  // default if unsupported mode
}

void AnalogAudioView::set_zoom_factor(uint8_t mode, uint8_t zoom) {  // define accessor functions inside AnalogAudioView to write zoom value
    if (mode == AM_MODULATION)
        zoom_factor_am = zoom;
    else if (mode == AMFM_MODULATION)
        zoom_factor_amfm = zoom;
}

uint8_t AnalogAudioView::get_previous_AM_mode_option() {
    return previous_AM_mode_option;
}

void AnalogAudioView::set_previous_AM_mode_option(uint8_t mode) {
    previous_AM_mode_option = mode;
}

uint8_t AnalogAudioView::get_previous_zoom_option() {
    return previous_zoom;
}

void AnalogAudioView::set_previous_zoom_option(uint8_t zoom) {
    previous_zoom = zoom;
    if (sliding_enabled) {
        const int64_t offset = field_frequency.value() - sliding_center_frequency;
        const int32_t limit = sliding_limit();
        if (offset > limit || offset < -limit) {
            set_frequency_absolute(field_frequency.value());
        }
    }
}

uint8_t AnalogAudioView::get_spec_iq_phase_calibration_value() {  // define accessor functions inside AnalogAudioView to read iq_phase_calibration_value
    return iq_phase_calibration_value;
}

void AnalogAudioView::set_spec_iq_phase_calibration_value(uint8_t cal_value) {  // define accessor functions inside AnalogAudioView to write iq_phase_calibration_value
    iq_phase_calibration_value = cal_value;
    radio::set_rx_max283x_iq_phase_calibration(iq_phase_calibration_value);
}

uint16_t AnalogAudioView::get_spec_trigger() {
    return spec_trigger;
}

void AnalogAudioView::set_spec_trigger(uint16_t trigger) {
    spec_trigger = trigger;

    if (spec_an_sweep) {
        start_spec_sweep();
        return;
    }

    baseband::set_spectrum(spec_bw, spec_trigger);
}

uint8_t AnalogAudioView::get_spec_sweep() {
    return spec_sweep;
}

void AnalogAudioView::set_spec_sweep(uint8_t sweep) {
    if (sweep == spec_sweep)
        return;
    spec_sweep = sweep;

    if (spec_sweep_wanted()) {
        start_spec_sweep();
    } else if (spec_an_sweep) {
        // Back to the classic spectrum (stop_spec_sweep() configures it).
        stop_spec_sweep();
        receiver_model.set_sampling_rate(spec_bw);  // also retunes to the centre
        receiver_model.set_baseband_bandwidth(spec_bw / 2);
    }
}

bool AnalogAudioView::spec_sweep_wanted() const {
    return spec_sweep && (receiver_model.modulation() == ReceiverModel::Mode::SpectrumAnalysis);
}

void AnalogAudioView::start_spec_sweep() {
    if (!spec_an_sweep) {
        spec_an_sweep = std::make_unique<SpecSweep>();
        // The sweep waits for the M4 to discard samples until the synthesizers settle.
        radio::set_fast_retune(true);
    }
    auto& s = *spec_an_sweep;

    // Display bin j (left to right) sits at first + j * bw / 256, the bins of
    // the classic 256 point FFT. Near 0 Hz only the part above 0 is swept,
    // and the sweep may start a little higher still.
    const rf::Frequency first = receiver_model.target_frequency() - spec_bw / 2;
    const rf::Frequency last = first + static_cast<rf::Frequency>(spec_bw) * (spec_points - 1) / spec_points;
    spec_an::Sweep::Params params{};
    params.start = std::max<rf::Frequency>(first, 0);
    params.span = last - static_cast<rf::Frequency>(params.start);
    params.points = spec_points;
    params.avg = 1 + spec_trigger / 4;  // SP 0..63: 1..16 FFTs power-averaged per tune
    // One tune, so unpaced the M4 replies every few DMA buffers and the
    // replies starve the UI.
    params.frame_paced = true;

    s.power.fill(0);
    for (auto& acc : s.sum) acc.fill(0);
    s.sweeps.fill(0);
    s.next_acc = 0;
    s.level_offset = spec_level_offset[std::min<uint16_t>(spec_trigger, 63)];
    s.line_samples = 2048 * (spec_trigger + 1u);
    s.samples = 0;
    s.frame_at = chTimeNow();
    s.sweep.start(params);

    // Each display bin takes the swept point nearest to it, so the line stays
    // where the classic one is whatever was actually swept.
    const auto& swept = s.sweep.params();
    const rf::Frequency swept_start = swept.start;
    const rf::Frequency swept_span = swept.span;
    for (uint16_t j = 0; j < spec_points; j++) {
        const rf::Frequency f = first + static_cast<rf::Frequency>(spec_bw) * j / spec_points;
        if (f < swept_start || f > swept_start + swept_span) {
            s.bin_point[j] = -1;
        } else {
            const rf::Frequency x = ((f - swept_start) * (swept.points - 1) + swept_span / 2) / swept_span;
            s.bin_point[j] = static_cast<int16_t>(std::min<rf::Frequency>(x, swept.points - 1));
        }
    }
}

void AnalogAudioView::stop_spec_sweep() {
    if (!spec_an_sweep)
        return;
    spec_an_sweep->sweep.stop();
    // The M4 writes its points into the Sweep until it leaves sweep mode:
    // WidebandSpectrumConfig does that, and send_message() returns only once
    // the M4 has handled it. Only then can the Sweep be freed.
    baseband::set_spectrum(spec_bw, spec_trigger);
    spec_an_sweep.reset();
    radio::set_fast_retune(false);
}

void AnalogAudioView::on_spec_slice(const SpecAnSliceMessage& message) {
    if (!spec_an_sweep || !spec_an_sweep->sweep.sweeping()) return;
    auto& s = *spec_an_sweep;
    const int16_t* const src = s.sweep.accept(message);
    if (!src) return;

    const uint16_t end = std::min<uint16_t>(message.px_end, spec_points);
    for (uint16_t x = message.px_begin; x < end; x++)
        s.power[x] = s.sweep.power(src[x]);  // 5 units per dB, as the classic spectrum

    if (message.last && s.sweep.sweep_complete()) {
        // Sweeps go round the accumulators, so each line drawn in a frame
        // gets its own sweeps. 256 at most each, so the sum cannot overflow.
        const uint8_t a = s.next_acc;
        s.next_acc = (a + 1) % spec_lines;
        if (s.sweeps[a] < 256) {
            // Classic layout: db[0] is the centre bin, then the upper half, then the lower half.
            for (uint16_t j = 0; j < spec_points; j++) {
                const int16_t x = s.bin_point[j];
                s.sum[a][(j + spec_points / 2) % spec_points] += (x < 0) ? 0 : s.power[x];
            }
            s.sweeps[a]++;
        }
    }
}

void AnalogAudioView::on_waterfall_frame() {
    if (!spec_an_sweep)
        return;
    auto& s = *spec_an_sweep;
    s.sweep.on_frame();

    // As the classic, a line every (SP + 1) DMA buffers at the BW: SP sets
    // the speed. At most spec_lines per frame, as the classic's FIFO.
    const systime_t now = chTimeNow();
    const systime_t elapsed = std::min<systime_t>(now - s.frame_at, 100);  // frames stopped while hidden
    s.samples += static_cast<uint32_t>(static_cast<uint64_t>(elapsed) * spec_bw / CH_FREQUENCY);
    s.frame_at = now;
    uint32_t lines = s.samples / s.line_samples;
    if (lines == 0)
        return;
    // Accumulators fill in order from 0: `filled` hold sweeps.
    uint32_t filled = 0;
    while (filled < spec_lines && s.sweeps[filled])
        filled++;
    if (filled == 0) {
        s.samples = std::min(s.samples, spec_lines * s.line_samples);  // wait for a sweep, one frame's lines at most
        return;
    }
    s.samples -= lines * s.line_samples;
    lines = std::min<uint32_t>(lines, spec_lines);

    // Line l averages the accumulators a with a % distinct == l. Only fewer
    // sweeps than lines due (slow sweep, fast line rate) repeats a line.
    const uint32_t distinct = std::min(lines, filled);
    for (uint32_t l = 0; l < distinct; l++) {
        uint32_t count = 0;
        for (uint32_t a = l; a < filled; a += distinct)
            count += s.sweeps[a];
        for (uint16_t i = 0; i < spec_points; i++) {
            uint32_t total = 0;
            for (uint32_t a = l; a < filled; a += distinct)
                total += s.sum[a][i];
            s.line.db[i] = std::clamp<int32_t>(total / count + s.level_offset, 0, 255);
        }
        s.line.sampling_rate = spec_bw;
        const uint32_t repeat = lines / distinct + (l < lines % distinct ? 1 : 0);
        for (uint32_t r = 0; r < repeat; r++)
            waterfall.on_channel_spectrum(s.line);
    }
    for (auto& acc : s.sum) acc.fill(0);
    s.sweeps.fill(0);
    s.next_acc = 0;
}

AnalogAudioView::~AnalogAudioView() {
    wfm_options_view = nullptr;
    stop_spec_sweep();
    receiver_model.set_hidden_offset(0);
    audio::output::stop();
    receiver_model.disable();
    receiver_model.set_wfm_stereo(false);
    baseband::shutdown();
}

void AnalogAudioView::set_parent_rect(Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    update_waterfall_layout();
}

void AnalogAudioView::update_waterfall_layout() {
    const auto r = parent_rect();
    if (r.is_empty())
        return;
    const Dim top = header_height + (rds_active ? UI_POS_HEIGHT(1) : 0);
    waterfall.set_parent_rect({0, top, r.width(), static_cast<Dim>(r.height() - top)});
}

void AnalogAudioView::focus() {
    field_frequency.focus();
}

void AnalogAudioView::on_baseband_bandwidth_changed(uint32_t bandwidth_hz) {
    receiver_model.set_baseband_bandwidth(bandwidth_hz);
}

void AnalogAudioView::on_modulation_changed(ReceiverModel::Mode modulation) {
    waterfall.stop();
    reset_rds_state();
    update_modulation(modulation);
    on_show_options_modulation();
    waterfall.start();
}

void AnalogAudioView::remove_options_widget() {
    wfm_options_view = nullptr;
    if (options_widget) {
        remove_child(options_widget.get());
        options_widget.reset();
    }

    field_lna.set_style(nullptr);
    options_modulation.set_style(nullptr);
    field_frequency.set_style(nullptr);
}

void AnalogAudioView::set_options_widget(std::unique_ptr<Widget> new_widget) {
    remove_options_widget();

    if (new_widget) {
        options_widget = std::move(new_widget);
    } else {
        // TODO: Lame hack to hide options view due to my bad paint/damage algorithm.
        options_widget = std::make_unique<Rectangle>(options_view_rect, Theme::getInstance()->option_active->background);
    }
    add_child(options_widget.get());
}

void AnalogAudioView::on_show_options_frequency() {
    // Step is provided by the flat quick-step bar on row 3; hide the duplicate dropdown here.
    auto widget = std::make_unique<FrequencyOptionsView>(options_view_rect, Theme::getInstance()->option_active, false);

    widget->set_reference_ppm_correction(persistent_memory::correction_ppb() / 1000);
    widget->on_change_reference_ppm_correction = [this](int32_t v) {
        this->on_reference_ppm_correction_changed(v);
    };

    set_options_widget(std::move(widget));
    field_frequency.set_style(Theme::getInstance()->option_active);
}

void AnalogAudioView::on_show_options_rf_gain() {
    auto widget = std::make_unique<RadioGainOptionsView>(options_view_rect, Theme::getInstance()->option_active);

    set_options_widget(std::move(widget));
    field_lna.set_style(Theme::getInstance()->option_active);
}

void AnalogAudioView::on_show_options_modulation() {
    std::unique_ptr<Widget> widget;
    WFMOptionsView* new_wfm_view = nullptr;

    const auto modulation = receiver_model.modulation();
    switch (modulation) {
        case ReceiverModel::Mode::AMAudio:
            widget = std::make_unique<AMOptionsView>(this, options_view_rect, Theme::getInstance()->option_active);
            waterfall.show_audio_spectrum_view(false);
            text_ctcss.hidden(true);
            break;

        case ReceiverModel::Mode::NarrowbandFMAudio:
            widget = std::make_unique<NBFMOptionsView>(nbfm_view_rect, Theme::getInstance()->option_active);
            waterfall.show_audio_spectrum_view(false);
            text_ctcss.hidden(false);
            break;

        case ReceiverModel::Mode::WidebandFMAudio: {
            auto wfm_widget = std::make_unique<WFMOptionsView>(this, options_view_rect, Theme::getInstance()->option_active);
            wfm_widget->update_stereo_status(wfm_stereo != 0, stereo_locked, stereo_blend_pct);
            new_wfm_view = wfm_widget.get();
            widget = std::move(wfm_widget);
            waterfall.show_audio_spectrum_view(wfm_stereo == 0);
            text_ctcss.hidden(true);
            break;
        }

        case ReceiverModel::Mode::WFMAudioAMApt:
            widget = std::make_unique<WFMAMAptOptionsView>(options_view_rect, Theme::getInstance()->option_active);
            waterfall.show_audio_spectrum_view(true);
            text_ctcss.hidden(true);
            break;

        case ReceiverModel::Mode::AMAudioFMApt:
            widget = std::make_unique<AMFMAptOptionsView>(this, options_view_rect, Theme::getInstance()->option_active);
            waterfall.show_audio_spectrum_view(false);
            text_ctcss.hidden(true);
            break;

        case ReceiverModel::Mode::SpectrumAnalysis:
            widget = std::make_unique<SPECOptionsView>(this, nbfm_view_rect, Theme::getInstance()->option_active);
            waterfall.show_audio_spectrum_view(false);
            text_ctcss.hidden(true);
            break;

        default:
            chDbgPanic("Unhandled Mode");
            break;
    }

    set_options_widget(std::move(widget));
    wfm_options_view = new_wfm_view;
    if (wfm_options_view && rds_active) {
        update_rds_ui();
    }
    options_modulation.set_style(Theme::getInstance()->option_active);
}

void AnalogAudioView::update_step_buttons(rf::Frequency step) {
    for (size_t i = 0; i < kStepButtonCount; i++) {
        const auto& def = kQuickSteps[i];
        const uint8_t bit = static_cast<uint8_t>(1U << i);
        if (def.step_b != 0) {
            if (step == def.step_b) {
                step_alt_mask |= bit;
            } else if (step == def.step_a) {
                step_alt_mask &= static_cast<uint8_t>(~bit);
            }
        }
        const bool is_alt = (step_alt_mask & bit) != 0 && def.step_b != 0;
        const rf::Frequency shown_step = is_alt ? def.step_b : def.step_a;
        step_buttons[i].set_text(is_alt ? def.label_b : def.label_a);
        step_buttons[i].set_style(shown_step == step ? Theme::getInstance()->fg_green : Theme::getInstance()->fg_light);
    }
}

void AnalogAudioView::on_frequency_step_changed(rf::Frequency f) {
    receiver_model.set_frequency_step(f);
    field_frequency.set_step(f);
    update_step_buttons(f);
}

void AnalogAudioView::on_reference_ppm_correction_changed(int32_t v) {
    persistent_memory::set_correction_ppb(v * 1000);
}

void AnalogAudioView::update_modulation(ReceiverModel::Mode modulation) {
    audio::output::mute();
    record_view.stop();

    stop_spec_sweep();  // before its baseband goes
    baseband::shutdown();

    portapack::spi_flash::image_tag_t image_tag;
    switch (modulation) {
        case ReceiverModel::Mode::AMAudio:
            image_tag = portapack::spi_flash::image_tag_am_audio;
            break;
        case ReceiverModel::Mode::NarrowbandFMAudio:
            image_tag = portapack::spi_flash::image_tag_nfm_audio;
            break;
        case ReceiverModel::Mode::WidebandFMAudio:
            image_tag = portapack::spi_flash::image_tag_wfm_audio;
            break;
        case ReceiverModel::Mode::WFMAudioAMApt:
            image_tag = portapack::spi_flash::image_tag_wfm_audio;
            break;
        case ReceiverModel::Mode::AMAudioFMApt:
            image_tag = portapack::spi_flash::image_tag_am_audio;
            break;
        case ReceiverModel::Mode::SpectrumAnalysis:
            image_tag = portapack::spi_flash::image_tag_wideband_spectrum;
            break;
        default:
            chDbgPanic("Unhandled Mode");
            break;
    }

    baseband::run_image(image_tag);

    if (modulation == ReceiverModel::Mode::SpectrumAnalysis) {
        baseband::set_spectrum(spec_bw, spec_trigger);
    }

    const auto is_wideband_spectrum_mode = (modulation == ReceiverModel::Mode::SpectrumAnalysis);
    receiver_model.set_modulation(modulation);

    receiver_model.set_sampling_rate(is_wideband_spectrum_mode ? spec_bw : 3072000);
    receiver_model.set_baseband_bandwidth(is_wideband_spectrum_mode ? spec_bw / 2 : 1750000);

    reset_sliding_frequency(modulation);

    receiver_model.enable();

    if (modulation == ReceiverModel::Mode::WidebandFMAudio) {
        rds_generation++;
        baseband::reset_wfm_rds(rds_generation);
    }

    if (sliding_enabled) {
        baseband::set_audio_ddc_frequency(0);
    }

    // TODO: This doesn't belong here! There's a better way.
    size_t sampling_rate = 0;
    switch (modulation) {
        case ReceiverModel::Mode::AMAudio:
            sampling_rate = 12000;
            break;
        case ReceiverModel::Mode::NarrowbandFMAudio:
            sampling_rate = 24000;
            break;
        case ReceiverModel::Mode::WidebandFMAudio:
            sampling_rate = 48000;
            break;
        case ReceiverModel::Mode::WFMAudioAMApt:
            sampling_rate = 12000;
            break;
        case ReceiverModel::Mode::AMAudioFMApt:
            sampling_rate = 12000;
            break;
        default:
            break;
    }
    record_view.set_sampling_rate(sampling_rate);
    record_view.set_channels(
        (modulation == ReceiverModel::Mode::WidebandFMAudio && wfm_stereo != 0) ? 2 : 1);

    if (!is_wideband_spectrum_mode) {
        audio::output::unmute();
    }

    if (spec_sweep_wanted())
        start_spec_sweep();  // after enable(): takes over the classic set up above
}

void AnalogAudioView::handle_coded_squelch(uint32_t value) {
    text_ctcss.set(tone_key_string_by_value(value, text_ctcss.parent_rect().width() / 8));
}

void AnalogAudioView::set_wfm_stereo(bool enabled) {
    if (record_view.is_active()) {
        record_view.stop();
    }
    wfm_stereo = enabled ? 1 : 0;
    stereo_locked = false;
    stereo_blend_pct = 0;
    receiver_model.set_wfm_stereo(enabled);
    if (receiver_model.modulation() == ReceiverModel::Mode::WidebandFMAudio) {
        rds_generation++;
        baseband::reset_wfm_rds(rds_generation);
        reset_rds_state();
        waterfall.show_audio_spectrum_view(!enabled);
        record_view.set_channels(enabled ? 2 : 1);
    }
    if (wfm_options_view) {
        wfm_options_view->update_stereo_status(enabled, false, 0);
    }
}

void AnalogAudioView::handle_stereo_status(bool locked, uint8_t blend_pct) {
    stereo_locked = locked;
    stereo_blend_pct = blend_pct;
    if (wfm_options_view) {
        wfm_options_view->update_stereo_status(wfm_stereo != 0, locked, blend_pct);
    }
}

void AnalogAudioView::reset_rds_state() {
    const bool was_active = rds_active;
    rds_active = false;
    rds_ps_valid = false;
    rds_rt_valid = false;
    rds_pi = 0;
    rds_last_ab = -1;
    std::memset(rds_ps, ' ', 8);
    rds_ps[8] = '\0';
    std::memset(rds_rt, ' ', 64);
    rds_rt[64] = '\0';
    text_rds_bar.set("");
    text_rds_bar.hidden(true);
    if (wfm_options_view) {
        wfm_options_view->update_rds_ps("");
    }
    if (was_active) {
        update_waterfall_layout();
    }
}

void AnalogAudioView::update_rds_ui() {
    if (!rds_active)
        return;

    if (wfm_options_view) {
        if (rds_ps_valid) {
            wfm_options_view->update_rds_ps(std::string(rds_ps, 8));
        } else {
            wfm_options_view->update_rds_ps("PI:" + to_string_hex(rds_pi, 4));
        }
    }

    std::string bar;
    if (rds_rt_valid) {
        // IEC 62106: 0x0D ('\r') terminates RadioText messages shorter than 64 chars.
        size_t end = 64;
        for (size_t i = 0; i < 64; i++) {
            if (rds_rt[i] == '\r') {
                end = i;
                break;
            }
        }
        size_t start = 0;
        while (start < end && rds_rt[start] == ' ') start++;
        while (end > start && rds_rt[end - 1] == ' ') end--;
        if (end > start) {
            const size_t max_chars = static_cast<size_t>(screen_width / 8);
            const size_t len = (end - start > max_chars) ? max_chars : (end - start);
            bar.assign(rds_rt + start, len);
        }
    }
    if (bar.empty()) {
        bar = "RDS PI:" + to_string_hex(rds_pi, 4);
        if (rds_ps_valid) {
            bar += " PS:";
            bar.append(rds_ps, 8);
        }
    }
    text_rds_bar.set(bar);
}

void AnalogAudioView::handle_rds_group(const RDSGroupMessage& msg) {
    if (receiver_model.modulation() != ReceiverModel::Mode::WidebandFMAudio)
        return;

    // Ignore debug/partial frames and any queued groups from a previous tune/generation.
    if (msg.is_debug || msg.debug_2 != rds_generation)
        return;

    const bool first_activate = !rds_active;
    if (rds_active && msg.block_a != rds_pi) {
        // Programme changed on the same frequency: clear stale PS/RT before assembling.
        rds_ps_valid = false;
        rds_rt_valid = false;
        rds_last_ab = -1;
        std::memset(rds_ps, ' ', 8);
        std::memset(rds_rt, ' ', 64);
    }
    rds_active = true;
    rds_pi = msg.block_a;

    const uint8_t group_type = (msg.block_b >> 12) & 0x0F;
    const uint8_t group_ver = (msg.block_b >> 11) & 0x01;

    if (group_type == 0) {
        const uint8_t seg = msg.block_b & 0x03;
        const char c1 = static_cast<char>((msg.block_d >> 8) & 0xFF);
        const char c2 = static_cast<char>(msg.block_d & 0xFF);
        if (c1 >= 32 && c1 <= 126) rds_ps[seg * 2] = c1;
        if (c2 >= 32 && c2 <= 126) rds_ps[seg * 2 + 1] = c2;
        rds_ps_valid = true;
    } else if (group_type == 2) {
        const uint8_t seg = msg.block_b & 0x0F;
        const int8_t ab = static_cast<int8_t>((msg.block_b >> 4) & 0x01);
        if (rds_last_ab != -1 && ab != rds_last_ab) {
            std::memset(rds_rt, ' ', 64);
        }
        rds_last_ab = ab;

        if (group_ver == 0 && !msg.is_c_prime) {
            const char cs[4] = {
                static_cast<char>((msg.block_c >> 8) & 0xFF),
                static_cast<char>(msg.block_c & 0xFF),
                static_cast<char>((msg.block_d >> 8) & 0xFF),
                static_cast<char>(msg.block_d & 0xFF)};
            for (size_t i = 0; i < 4; i++) {
                if ((cs[i] >= 32 && cs[i] <= 126) || cs[i] == '\r') rds_rt[seg * 4 + i] = cs[i];
            }
            rds_rt_valid = true;
        } else if (group_ver == 1 && seg < 16) {
            const char c1 = static_cast<char>((msg.block_d >> 8) & 0xFF);
            const char c2 = static_cast<char>(msg.block_d & 0xFF);
            if ((c1 >= 32 && c1 <= 126) || c1 == '\r') rds_rt[seg * 2] = c1;
            if ((c2 >= 32 && c2 <= 126) || c2 == '\r') rds_rt[seg * 2 + 1] = c2;
            rds_rt_valid = true;
        }
    }

    if (first_activate) {
        text_rds_bar.hidden(false);
        update_waterfall_layout();
    }
    update_rds_ui();
}

void AnalogAudioView::on_freqchg(int64_t freq) {
    set_frequency_absolute(freq);
}

void AnalogAudioView::set_frequency_absolute(rf::Frequency frequency) {
    if (!sliding_enabled) {
        field_frequency.set_value(frequency);
        return;
    }

    const bool window_changed = (sliding_center_frequency != frequency);
    sliding_center_frequency = frequency;
    if (window_changed)
        waterfall.clear();

    /* set_value() does not call on_change when the displayed frequency is
     * already equal, so reset the hardware and DDC explicitly in that case. */
    if (field_frequency.value() == frequency) {
        receiver_model.set_target_frequency_with_hidden_offset(frequency, 0);
        baseband::set_audio_ddc_frequency(0);
    } else {
        field_frequency.set_value(frequency);
    }
}

int32_t AnalogAudioView::sliding_limit() const {
    if (receiver_model.modulation() != ReceiverModel::Mode::AMAudio)
        return sliding_limit_zoom_x1;

    switch (previous_zoom) {
        case (int)AMSpectrumZoomOption::X2:
            return sliding_limit_zoom_x2;
        case (int)AMSpectrumZoomOption::X3:
            return sliding_limit_zoom_x3;
        case (int)AMSpectrumZoomOption::X4:
            return sliding_limit_zoom_x4;
        default:
            return sliding_limit_zoom_x1;
    }
}

int32_t AnalogAudioView::sliding_flip_offset() const {
    return (sliding_limit() * 5) / 7;
}

void AnalogAudioView::reset_sliding_frequency(ReceiverModel::Mode modulation) {
    sliding_enabled =
        modulation == ReceiverModel::Mode::AMAudio ||
        modulation == ReceiverModel::Mode::NarrowbandFMAudio;
    sliding_center_frequency = receiver_model.target_frequency();

    /* AMFM keeps its existing Wefax offset; paged DDC window applies to AM and NFM. */
    receiver_model.set_hidden_offset(
        modulation == ReceiverModel::Mode::AMAudioFMApt ? -2200 : 0);
}

bool AnalogAudioView::on_frequency_changed(rf::Frequency frequency) {
    if (!sliding_enabled)
        return false;

    const int32_t limit = sliding_limit();
    int64_t offset = frequency - sliding_center_frequency;
    bool page_flipped = false;

    if (offset > limit || offset < -limit) {
        page_flipped = true;
        if (offset > 2 * limit || offset < -2 * limit) {
            // Large jump (e.g. 1 MHz step): re-center cleanly on the new frequency.
            sliding_center_frequency = frequency;
            offset = 0;
        } else if (offset > limit) {
            // Flip to the next whole band page on the right with boundary hysteresis.
            const int32_t target_offset = -sliding_flip_offset();
            sliding_center_frequency = frequency - target_offset;
            offset = target_offset;
        } else {
            // Flip to the next whole band page on the left with boundary hysteresis.
            const int32_t target_offset = sliding_flip_offset();
            sliding_center_frequency = frequency - target_offset;
            offset = target_offset;
        }
    }

    if (page_flipped)
        waterfall.clear();

    /* Store the displayed frequency and retune the hardware centre atomically. */
    receiver_model.set_target_frequency_with_hidden_offset(
        frequency, sliding_center_frequency - frequency);
    baseband::set_audio_ddc_frequency(static_cast<int32_t>(offset));
    return true;
}

#ifdef PRALINE
void AnalogAudioView::on_show_options_praline() {
    auto widget = std::make_unique<PralineOptionsView>(options_view_rect, Theme::getInstance()->option_active);
    widget->on_sampling_rate_changed = [this]() {
        // FST SPEC picks its rate from BW: the sweep would be read at the wrong
        // rate, so put its own back.
        if (spec_an_sweep) {
            spec_an_sweep->sweep.invalidate_rates();
            start_spec_sweep();
        }
    };
    set_options_widget(std::move(widget));
}
#endif

} /* namespace ui */
