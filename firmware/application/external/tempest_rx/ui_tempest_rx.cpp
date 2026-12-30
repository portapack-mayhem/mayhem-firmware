#include "ui_tempest_rx.hpp"

#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::tempest_rx {

namespace {

struct VideoPreset {
    char name[12];
    uint32_t px_khz;
    uint32_t hsync_dhz;
    uint32_t vsync_chz;
    uint8_t def_harm;
};

constexpr VideoPreset kPresets[10] = {
    {"640x480@60", 25175u, 314688u, 5994u, 6u},
    {"800x600@60", 40000u, 378788u, 6032u, 4u},
    {"1024x768@60", 65000u, 483631u, 6000u, 3u},
    {"1280x720@60", 74250u, 450000u, 6000u, 3u},
    {"1366x768@60", 85500u, 477121u, 5979u, 3u},
    {"1280x1024", 108000u, 639810u, 6002u, 3u},
    {"1080p@60", 148500u, 675000u, 6000u, 3u},
    {"1080p@75", 174500u, 838942u, 7497u, 2u},
    {"1080p@144", 325080u, 1562885u, 14405u, 1u},
    {"PAL 576i", 13500u, 156250u, 5000u, 10u},
};

constexpr char kAmpLabels[2][4] = {"OFF", "ON"};
constexpr char kAvgLabels[5][4] = {"1x", "2x", "4x", "8x", "16x"};
constexpr char kPalLabels[4][6] = {"Gray", "Green", "Amber", "Inv"};
constexpr char kSkewStepLabels[4][4] = {"1", "4", "16", "64"};
constexpr int32_t kSkewSteps[4] = {1, 4, 16, 64};

constexpr uint32_t kBandMinHz = 100000000u;
constexpr uint32_t kBandMaxHz = 800000000u;
constexpr uint32_t kBandStepHz = 4000000u;
constexpr uint8_t kScanDwellTicks = 5u;

[[gnu::noinline]] void set_text_cstr(Text& w, const char* s) {
    w.set(s);
}

[[gnu::noinline]] void set_btn_cstr(Button& w, const char* s) {
    w.set_text(s);
}

char* put_str(char* p, const char* s) {
    while (*s != '\0') {
        *p++ = *s++;
    }
    *p = '\0';
    return p;
}

char* put_uint(char* p, uint32_t v, size_t width = 0u, char pad = ' ') {
    char tmp[12];
    size_t n = 0u;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n < width) {
        *p++ = pad;
        --width;
    }
    while (n > 0u) {
        *p++ = tmp[--n];
    }
    *p = '\0';
    return p;
}

ui::Color map_palette(uint8_t v, uint8_t pal_idx) {
    if (pal_idx == 1u) {
        return Color(static_cast<uint8_t>(v >> 3), v, static_cast<uint8_t>(v >> 3));
    }
    if (pal_idx == 2u) {
        return Color(v, static_cast<uint8_t>((static_cast<uint32_t>(v) * 170u) >> 8), 0u);
    }
    return Color(v, v, v);
}

}  // namespace

void TempestCanvasWidget::paint(Painter& painter) {
    const Rect r = screen_rect();
    painter.fill_rectangle(r, Color::black());
    painter.draw_rectangle(r, Color::dark_grey());
}

void TempestCanvasWidget::render_slice(uint8_t slice_idx, const uint8_t* data_4x128, uint8_t pal_idx, int32_t skew) {
    if (slice_idx >= 32u) {
        return;
    }
    const Rect r = screen_rect();
    if (r.width() <= 4 || r.height() <= 4) {
        return;
    }
    Dim pw = static_cast<Dim>(r.width() - 2);
    const Dim ph = static_cast<Dim>(r.height() - 2);
    if (pw > 320) {
        pw = 320;
    }
    const Coord ox = static_cast<Coord>(r.left() + (r.width() - pw) / 2);
    const Coord oy = static_cast<Coord>(r.top() + 1);
    const uint32_t x_inc = (128u << 16) / static_cast<uint32_t>(pw);

    ui::Color line_px[320];

    for (size_t dr = 0u; dr < 4u; ++dr) {
        const size_t src_y = static_cast<size_t>(slice_idx) * 4u + dr;
        const Dim y0 = static_cast<Dim>((src_y * static_cast<size_t>(ph)) >> 7);
        const Dim y1 = static_cast<Dim>(((src_y + 1u) * static_cast<size_t>(ph)) >> 7);
        if (y1 <= y0) {
            continue;
        }
        const uint8_t* const src_row = data_4x128 + dr * 128u;
        uint32_t x_acc = static_cast<uint32_t>(static_cast<int32_t>(src_y) * skew) << 9;
        for (Dim px = 0; px < pw; ++px) {
            line_px[px] = map_palette(src_row[(x_acc >> 16) & 127u], pal_idx);
            x_acc += x_inc;
        }
        for (Dim dy = y0; dy < y1; ++dy) {
            portapack::display.render_line({ox, static_cast<Coord>(oy + dy)}, static_cast<uint16_t>(pw), line_px);
        }
    }
}

TempestRxView::TempestRxView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &field_freq,
        &lbl_lna,
        &field_lna,
        &lbl_vga,
        &field_vga,
        &lbl_amp,
        &field_amp,
        &field_mode,
        &lbl_x,
        &field_harm,
        &lbl_avg,
        &field_avg,
        &field_pal,
        &lbl_h,
        &field_h_off,
        &lbl_v,
        &field_v_off,
        &lbl_xs,
        &field_x_shift,
        &lbl_ys,
        &field_y_shift,
        &lbl_skew,
        &field_skew,
        &lbl_skew_step,
        &field_skew_step,
        &button_scan_harm,
        &button_scan_band,
        &button_zero,
        &text_info,
        &canvas,
    });

    lbl_lna.set_style(Theme::getInstance()->fg_light);
    lbl_vga.set_style(Theme::getInstance()->fg_light);
    lbl_amp.set_style(Theme::getInstance()->fg_light);
    lbl_x.set_style(Theme::getInstance()->fg_cyan);
    lbl_avg.set_style(Theme::getInstance()->fg_light);
    lbl_h.set_style(Theme::getInstance()->fg_yellow);
    lbl_v.set_style(Theme::getInstance()->fg_yellow);
    lbl_xs.set_style(Theme::getInstance()->fg_cyan);
    lbl_ys.set_style(Theme::getInstance()->fg_cyan);
    lbl_skew.set_style(Theme::getInstance()->fg_cyan);
    lbl_skew_step.set_style(Theme::getInstance()->fg_light);
    text_info.set_style(Theme::getInstance()->fg_light);

    populate_options();

    if (mode_idx_ >= kPresetCount) mode_idx_ = 6u;
    if (harm_num_ < 1u || harm_num_ > 12u) harm_num_ = kPresets[mode_idx_].def_harm;
    if (avg_idx_ > 4u) avg_idx_ = 2u;
    if (pal_idx_ > 3u) pal_idx_ = 0u;
    if (x_shift_ < 0 || x_shift_ > 127) x_shift_ = 0;
    if (y_shift_ < 0 || y_shift_ > 127) y_shift_ = 0;
    if (skew_ < -1024 || skew_ > 1024) skew_ = 0;

    if (!settings_.loaded()) {
        receiver_model.set_lna(32);
        receiver_model.set_vga(32);
        receiver_model.set_rf_amp(true);
    }

    syncing_ = true;
    field_lna.set_value(receiver_model.lna());
    field_vga.set_value(receiver_model.vga());
    field_amp.set_selected_index(receiver_model.rf_amp() ? 1u : 0u, false);
    field_mode.set_selected_index(mode_idx_, false);
    field_harm.set_value(harm_num_);
    field_avg.set_selected_index(avg_idx_, false);
    field_pal.set_selected_index(pal_idx_, false);
    field_h_off.set_value(h_off_dhz_);
    field_v_off.set_value(v_off_chz_);
    field_x_shift.set_value(x_shift_);
    field_y_shift.set_value(y_shift_);
    field_skew.set_value(skew_);
    field_skew.set_step(kSkewSteps[skew_step_idx_]);
    field_skew_step.set_selected_index(skew_step_idx_, false);
    field_freq.set_step(100000);
    apply_preset_harmonic(true);
    syncing_ = false;

    field_freq.on_change = [this](rf::Frequency f) {
        if (syncing_) return;
        if (scan_mode_ != ScanMode::Off) {
            stop_scan(false);
        }
        cur_freq_ = f;
        receiver_model.set_target_frequency(cur_freq_);
        send_rx_config(true, true);
        refresh_info();
    };

    field_freq.on_edit = [this]() {
        if (scan_mode_ != ScanMode::Off) {
            stop_scan(false);
        }
        auto new_view = nav_.push<FrequencyKeypadView>(cur_freq_);
        new_view->on_changed = [this](rf::Frequency f) {
            tune_frequency(f);
            send_rx_config(true, true);
            refresh_info();
        };
    };

    field_lna.on_change = [](int32_t v) {
        receiver_model.set_lna(static_cast<uint8_t>(v));
    };

    field_vga.on_change = [](int32_t v) {
        receiver_model.set_vga(static_cast<uint8_t>(v));
    };

    field_amp.on_change = [](size_t, OptionsField::value_t v) {
        receiver_model.set_rf_amp(v != 0);
    };

    field_mode.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        if (scan_mode_ != ScanMode::Off) {
            stop_scan(false);
        }
        mode_idx_ = static_cast<uint8_t>(idx);
        harm_num_ = kPresets[mode_idx_].def_harm;
        h_off_dhz_ = 0;
        v_off_chz_ = 0;
        syncing_ = true;
        field_harm.set_value(harm_num_);
        field_h_off.set_value(0);
        field_v_off.set_value(0);
        apply_preset_harmonic(true);
        syncing_ = false;
        send_rx_config(true, true);
        refresh_info();
    };

    field_harm.on_change = [this](int32_t v) {
        if (syncing_) return;
        if (scan_mode_ != ScanMode::Off) {
            stop_scan(false);
        }
        harm_num_ = static_cast<uint8_t>(v);
        syncing_ = true;
        apply_preset_harmonic(true);
        syncing_ = false;
        send_rx_config(true, true);
        refresh_info();
    };

    field_avg.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        avg_idx_ = static_cast<uint8_t>(idx);
        send_rx_config(false, false);
        refresh_info();
    };

    field_pal.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        pal_idx_ = static_cast<uint8_t>(idx);
        send_rx_config(false, false);
    };

    field_h_off.on_change = [this](int32_t v) {
        if (syncing_) return;
        h_off_dhz_ = v;
        send_rx_config(false, true);
        refresh_info();
    };

    field_v_off.on_change = [this](int32_t v) {
        if (syncing_) return;
        v_off_chz_ = v;
        send_rx_config(false, false);
        refresh_info();
    };

    field_x_shift.on_change = [this](int32_t v) {
        if (syncing_) return;
        x_shift_ = v;
        send_rx_config(false, false);
    };

    field_y_shift.on_change = [this](int32_t v) {
        if (syncing_) return;
        y_shift_ = v;
        send_rx_config(false, false);
    };

    field_skew.on_change = [this](int32_t v) {
        if (syncing_) return;
        skew_ = v;
    };

    field_skew_step.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        skew_step_idx_ = static_cast<uint8_t>(idx & 3u);
        field_skew.set_step(kSkewSteps[skew_step_idx_]);
    };

    button_scan_harm.on_select = [this](Button&) {
        if (scan_mode_ == ScanMode::Harmonics) {
            stop_scan(true);
        } else {
            start_scan(ScanMode::Harmonics);
        }
    };

    button_scan_band.on_select = [this](Button&) {
        if (scan_mode_ == ScanMode::Band) {
            stop_scan(true);
        } else {
            start_scan(ScanMode::Band);
        }
    };

    button_zero.on_select = [this](Button&) {
        h_off_dhz_ = 0;
        v_off_chz_ = 0;
        x_shift_ = 0;
        y_shift_ = 0;
        skew_ = 0;
        syncing_ = true;
        field_h_off.set_value(0);
        field_v_off.set_value(0);
        field_x_shift.set_value(0);
        field_y_shift.set_value(0);
        field_skew.set_value(0);
        syncing_ = false;
        send_rx_config(true, true);
        refresh_info();
    };

    baseband::run_image(portapack::spi_flash::image_tag_tempest_rx);
    receiver_model.set_sampling_rate(kFs);
    receiver_model.set_baseband_bandwidth(kBw);
    receiver_model.set_target_frequency(cur_freq_);
    receiver_model.enable();
    send_rx_config(true, true);
    refresh_info();
}

TempestRxView::~TempestRxView() {
    receiver_model.disable();
    baseband::shutdown();
}

void TempestRxView::focus() {
    field_freq.focus();
}

void TempestRxView::on_show() {
    View::on_show();
    visible_ = true;
    canvas.set_dirty();
}

void TempestRxView::on_hide() {
    visible_ = false;
    View::on_hide();
}

void TempestRxView::populate_options() {
    auto& a_opts = field_amp.options();
    a_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        a_opts.emplace_back(kAmpLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& m_opts = field_mode.options();
    m_opts.reserve(kPresetCount);
    for (size_t i = 0u; i < kPresetCount; ++i) {
        m_opts.emplace_back(kPresets[i].name, static_cast<OptionsField::value_t>(i));
    }

    auto& av_opts = field_avg.options();
    av_opts.reserve(5u);
    for (size_t i = 0u; i < 5u; ++i) {
        av_opts.emplace_back(kAvgLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& p_opts = field_pal.options();
    p_opts.reserve(4u);
    for (size_t i = 0u; i < 4u; ++i) {
        p_opts.emplace_back(kPalLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& s_opts = field_skew_step.options();
    s_opts.reserve(4u);
    for (size_t i = 0u; i < 4u; ++i) {
        s_opts.emplace_back(kSkewStepLabels[i], static_cast<OptionsField::value_t>(i));
    }
}

void TempestRxView::send_baseband_msg(const Message& msg) {
    shared_memory.baseband_message = &msg;
    lpc43xx::creg::m0apptxevent::assert_event();
#ifdef PRALINE
    auto count = 200000000u;
#else
    auto count = UINT32_MAX;
#endif
    while (shared_memory.baseband_message && --count) {
    }
}

void TempestRxView::tune_frequency(rf::Frequency f) {
    if (f < 10000000) f = 10000000;
    if (f > 2400000000) f = 2400000000;
    cur_freq_ = f;
    syncing_ = true;
    field_freq.set_value(cur_freq_);
    syncing_ = false;
    receiver_model.set_target_frequency(cur_freq_);
}

void TempestRxView::apply_preset_harmonic(bool tune_rf) {
    const VideoPreset& p = kPresets[mode_idx_];
    uint64_t f_hz = static_cast<uint64_t>(p.px_khz) * 1000ULL * static_cast<uint64_t>(harm_num_);
    if (f_hz < 10000000ULL) f_hz = 10000000ULL;
    if (f_hz > 2400000000ULL) f_hz = 2400000000ULL;
    cur_freq_ = static_cast<rf::Frequency>(f_hz);
    field_freq.set_value(cur_freq_);
    if (tune_rf) {
        receiver_model.set_target_frequency(cur_freq_);
    }
}

void TempestRxView::send_rx_config(bool clear_fb, bool reset_scan) {
    const VideoPreset& p = kPresets[mode_idx_];
    int64_t eff_h = static_cast<int64_t>(p.hsync_dhz) + static_cast<int64_t>(h_off_dhz_);
    if (eff_h < 50000) eff_h = 50000;
    int64_t eff_v = static_cast<int64_t>(p.vsync_chz) + static_cast<int64_t>(v_off_chz_);
    if (eff_v < 2000) eff_v = 2000;

    const uint32_t x_step = static_cast<uint32_t>(
        (static_cast<uint64_t>(eff_h) << 32) / (static_cast<uint64_t>(kFs) * 10ULL));
    const uint32_t y_line_step = static_cast<uint32_t>(
        (static_cast<uint64_t>(eff_v) << 32) / (static_cast<uint64_t>(eff_h) * 10ULL));

    TempestConfigureMessage cfg{};
    cfg.x_step = x_step;
    cfg.y_line_step = y_line_step;
    cfg.avg_shift = avg_idx_;
    cfg.x_shift = static_cast<uint8_t>(x_shift_);
    cfg.y_shift = static_cast<uint8_t>(y_shift_);
    cfg.invert = (pal_idx_ == 3u);
    cfg.clear_fb = clear_fb;
    cfg.reset_scan = reset_scan;
    send_baseband_msg(cfg);
}

void TempestRxView::start_scan(ScanMode mode) {
    scan_mode_ = mode;
    scan_dwell_ = 0u;
    best_score_ = 0u;
    best_freq_ = cur_freq_;

    if (mode == ScanMode::Harmonics) {
        scan_harm_ = 1u;
        const uint64_t f0 = static_cast<uint64_t>(kPresets[mode_idx_].px_khz) * 1000ULL;
        while (scan_harm_ < 12u && f0 * scan_harm_ < 20000000ULL) {
            ++scan_harm_;
        }
        tune_frequency(static_cast<rf::Frequency>(f0 * scan_harm_));
        set_btn_cstr(button_scan_harm, "Stop");
        button_scan_harm.set_style(Theme::getInstance()->fg_red);
        set_btn_cstr(button_scan_band, "Scan Band");
        button_scan_band.set_style(Theme::getInstance()->fg_light);
    } else {
        scan_freq_hz_ = kBandMinHz;
        tune_frequency(static_cast<rf::Frequency>(scan_freq_hz_));
        set_btn_cstr(button_scan_band, "Stop");
        button_scan_band.set_style(Theme::getInstance()->fg_red);
        set_btn_cstr(button_scan_harm, "Scan Harm");
        button_scan_harm.set_style(Theme::getInstance()->fg_light);
    }

    send_rx_config(true, true);
    refresh_info();
}

void TempestRxView::stop_scan(bool apply_best) {
    scan_mode_ = ScanMode::Off;
    set_btn_cstr(button_scan_harm, "Scan Harm");
    button_scan_harm.set_style(Theme::getInstance()->fg_light);
    set_btn_cstr(button_scan_band, "Scan Band");
    button_scan_band.set_style(Theme::getInstance()->fg_light);

    if (apply_best && best_score_ > 0u) {
        tune_frequency(best_freq_);
        live_score_ = best_score_;
    }
    send_rx_config(true, true);
    refresh_info();
}

void TempestRxView::step_scan() {
    ++scan_dwell_;
    if (scan_dwell_ < kScanDwellTicks) {
        return;
    }
    scan_dwell_ = 0u;

    TempestSliceReqMessage req0{};
    req0.slice_idx = 0u;
    send_baseband_msg(req0);
    TempestSliceReqMessage req_s{};
    req_s.slice_idx = 32u;
    send_baseband_msg(req_s);

    const uint16_t sc = static_cast<uint16_t>(
        shared_memory.bb_data.data[0] | (static_cast<uint16_t>(shared_memory.bb_data.data[1]) << 8));
    live_score_ = sc;
    if (sc > best_score_) {
        best_score_ = sc;
        best_freq_ = cur_freq_;
    }

    if (scan_mode_ == ScanMode::Harmonics) {
        ++scan_harm_;
        const uint64_t f_base = static_cast<uint64_t>(kPresets[mode_idx_].px_khz) * 1000ULL;
        const uint64_t next_f = f_base * scan_harm_;
        if (scan_harm_ > 12u || next_f > 2000000000ULL) {
            stop_scan(true);
            return;
        }
        tune_frequency(static_cast<rf::Frequency>(next_f));
    } else {
        scan_freq_hz_ += kBandStepHz;
        if (scan_freq_hz_ > kBandMaxHz) {
            stop_scan(true);
            return;
        }
        tune_frequency(static_cast<rf::Frequency>(scan_freq_hz_));
    }

    send_rx_config(false, true);
    refresh_info();
}

void TempestRxView::on_frame_sync() {
    if (!visible_) {
        return;
    }
    if (scan_mode_ != ScanMode::Off) {
        step_scan();
        return;
    }

    for (uint8_t k = 0u; k < 4u; ++k) {
        TempestSliceReqMessage req{};
        req.slice_idx = slice_cursor_;
        send_baseband_msg(req);
        canvas.render_slice(slice_cursor_, shared_memory.bb_data.data, pal_idx_, skew_);
        ++slice_cursor_;
        if (slice_cursor_ >= 32u) {
            slice_cursor_ = 0u;
            TempestSliceReqMessage sreq{};
            sreq.slice_idx = 32u;
            send_baseband_msg(sreq);
            live_score_ = static_cast<uint16_t>(
                shared_memory.bb_data.data[0] | (static_cast<uint16_t>(shared_memory.bb_data.data[1]) << 8));
            refresh_info();
        }
    }
}

void TempestRxView::refresh_info() {
    char buf[34];
    if (scan_mode_ != ScanMode::Off) {
        char* p = put_str(buf, "SCAN ");
        p = put_uint(p, static_cast<uint32_t>(cur_freq_ / 1000000));
        *p++ = '.';
        p = put_uint(p, static_cast<uint32_t>((cur_freq_ / 100000) % 10));
        p = put_str(p, "M Best:");
        p = put_uint(p, static_cast<uint32_t>(best_freq_ / 1000000));
        *p++ = '.';
        p = put_uint(p, static_cast<uint32_t>((best_freq_ / 100000) % 10));
        *p++ = '(';
        p = put_uint(p, best_score_);
        *p++ = ')';
        *p = '\0';
        text_info.set_style(Theme::getInstance()->fg_yellow);
        set_text_cstr(text_info, buf);
        return;
    }

    const VideoPreset& pr = kPresets[mode_idx_];
    int64_t eff_h = static_cast<int64_t>(pr.hsync_dhz) + static_cast<int64_t>(h_off_dhz_);
    if (eff_h < 50000) eff_h = 50000;
    int64_t eff_v = static_cast<int64_t>(pr.vsync_chz) + static_cast<int64_t>(v_off_chz_);
    if (eff_v < 2000) eff_v = 2000;

    char* p = put_str(buf, "H:");
    p = put_uint(p, static_cast<uint32_t>(eff_h / 10));
    *p++ = '.';
    p = put_uint(p, static_cast<uint32_t>(eff_h % 10));
    p = put_str(p, " V:");
    p = put_uint(p, static_cast<uint32_t>(eff_v / 100));
    *p++ = '.';
    p = put_uint(p, static_cast<uint32_t>(eff_v % 100), 2u, '0');
    p = put_str(p, " S:");
    put_uint(p, live_score_, 3u, '0');
    text_info.set_style((live_score_ >= 25u) ? Theme::getInstance()->fg_green : Theme::getInstance()->fg_light);
    set_text_cstr(text_info, buf);
}

}  // namespace ui::external_app::tempest_rx
