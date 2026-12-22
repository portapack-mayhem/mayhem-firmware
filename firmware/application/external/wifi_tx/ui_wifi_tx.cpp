#include "ui_wifi_tx.hpp"

#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::wifi_tx {

namespace {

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

char* put_hex8(char* p, uint8_t v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    *p++ = kHex[(v >> 4) & 0xFu];
    *p++ = kHex[v & 0xFu];
    *p = '\0';
    return p;
}

char* put_bssid(char* p, const uint8_t b[6]) {
    for (uint8_t i = 0u; i < 6u; ++i) {
        if (i > 0u) {
            *p++ = ':';
        }
        p = put_hex8(p, b[i]);
    }
    return p;
}

}  // namespace

WifiTxView::WifiTxView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &field_ch,
        &lbl_gain,
        &field_tx_gain,
        &lbl_amp,
        &field_rf_amp,
        &lbl_mode,
        &field_mode,
        &button_edit_ssid,
        &button_load_file,
        &text_sec,
        &text_file,
        &text_ssid_lbl,
        &text_ssid,
        &text_bssid,
        &text_status,
        &button_tx,
    });

    lbl_gain.set_style(Theme::getInstance()->fg_light);
    lbl_amp.set_style(Theme::getInstance()->fg_light);
    lbl_mode.set_style(Theme::getInstance()->fg_light);
    text_sec.set_style(Theme::getInstance()->fg_cyan);
    text_file.set_style(Theme::getInstance()->fg_medium);
    text_ssid_lbl.set_style(Theme::getInstance()->fg_medium);
    text_ssid.set_style(Theme::getInstance()->fg_yellow);
    text_bssid.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_light);

    if (cur_ch_ > wifi::kMaxChannel2g) cur_ch_ = 1u;
    if (mode_idx_ > 1u) mode_idx_ = 0u;
    active_ch_ = (cur_ch_ == 0u) ? 1u : cur_ch_;

    const auto dt = rtc_time::now();
    rng_state_ ^= (static_cast<uint32_t>(dt.second()) << 24) ^
                  (static_cast<uint32_t>(dt.minute()) << 16) ^
                  (static_cast<uint32_t>(dt.hour()) << 8) ^
                  static_cast<uint32_t>(dt.day());
    if (rng_state_ == 0u) {
        rng_state_ = 0xA5A55A5Au;
    }

    syncing_ch_ = true;
    populate_channel_options();
    field_ch.set_selected_index(static_cast<size_t>(cur_ch_), false);
    field_mode.set_selected_index(mode_idx_, false);
    syncing_ch_ = false;

    if (!settings_.loaded()) {
        transmitter_model.set_tx_gain(35);
    }

    field_tx_gain.set_value(transmitter_model.tx_gain());
    field_rf_amp.set_selected_index(transmitter_model.rf_amp() ? 1u : 0u, false);

    field_tx_gain.on_change = [](int32_t v) {
        transmitter_model.set_tx_gain(static_cast<uint8_t>(v));
    };

    field_rf_amp.on_change = [](size_t, OptionsField::value_t v) {
        transmitter_model.set_rf_amp(v != 0);
    };

    active_ssid_len_ = static_cast<uint8_t>(manual_ssid_.size() > 32u ? 32u : manual_ssid_.size());
    std::memcpy(active_ssid_, manual_ssid_.c_str(), active_ssid_len_);
    active_ssid_[active_ssid_len_] = '\0';
    make_random_bssid(active_bssid_);

    field_ch.on_change = [this](size_t, OptionsField::value_t val) {
        if (syncing_ch_) {
            return;
        }
        cur_ch_ = static_cast<uint8_t>(val);
        active_ch_ = (cur_ch_ == 0u) ? 1u : cur_ch_;
        transmitter_model.set_target_frequency(static_cast<rf::Frequency>(wifi::channel_to_freq_hz(active_ch_)));
        if (transmitting_) {
            send_tx_config(true);
        }
        refresh_ui();
    };

    field_mode.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_ch_) {
            return;
        }
        mode_idx_ = static_cast<uint8_t>(idx);
        if (mode_idx_ == 0u) {
            active_ssid_len_ = static_cast<uint8_t>(manual_ssid_.size() > 32u ? 32u : manual_ssid_.size());
            std::memcpy(active_ssid_, manual_ssid_.c_str(), active_ssid_len_);
            active_ssid_[active_ssid_len_] = '\0';
            make_random_bssid(active_bssid_);
            if (transmitting_) {
                send_tx_config(true);
            }
        } else if (file_loaded_) {
            ssid_file_.seek(0);
            file_line_idx_ = 0u;
            if (read_next_file_ssid() && transmitting_) {
                send_tx_config(true);
            }
        }
        refresh_ui();
    };

    button_edit_ssid.on_select = [this](Button&) {
        text_prompt(
            nav_,
            manual_ssid_,
            32u,
            ENTER_KEYBOARD_MODE_ALPHA,
            [this](std::string& s) {
                if (s.empty()) {
                    s = "Mayhem-WiFi";
                }
                mode_idx_ = 0u;
                syncing_ch_ = true;
                field_mode.set_selected_index(0u, false);
                syncing_ch_ = false;
                active_ssid_len_ = static_cast<uint8_t>(s.size() > 32u ? 32u : s.size());
                std::memcpy(active_ssid_, s.c_str(), active_ssid_len_);
                active_ssid_[active_ssid_len_] = '\0';
                make_random_bssid(active_bssid_);
                if (transmitting_) {
                    send_tx_config(true);
                }
                refresh_ui();
            });
    };

    button_load_file.on_select = [this](Button&) {
        auto open_view = nav_.push<FileLoadView>(".TXT");
        open_view->on_changed = [this](std::filesystem::path new_path) {
            if (open_ssid_file(new_path)) {
                mode_idx_ = 1u;
                syncing_ch_ = true;
                field_mode.set_selected_index(1u, false);
                syncing_ch_ = false;
                if (transmitting_) {
                    send_tx_config(true);
                }
            }
            refresh_ui();
        };
    };

    button_tx.on_select = [this](Button&) {
        if (transmitting_) {
            stop_tx();
        } else {
            start_tx();
        }
    };

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };

    refresh_ui();
}

WifiTxView::~WifiTxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    stop_tx();
}

void WifiTxView::focus() {
    button_tx.focus();
}

void WifiTxView::populate_channel_options() {
    OptionsField::options_t opts{};
    opts.reserve(wifi::kMaxChannel2g + 1u);
    opts.emplace_back("ALL", 0);
    for (uint8_t ch = 1u; ch <= wifi::kMaxChannel2g; ++ch) {
        char lbl[5];
        lbl[0] = 'C';
        lbl[1] = 'H';
        lbl[2] = static_cast<char>('0' + (ch / 10u));
        lbl[3] = static_cast<char>('0' + (ch % 10u));
        lbl[4] = '\0';
        opts.emplace_back(lbl, ch);
    }
    field_ch.set_options(opts);
}

uint32_t WifiTxView::next_rand32() {
    uint32_t x = rng_state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state_ = (x != 0u) ? x : 0x9E3779B9u;
    return rng_state_;
}

void WifiTxView::make_random_bssid(uint8_t out_bssid[6]) {
    const uint32_t r1 = next_rand32();
    const uint32_t r2 = next_rand32();
    out_bssid[0] = static_cast<uint8_t>(((r1 & 0xFCu) | 0x02u));
    out_bssid[1] = static_cast<uint8_t>((r1 >> 8) & 0xFFu);
    out_bssid[2] = static_cast<uint8_t>((r1 >> 16) & 0xFFu);
    out_bssid[3] = static_cast<uint8_t>((r1 >> 24) & 0xFFu);
    out_bssid[4] = static_cast<uint8_t>(r2 & 0xFFu);
    out_bssid[5] = static_cast<uint8_t>((r2 >> 8) & 0xFFu);
}

void WifiTxView::send_tx_config(bool enable) {
    WifiTxConfigureMessage msg{};
    msg.ssid_len = active_ssid_len_;
    std::memcpy(msg.ssid, active_ssid_, active_ssid_len_);
    msg.ssid[active_ssid_len_] = '\0';
    std::memcpy(msg.bssid, active_bssid_, 6u);
    msg.channel = active_ch_;
    msg.security = kHardcodedSecurity;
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

void WifiTxView::start_tx() {
    if (mode_idx_ == 1u) {
        if (!file_loaded_) {
            nav_.display_modal("No File", "Load a .TXT SSID\nfile first.");
            return;
        }
        if (active_ssid_len_ == 0u && !read_next_file_ssid()) {
            nav_.display_modal("Empty File", "No valid SSID lines\nfound in file.");
            return;
        }
    } else {
        active_ssid_len_ = static_cast<uint8_t>(manual_ssid_.size() > 32u ? 32u : manual_ssid_.size());
        std::memcpy(active_ssid_, manual_ssid_.c_str(), active_ssid_len_);
        active_ssid_[active_ssid_len_] = '\0';
        make_random_bssid(active_bssid_);
    }

    active_ch_ = (cur_ch_ == 0u) ? 1u : cur_ch_;
    pkts_sent_ = 0u;
    transmitting_ = true;

    baseband::run_image(portapack::spi_flash::image_tag_wifi_tx);
    transmitter_model.set_sampling_rate(wifi::kDsssFs);
    transmitter_model.set_baseband_bandwidth(wifi::kDsssBw);
    transmitter_model.set_target_frequency(static_cast<rf::Frequency>(wifi::channel_to_freq_hz(active_ch_)));
    transmitter_model.enable();
    send_tx_config(true);

    set_btn_cstr(button_tx, "STOP");
    button_tx.set_style(Theme::getInstance()->fg_red);
    refresh_ui();
}

void WifiTxView::stop_tx() {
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

bool WifiTxView::open_ssid_file(const std::filesystem::path& path) {
    ssid_file_.close();
    file_loaded_ = false;
    file_line_idx_ = 0u;
    file_name_[0] = '\0';

    if (ssid_file_.open(path).is_valid()) {
        return false;
    }

    file_path_ = path;
    const auto fname = path.filename().string();
    const size_t n = (fname.size() > 24u) ? 24u : fname.size();
    std::memcpy(file_name_, fname.c_str(), n);
    file_name_[n] = '\0';

    if (!read_next_file_ssid()) {
        ssid_file_.close();
        file_name_[0] = '\0';
        return false;
    }

    file_loaded_ = true;
    return true;
}

bool WifiTxView::read_next_file_ssid() {
    for (uint8_t pass = 0u; pass < 2u; ++pass) {
        char line[33];
        uint8_t len = 0u;
        bool got_any = false;

        while (true) {
            char ch = 0;
            const auto res = ssid_file_.read(&ch, 1u);
            if (!res.is_ok() || res.value() == 0u) {
                break;
            }
            got_any = true;
            if (ch == '\r') {
                continue;
            }
            if (ch == '\n') {
                while (len > 0u && line[len - 1u] == ' ') {
                    --len;
                }
                if (len > 0u) {
                    line[len] = '\0';
                    std::memcpy(active_ssid_, line, len + 1u);
                    active_ssid_len_ = len;
                    make_random_bssid(active_bssid_);
                    ++file_line_idx_;
                    return true;
                }
                len = 0u;
                continue;
            }
            if (static_cast<uint8_t>(ch) >= 32u && static_cast<uint8_t>(ch) <= 126u && len < 32u) {
                line[len++] = ch;
            }
        }

        while (len > 0u && line[len - 1u] == ' ') {
            --len;
        }
        if (len > 0u) {
            line[len] = '\0';
            std::memcpy(active_ssid_, line, len + 1u);
            active_ssid_len_ = len;
            make_random_bssid(active_bssid_);
            ++file_line_idx_;
            return true;
        }

        if (pass == 0u && got_any) {
            ssid_file_.seek(0);
            file_line_idx_ = 0u;
        } else if (pass == 0u) {
            ssid_file_.seek(0);
            file_line_idx_ = 0u;
        } else {
            break;
        }
    }
    return false;
}

void WifiTxView::on_tick_second() {
    if (!transmitting_) {
        return;
    }
    if (cur_ch_ == 0u) {
        active_ch_ = (active_ch_ >= wifi::kMaxChannel2g) ? 1u : static_cast<uint8_t>(active_ch_ + 1u);
        transmitter_model.set_target_frequency(static_cast<rf::Frequency>(wifi::channel_to_freq_hz(active_ch_)));
    }
    if (mode_idx_ == 1u && file_loaded_) {
        read_next_file_ssid();
    } else {
        make_random_bssid(active_bssid_);
    }
    send_tx_config(true);
    refresh_ui();
}

void WifiTxView::on_tx_progress(const TXProgressMessage* msg) {
    if (!transmitting_) {
        return;
    }
    pkts_sent_ = msg->progress;
    refresh_ui();
}

void WifiTxView::refresh_ui() {
    char buf[40];
    char* p = buf;

    if (file_loaded_) {
        p = put_str(buf, "File:");
        p = put_str(p, file_name_);
        p = put_str(p, " #");
        put_uint(p, file_line_idx_);
    } else {
        put_str(buf, "File: <none>");
    }
    set_text_cstr(text_file, buf);

    set_text_cstr(text_ssid, active_ssid_);
    text_ssid.set_style(transmitting_ ? Theme::getInstance()->fg_green : Theme::getInstance()->fg_yellow);

    p = put_str(buf, "BSSID: ");
    put_bssid(p, active_bssid_);
    set_text_cstr(text_bssid, buf);

    const uint32_t mhz = static_cast<uint32_t>(wifi::channel_to_freq_hz(active_ch_) / 1000000ULL);
    if (transmitting_) {
        p = put_str(buf, "TX CH");
        p = put_uint(p, active_ch_, 2u, '0');
        *p++ = ' ';
        p = put_uint(p, mhz);
        p = put_str(p, "M P:");
        put_uint(p, pkts_sent_);
        text_status.set_style(Theme::getInstance()->fg_red);
    } else {
        p = put_str(buf, "IDLE ");
        if (cur_ch_ == 0u) {
            put_str(p, "ALL CH01-13");
        } else {
            p = put_uint(p, mhz);
            p = put_str(p, "MHz (CH");
            p = put_uint(p, active_ch_, 2u, '0');
            put_str(p, ")");
        }
        text_status.set_style(Theme::getInstance()->fg_light);
    }
    set_text_cstr(text_status, buf);
}

}  // namespace ui::external_app::wifi_tx
