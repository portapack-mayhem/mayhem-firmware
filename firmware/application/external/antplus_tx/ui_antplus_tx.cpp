#include "ui_antplus_tx.hpp"

#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::antplus_tx {

namespace {

constexpr uint32_t kFreqsHz[4] = {
    2457000000u,
    2450000000u,
    2466000000u,
    2478000000u};

constexpr uint8_t kDevTypes[5] = {
    antplus::kDevHrm,
    antplus::kDevPower,
    antplus::kDevBikeSpdCad,
    antplus::kDevEnv,
    antplus::kDevStride};

constexpr uint16_t kMfrIds[10] = {
    1u, 32u, 123u, 23u, 69u, 89u, 107u, 263u, 15u, 260u};

constexpr char kFreqLabels[4][5] = {
    "2457",
    "2450",
    "2466",
    "2478"};

constexpr char kAmpLabels[2][4] = {
    "OFF",
    "ON"};

constexpr char kTypeLabels[5][17] = {
    "Heart Rate (120)",
    "Bike Power (11)",
    "Spd/Cad (121)",
    "Temp / Env (25)",
    "Footpod (124)"};

constexpr char kMfrLabels[10][13] = {
    "Garmin (1)",
    "Wahoo (32)",
    "Polar (123)",
    "Suunto (23)",
    "Stages (69)",
    "Tacx (89)",
    "Magene (107)",
    "Favero (263)",
    "Dynastm (15)",
    "Zwift (260)"};

constexpr char kMfrNames[10][11] = {
    "Garmin",
    "Wahoo",
    "Polar",
    "Suunto",
    "Stages",
    "Tacx",
    "Magene",
    "Favero",
    "Dynastream",
    "Zwift"};

struct TypeSpec {
    char lbl1[12];
    char lbl2[12];
    int32_t min1;
    int32_t max1;
    int32_t step1;
    int32_t def1;
    int32_t min2;
    int32_t max2;
    int32_t step2;
    int32_t def2;
};

constexpr TypeSpec kTypeSpecs[5] = {
    {"HR (BPM):", "Batt (%):", 30, 240, 1, 72, 10, 100, 5, 85},
    {"Power (W):", "Cad (RPM):", 0, 2000, 10, 250, 0, 180, 1, 90},
    {"Spd (kmh):", "Cad (RPM):", 0, 99, 1, 32, 0, 180, 1, 85},
    {"Temp (C):", "Batt (%):", -40, 85, 1, 22, 10, 100, 5, 90},
    {"Spd (kmh):", "Cad (SPM):", 0, 40, 1, 12, 0, 220, 2, 170},
};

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

char* put_int(char* p, int32_t v) {
    if (v < 0) {
        *p++ = '-';
        v = -v;
    }
    return put_uint(p, static_cast<uint32_t>(v));
}

}  // namespace

AntPlusTxView::AntPlusTxView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &lbl_ch,
        &field_freq,
        &lbl_gain,
        &field_tx_gain,
        &lbl_amp,
        &field_rf_amp,
        &lbl_type,
        &field_type,
        &lbl_mfr,
        &field_mfr,
        &lbl_id,
        &field_dev_id,
        &lbl_val1,
        &field_val1,
        &lbl_val2,
        &field_val2,
        &text_summary,
        &text_status,
        &button_tx,
    });

    lbl_ch.set_style(Theme::getInstance()->fg_light);
    lbl_gain.set_style(Theme::getInstance()->fg_light);
    lbl_amp.set_style(Theme::getInstance()->fg_light);
    lbl_type.set_style(Theme::getInstance()->fg_cyan);
    lbl_mfr.set_style(Theme::getInstance()->fg_cyan);
    lbl_id.set_style(Theme::getInstance()->fg_light);
    lbl_val1.set_style(Theme::getInstance()->fg_yellow);
    lbl_val2.set_style(Theme::getInstance()->fg_yellow);
    text_summary.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_light);
    button_tx.set_style(Theme::getInstance()->fg_green);

    populate_options();

    if (type_idx_ >= 5u) type_idx_ = 0u;
    if (mfr_idx_ >= 10u) mfr_idx_ = 0u;
    if (freq_idx_ >= 4u) freq_idx_ = 0u;
    if (dev_id_ < 1 || dev_id_ > 65535) dev_id_ = 12345;

    if (!settings_.loaded()) {
        transmitter_model.set_tx_gain(35);
    }

    syncing_ = true;
    field_freq.set_selected_index(freq_idx_, false);
    field_type.set_selected_index(type_idx_, false);
    field_mfr.set_selected_index(mfr_idx_, false);
    field_dev_id.set_value(dev_id_);
    field_tx_gain.set_value(transmitter_model.tx_gain());
    field_rf_amp.set_selected_index(transmitter_model.rf_amp() ? 1u : 0u, false);
    apply_type_ranges(!settings_.loaded());
    syncing_ = false;

    field_freq.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        freq_idx_ = static_cast<uint8_t>(idx);
        transmitter_model.set_target_frequency(static_cast<rf::Frequency>(kFreqsHz[freq_idx_]));
        refresh_ui();
    };

    field_tx_gain.on_change = [](int32_t v) {
        transmitter_model.set_tx_gain(static_cast<uint8_t>(v));
    };

    field_rf_amp.on_change = [](size_t, OptionsField::value_t v) {
        transmitter_model.set_rf_amp(v != 0);
    };

    field_type.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        type_idx_ = static_cast<uint8_t>(idx);
        syncing_ = true;
        apply_type_ranges(true);
        syncing_ = false;
        if (transmitting_) {
            send_tx_config(true);
        }
        refresh_ui();
    };

    field_mfr.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        mfr_idx_ = static_cast<uint8_t>(idx);
        if (transmitting_) {
            send_tx_config(true);
        }
        refresh_ui();
    };

    field_dev_id.on_change = [this](int32_t v) {
        if (syncing_) return;
        dev_id_ = v;
        if (transmitting_) {
            send_tx_config(true);
        }
        refresh_ui();
    };

    field_val1.on_change = [this](int32_t v) {
        if (syncing_) return;
        val1_ = v;
        if (transmitting_) {
            send_tx_config(true);
        }
        refresh_ui();
    };

    field_val2.on_change = [this](int32_t v) {
        if (syncing_) return;
        val2_ = v;
        if (transmitting_) {
            send_tx_config(true);
        }
        refresh_ui();
    };

    button_tx.on_select = [this](Button&) {
        if (transmitting_) {
            stop_tx();
        } else {
            start_tx();
        }
    };

    refresh_ui();
}

AntPlusTxView::~AntPlusTxView() {
    stop_tx();
}

void AntPlusTxView::focus() {
    button_tx.focus();
}

void AntPlusTxView::populate_options() {
    auto& f_opts = field_freq.options();
    f_opts.reserve(4u);
    for (size_t i = 0u; i < 4u; ++i) {
        f_opts.emplace_back(kFreqLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& a_opts = field_rf_amp.options();
    a_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        a_opts.emplace_back(kAmpLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& t_opts = field_type.options();
    t_opts.reserve(5u);
    for (size_t i = 0u; i < 5u; ++i) {
        t_opts.emplace_back(kTypeLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& m_opts = field_mfr.options();
    m_opts.reserve(10u);
    for (size_t i = 0u; i < 10u; ++i) {
        m_opts.emplace_back(kMfrLabels[i], static_cast<OptionsField::value_t>(i));
    }
}

void AntPlusTxView::apply_type_ranges(bool set_defaults) {
    const TypeSpec& s = kTypeSpecs[type_idx_];
    set_text_cstr(lbl_val1, s.lbl1);
    set_text_cstr(lbl_val2, s.lbl2);
    field_val1.set_range(s.min1, s.max1);
    field_val1.set_step(s.step1);
    field_val2.set_range(s.min2, s.max2);
    field_val2.set_step(s.step2);
    if (set_defaults || val1_ < s.min1 || val1_ > s.max1) {
        val1_ = s.def1;
    }
    if (set_defaults || val2_ < s.min2 || val2_ > s.max2) {
        val2_ = s.def2;
    }
    field_val1.set_value(val1_);
    field_val2.set_value(val2_);
}

void AntPlusTxView::send_tx_config(bool enable) {
    AntPlusTxConfigureMessage msg{};
    msg.device_id = static_cast<uint16_t>(dev_id_);
    msg.mfr_id = kMfrIds[mfr_idx_];
    msg.device_type = kDevTypes[type_idx_];
    if (type_idx_ == 3u) {
        msg.temp_x10 = static_cast<int16_t>(val1_ * 10);
        msg.val1 = 0u;
        msg.val2 = 0u;
        msg.battery_pct = static_cast<uint8_t>(val2_);
    } else if (type_idx_ == 0u) {
        msg.val1 = static_cast<uint16_t>(val1_);
        msg.val2 = 0u;
        msg.battery_pct = static_cast<uint8_t>(val2_);
    } else {
        msg.val1 = static_cast<uint16_t>(val1_);
        msg.val2 = static_cast<uint16_t>(val2_);
        msg.battery_pct = 85u;
    }
    msg.tx_enable = enable;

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

void AntPlusTxView::start_tx() {
    pkts_sent_ = 0u;
    transmitting_ = true;

    baseband::run_image(portapack::spi_flash::image_tag_antplus_tx);
    transmitter_model.set_sampling_rate(antplus::kFs);
    transmitter_model.set_baseband_bandwidth(antplus::kBw);
    transmitter_model.set_target_frequency(static_cast<rf::Frequency>(kFreqsHz[freq_idx_]));
    transmitter_model.enable();
    send_tx_config(true);

    set_btn_cstr(button_tx, "STOP");
    button_tx.set_style(Theme::getInstance()->fg_red);
    refresh_ui();
}

void AntPlusTxView::stop_tx() {
    if (!transmitting_) {
        return;
    }
    transmitting_ = false;
    send_tx_config(false);
    transmitter_model.disable();
    baseband::shutdown();

    set_btn_cstr(button_tx, "START");
    button_tx.set_style(Theme::getInstance()->fg_green);
    refresh_ui();
}

void AntPlusTxView::on_tx_progress(const TXProgressMessage* msg) {
    if (!transmitting_) {
        return;
    }
    pkts_sent_ = msg->progress;
    refresh_status();
}

void AntPlusTxView::refresh_status() {
    char buf[40];
    const uint32_t mhz = kFreqsHz[freq_idx_] / 1000000u;
    if (transmitting_) {
        char* p = put_str(buf, "TX ");
        p = put_uint(p, mhz);
        p = put_str(p, "MHz 4Hz Pkts:");
        put_uint(p, pkts_sent_);
        text_status.set_style(Theme::getInstance()->fg_red);
    } else {
        char* p = put_str(buf, "IDLE ");
        p = put_uint(p, mhz);
        put_str(p, "MHz (1M GFSK)");
        text_status.set_style(Theme::getInstance()->fg_light);
    }
    set_text_cstr(text_status, buf);
}

void AntPlusTxView::refresh_ui() {
    char buf[40];
    char* p = put_str(buf, kMfrNames[mfr_idx_]);
    p = put_str(p, " #");
    p = put_uint(p, static_cast<uint32_t>(dev_id_));
    p = put_str(p, " T:");
    p = put_uint(p, kDevTypes[type_idx_]);
    p = put_str(p, " V:");
    put_int(p, val1_);
    set_text_cstr(text_summary, buf);
    refresh_status();
}

}  // namespace ui::external_app::antplus_tx
