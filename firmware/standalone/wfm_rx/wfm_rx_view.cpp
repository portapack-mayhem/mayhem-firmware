// SPDX-License-Identifier: GPL-2.0-or-later
#include "wfm_rx_view.hpp"

using namespace portapack;
using namespace ui;

WfmRxIPC WfmRxView::ipc_{};

WfmRxView::WfmRxView(Context& context, const Rect parent_rect)
    : standalone::AppView{context, parent_rect} {
    // Adjust meter/status widths to runtime screen_width (supports 240px and 320px displays)
    const Coord bar_w = static_cast<Coord>(parent_rect.width() - 16);
    bar_rf.set_parent_rect({8, 92, bar_w, 12});
    bar_audio.set_parent_rect({8, 130, bar_w, 12});
    text_bb_status.set_parent_rect({8, 200, bar_w, 16});
    text_telemetry.set_parent_rect({8, 220, bar_w, 16});
    text_hint.set_parent_rect({8, static_cast<Coord>(parent_rect.height() - 22), bar_w, 16});

    add_children({
        &field_frequency,
        &top_labels,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &field_volume,
        &opt_labels,
        &field_step,
        &field_bw,
        &field_stereo,
        &text_banner,
        &text_stereo_state,
        &label_rf,
        &bar_rf,
        &label_audio,
        &bar_audio,
        &btn_step_down,
        &btn_default_freq,
        &btn_step_up,
        &btn_mute,
        &text_bb_status,
        &text_telemetry,
        &text_hint,
    });

    text_banner.set_style(Theme::getInstance()->fg_cyan);
    text_hint.set_style(Theme::getInstance()->fg_light);

    // Default tuning: 103.3 MHz, 100 kHz step, Stereo 200k
    // (field_rf_amp, field_lna, field_vga, field_volume are already wired to receiver_model)
    field_frequency.set_step(100'000LL);
    field_frequency.set_value(kDefaultFrequencyHz);
    field_frequency.updated = [this](rf::Frequency) {
        update_station_banner();
    };

    field_step.set_by_value(100'000);
    field_bw.set_by_value(0);
    field_stereo.set_by_value(1);

    field_step.on_change = [this](size_t, OptionsField::value_t v) {
        field_frequency.set_step(static_cast<rf::Frequency>(v));
    };

    field_bw.on_change = [this](size_t, OptionsField::value_t v) {
        bw_index_ = static_cast<uint8_t>(v);
        push_baseband_config();
    };

    field_stereo.on_change = [this](size_t, OptionsField::value_t v) {
        stereo_en_ = (v != 0);
        push_baseband_config();
    };

    btn_step_down.on_select = [this](Button&) {
        field_frequency.set_value(field_frequency.value() - 100'000LL);
    };

    btn_default_freq.on_select = [this](Button&) {
        field_frequency.set_value(kDefaultFrequencyHz);
    };

    btn_step_up.on_select = [this](Button&) {
        field_frequency.set_value(field_frequency.value() + 100'000LL);
    };

    btn_mute.on_select = [this](Button&) {
        audio_muted_ = !audio_muted_;
        if (audio_muted_) {
            audio::output::stop();
            btn_mute.set_text("Play");
        } else {
            audio::output::start();
            btn_mute.set_text("Mute");
        }
    };

    update_station_banner();

    // Start standalone WFM baseband + radio + 48 kHz audio (Mayhem-style API)
    ipc_ = {};
    ipc_.bw_index = bw_index_;
    ipc_.stereo_en = stereo_en_ ? 1U : 0U;
    ipc_.config_seq = 1U;

    if (!baseband::run_image(kBasebandPath, ipc_)) {
        text_bb_status.set_style(Theme::getInstance()->fg_red);
        text_bb_status.set("BB ERR: /APPS/wfm_rx.ppbb");
        return;
    }

    receiver_model.set_sampling_rate(WfmRxIPC::kBasebandSampleRate);
    receiver_model.set_baseband_bandwidth(kDefaultBandwidthHz);
    const bool rx_ok = receiver_model.enable();

    audio::set_rate(audio::Rate::Hz_48000);
    audio::output::start();

    text_bb_status.set_style(Theme::getInstance()->fg_green);
    text_bb_status.set(rx_ok ? "BB: wfm_rx.ppbb  RX ON" : "BB: OK  RX ERR");
}

WfmRxView::~WfmRxView() {
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
}

void WfmRxView::focus() {
    field_frequency.focus();
}

void WfmRxView::push_baseband_config() {
    if (!baseband::is_image_running()) return;
    ipc_.bw_index = bw_index_;
    ipc_.stereo_en = stereo_en_ ? 1U : 0U;
    ipc_.config_seq = ipc_.config_seq + 1U;
    baseband::signal();
}

void WfmRxView::update_station_banner() {
    text_banner.set("WFM " + to_string_short_freq(static_cast<uint64_t>(field_frequency.value())) + " MHz");
}

void WfmRxView::update_telemetry_ui() {
    bar_rf.set_value(ipc_.rf_level);
    bar_audio.set_value(ipc_.audio_level);

    if (!stereo_en_) {
        text_stereo_state.set_style(Theme::getInstance()->fg_light);
        text_stereo_state.set("MONO");
    } else if (ipc_.stereo_locked) {
        text_stereo_state.set_style(Theme::getInstance()->fg_green);
        text_stereo_state.set("STEREO");
    } else {
        text_stereo_state.set_style(Theme::getInstance()->fg_yellow);
        text_stereo_state.set("AUTO");
    }

    text_telemetry.set(
        "Blk:" + to_string_dec_uint(ipc_.audio_blocks) +
        " St:" + to_string_dec_uint(ipc_.stereo_blend) + "%");
}

void WfmRxView::on_baseband_event() {
    if (baseband::is_image_running()) {
        update_telemetry_ui();
    }
}
