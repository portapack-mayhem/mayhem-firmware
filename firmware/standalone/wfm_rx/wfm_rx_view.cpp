// SPDX-License-Identifier: GPL-2.0-or-later
#include "wfm_rx_view.hpp"

WfmRxView::WfmRxView(ui::Context& context, const ui::Rect parent_rect, WfmRxIPC& ipc)
    : ui::View{parent_rect},
      context_{context},
      ipc_{ipc} {
    set_style(ui::Theme::getInstance()->bg_darkest);

    // Adjust meter/status widths to runtime screen_width (supports 240px and 320px displays)
    const ui::Coord bar_w = static_cast<ui::Coord>(parent_rect.width() - 16);
    bar_rf.set_parent_rect({8, 92, bar_w, 12});
    bar_audio.set_parent_rect({8, 130, bar_w, 12});
    text_bb_status.set_parent_rect({8, 200, bar_w, 16});
    text_telemetry.set_parent_rect({8, 220, bar_w, 16});
    text_hint.set_parent_rect({8, static_cast<ui::Coord>(parent_rect.height() - 22), bar_w, 16});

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

    text_banner.set_style(ui::Theme::getInstance()->fg_cyan);
    text_hint.set_style(ui::Theme::getInstance()->fg_light);

    // Default tuning: 103.3 MHz, 100 kHz step, Amp=0, LNA=32, VGA=32, Stereo 200k
    field_frequency.set_step(100'000LL);
    field_frequency.set_value(kDefaultFrequencyHz, false);
    field_rf_amp.set_value(rf_amp_ ? 1 : 0, false);
    field_lna.set_value(lna_db_, false);
    field_vga.set_value(vga_db_, false);
    field_volume.set_value(_api && _api->audio_get_volume ? _api->audio_get_volume() : 50, false);
    field_step.set_by_value(100'000);
    field_bw.set_by_value(0);
    field_stereo.set_by_value(1);

    field_frequency.on_change = [this](rf::Frequency f) {
        tune_frequency(f);
        update_station_banner();
    };

    field_rf_amp.on_change = [this](int32_t v) {
        rf_amp_ = (v != 0);
        apply_gains();
    };

    field_lna.on_change = [this](int32_t v) {
        lna_db_ = static_cast<int8_t>(v);
        apply_gains();
    };

    field_vga.on_change = [this](int32_t v) {
        vga_db_ = static_cast<int8_t>(v);
        apply_gains();
    };

    field_volume.on_change = [this](int32_t v) {
        if (_api && _api->audio_set_volume) {
            _api->audio_set_volume(static_cast<uint8_t>(v));
        }
    };

    field_step.on_change = [this](size_t, ui::OptionsField::value_t v) {
        field_frequency.set_step(static_cast<rf::Frequency>(v));
    };

    field_bw.on_change = [this](size_t, ui::OptionsField::value_t v) {
        bw_index_ = static_cast<uint8_t>(v);
        push_baseband_config();
    };

    field_stereo.on_change = [this](size_t, ui::OptionsField::value_t v) {
        stereo_en_ = (v != 0);
        push_baseband_config();
    };

    btn_step_down.on_select = [this](ui::Button&) {
        field_frequency.set_value(field_frequency.value() - 100'000LL);
    };

    btn_default_freq.on_select = [this](ui::Button&) {
        field_frequency.set_value(kDefaultFrequencyHz);
    };

    btn_step_up.on_select = [this](ui::Button&) {
        field_frequency.set_value(field_frequency.value() + 100'000LL);
    };

    btn_mute.on_select = [this](ui::Button&) {
        if (!_api) return;
        audio_muted_ = !audio_muted_;
        if (audio_muted_) {
            _api->audio_output_stop();
            btn_mute.set_text("Play");
        } else {
            _api->audio_output_start(WfmRxIPC::kAudioSampleRate);
            btn_mute.set_text("Mute");
        }
    };

    update_station_banner();
    start_receiver();
}

WfmRxView::~WfmRxView() {
    stop_receiver();
    ui::Theme::destroy();
}

void WfmRxView::focus() {
    field_frequency.focus();
}

void WfmRxView::start_receiver() {
    if (!_api) return;

    ipc_ = {};
    ipc_.bw_index = bw_index_;
    ipc_.stereo_en = stereo_en_ ? 1U : 0U;
    ipc_.config_seq = 1U;

    bb_running_ = _api->baseband_start_file(kBasebandPath, &ipc_, sizeof(ipc_));
    if (!bb_running_) {
        text_bb_status.set_style(ui::Theme::getInstance()->fg_red);
        text_bb_status.set("BB ERR: /APPS/wfm_rx.ppbb");
        return;
    }

    standalone_radio_config_t cfg{};
    cfg.frequency_hz = static_cast<uint64_t>(field_frequency.value() + WfmRxIPC::kTuningOffsetHz);
    cfg.sample_rate_hz = WfmRxIPC::kBasebandSampleRate;
    cfg.baseband_bandwidth_hz = kDefaultBandwidthHz;
    cfg.direction = STANDALONE_RADIO_RX;
    cfg.rf_amp = rf_amp_ ? 1U : 0U;
    cfg.lna_gain_db = lna_db_;
    cfg.vga_gain_db = vga_db_;
    cfg.tx_gain_db = 0;
    cfg.antenna_bias = 0;

    radio_running_ = _api->radio_enable(&cfg);
    _api->audio_output_start(WfmRxIPC::kAudioSampleRate);

    text_bb_status.set_style(ui::Theme::getInstance()->fg_green);
    text_bb_status.set(radio_running_ ? "BB: wfm_rx.ppbb  RX ON" : "BB: OK  RX ERR");
}

void WfmRxView::stop_receiver() {
    if (!_api) return;
    _api->audio_output_stop();
    _api->baseband_stop();
    _api->radio_disable();
    bb_running_ = false;
    radio_running_ = false;
}

void WfmRxView::tune_frequency(rf::Frequency target_hz) {
    if (!_api || !radio_running_) return;
    const int64_t tuned = target_hz + WfmRxIPC::kTuningOffsetHz;
    if (tuned > 0) {
        _api->radio_set_frequency(static_cast<uint64_t>(tuned));
    }
}

void WfmRxView::apply_gains() {
    if (!_api || !radio_running_) return;
    _api->radio_set_rx_gains(rf_amp_, lna_db_, vga_db_);
}

void WfmRxView::push_baseband_config() {
    if (!_api || !bb_running_) return;
    ipc_.bw_index = bw_index_;
    ipc_.stereo_en = stereo_en_ ? 1U : 0U;
    ipc_.config_seq = ipc_.config_seq + 1U;
    _api->baseband_signal();
}

void WfmRxView::update_station_banner() {
    text_banner.set("WFM " + to_string_short_freq(static_cast<uint64_t>(field_frequency.value())) + " MHz");
}

void WfmRxView::update_telemetry_ui() {
    bar_rf.set_value(ipc_.rf_level);
    bar_audio.set_value(ipc_.audio_level);

    if (!stereo_en_) {
        text_stereo_state.set_style(ui::Theme::getInstance()->fg_light);
        text_stereo_state.set("MONO");
    } else if (ipc_.stereo_locked) {
        text_stereo_state.set_style(ui::Theme::getInstance()->fg_green);
        text_stereo_state.set("STEREO");
    } else {
        text_stereo_state.set_style(ui::Theme::getInstance()->fg_yellow);
        text_stereo_state.set("AUTO");
    }

    text_telemetry.set(
        "Blk:" + to_string_dec_uint(ipc_.audio_blocks) +
        " St:" + to_string_dec_uint(ipc_.stereo_blend) + "%");
}

void WfmRxView::on_baseband_event() {
    if (bb_running_) {
        update_telemetry_ui();
    }
}
