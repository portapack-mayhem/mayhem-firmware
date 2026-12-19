#include "ui_iridium_rx.hpp"

#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::iridium_rx {

namespace {

constexpr uint32_t kPresetFreqs[5] = {
    1626270833u,
    1626104167u,
    1626145833u,
    1626395833u,
    1626437500u,
};

[[gnu::noinline]] void set_text_cstr(Text& widget, const char* str) {
    widget.set(str);
}

[[gnu::noinline]] void set_btn_cstr(Button& widget, const char* str) {
    widget.set_text(str);
}

char* append_str(char* dst, const char* src) {
    while (*src != '\0') {
        *dst++ = *src++;
    }
    *dst = '\0';
    return dst;
}

char* append_uint(char* dst, uint32_t val, uint8_t min_width = 0u, char pad = ' ') {
    char tmp[12];
    uint8_t len = 0u;
    do {
        tmp[len++] = static_cast<char>('0' + (val % 10u));
        val /= 10u;
    } while (val > 0u && len < 11u);
    while (len < min_width) {
        *dst++ = pad;
        --min_width;
    }
    while (len > 0u) {
        *dst++ = tmp[--len];
    }
    *dst = '\0';
    return dst;
}

char* append_int(char* dst, int32_t val, uint8_t min_width = 0u, bool show_plus = false) {
    char tmp[14];
    char* q = tmp;
    if (val < 0) {
        *q++ = '-';
        val = -val;
    } else if (show_plus) {
        *q++ = '+';
    }
    q = append_uint(q, static_cast<uint32_t>(val));
    uint8_t len = static_cast<uint8_t>(q - tmp);
    while (len < min_width) {
        *dst++ = ' ';
        --min_width;
    }
    return append_str(dst, tmp);
}

char* append_deg_x100(char* dst, int16_t deg_x100) {
    if (deg_x100 < 0) {
        *dst++ = '-';
        deg_x100 = static_cast<int16_t>(-deg_x100);
    } else {
        *dst++ = '+';
    }
    const uint32_t v = static_cast<uint32_t>(deg_x100);
    dst = append_uint(dst, v / 100u);
    *dst++ = '.';
    return append_uint(dst, v % 100u, 2u, '0');
}

char* append_hex32(char* dst, uint32_t val) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (int32_t shift = 28; shift >= 0; shift -= 4) {
        *dst++ = kHex[(val >> shift) & 0xFu];
    }
    *dst = '\0';
    return dst;
}

}  // namespace

void IridiumSignalBar::set_rssi(int8_t dbm) {
    if (dbm < -120) dbm = -120;
    if (dbm > -30) dbm = -30;
    const int8_t prev_rssi = rssi_dbm_;
    const int8_t prev_peak = peak_dbm_;
    rssi_dbm_ = dbm;
    if (dbm >= peak_dbm_) {
        peak_dbm_ = dbm;
        peak_hold_ = 12u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_dbm_ > dbm) {
        --peak_dbm_;
    }
    if (rssi_dbm_ != prev_rssi || peak_dbm_ != prev_peak) {
        set_dirty();
    }
}

void IridiumSignalBar::reset_peak() {
    rssi_dbm_ = -120;
    peak_dbm_ = -120;
    peak_hold_ = 0u;
    set_dirty();
}

void IridiumSignalBar::paint(Painter& painter) {
    const auto r = screen_rect();
    painter.draw_rectangle(r, Color::dark_grey());

    const Dim inner_w = r.width() - 2;
    const Dim inner_h = r.height() - 2;
    if (inner_w <= 2 || inner_h <= 0) {
        return;
    }

    int32_t clamped = rssi_dbm_;
    if (clamped < -120) clamped = -120;
    if (clamped > -30) clamped = -30;
    const Dim fill_w = static_cast<Dim>(((clamped + 120) * inner_w) / 90);

    Color bar_col = Color::red();
    if (clamped >= -75) {
        bar_col = Color::green();
    } else if (clamped >= -95) {
        bar_col = Color::yellow();
    }

    const Coord ix = r.left() + 1;
    const Coord iy = r.top() + 1;
    if (fill_w > 0) {
        painter.fill_rectangle({ix, iy, fill_w, inner_h}, bar_col);
    }
    if (fill_w < inner_w) {
        painter.fill_rectangle({ix + fill_w, iy, inner_w - fill_w, inner_h}, Color::black());
    }

    int32_t peak_c = peak_dbm_;
    if (peak_c < -120) peak_c = -120;
    if (peak_c > -30) peak_c = -30;
    const Dim pk_x = static_cast<Dim>(((peak_c + 120) * (inner_w - 2)) / 90);
    painter.fill_rectangle({ix + pk_x, iy, 2, inner_h}, Color::white());
}

IraDetailView::IraDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_x,
        &text_y,
        &text_z,
        &text_alt,
        &text_geo,
        &text_dop,
        &text_sig,
        &text_meta,
        &text_pages,
        &signal_bar,
        &text_info,
        &button_log,
        &button_back,
    });

    text_hdr.set_style(Theme::getInstance()->fg_cyan);
    text_pages.set_style(Theme::getInstance()->fg_yellow);
    text_info.set_style(Theme::getInstance()->fg_medium);

    button_log.on_select = [this](Button&) {
        if (on_log_entry) {
            on_log_entry(entry_);
        }
    };

    button_back.on_select = [this](Button&) {
        if (on_close) {
            on_close();
        }
    };
}

void IraDetailView::focus() {
    button_back.focus();
}

void IraDetailView::set_entry(const IraEntry& entry, bool reset_bar) {
    entry_ = entry;
    if (reset_bar) {
        signal_bar.reset_peak();
    }
    signal_bar.set_rssi(entry_.pkt.rssi_dbm);
    refresh_fields();
}

void IraDetailView::update_signal(int8_t peak_dbm) {
    signal_bar.set_rssi(peak_dbm);
}

void IraDetailView::refresh_fields() {
    char buf[36];
    const auto& pk = entry_.pkt;

    char* p = append_str(buf, "SAT:");
    p = append_uint(p, pk.sat_id, 3u, '0');
    p = append_str(p, "  BEAM:");
    p = append_uint(p, pk.beam_id, 2u, '0');
    p = append_str(p, "  SL:");
    append_uint(p, pk.slot);
    set_text_cstr(text_hdr, buf);

    p = append_str(buf, "X: ");
    p = append_int(p, pk.pos_x_km, 6u, true);
    p = append_str(p, " km (");
    p = append_int(p, pk.pos_x_km / 4, 0u, true);
    append_str(p, ")");
    set_text_cstr(text_x, buf);

    p = append_str(buf, "Y: ");
    p = append_int(p, pk.pos_y_km, 6u, true);
    p = append_str(p, " km (");
    p = append_int(p, pk.pos_y_km / 4, 0u, true);
    append_str(p, ")");
    set_text_cstr(text_y, buf);

    p = append_str(buf, "Z: ");
    p = append_int(p, pk.pos_z_km, 6u, true);
    p = append_str(p, " km (");
    p = append_int(p, pk.pos_z_km / 4, 0u, true);
    append_str(p, ")");
    set_text_cstr(text_z, buf);

    p = append_str(buf, "R: ");
    p = append_uint(p, pk.radius_km, 4u);
    p = append_str(p, " km  ALT:");
    p = append_int(p, pk.alt_km, 4u);
    append_str(p, " km");
    set_text_cstr(text_alt, buf);

    p = append_str(buf, "LAT:");
    p = append_deg_x100(p, pk.lat_deg_x100);
    p = append_str(p, " LON:");
    append_deg_x100(p, pk.lon_deg_x100);
    set_text_cstr(text_geo, buf);

    p = append_str(buf, "DOP:");
    p = append_int(p, pk.doppler_hz, 0u, true);
    p = append_str(p, " Hz  SNR:");
    p = append_int(p, pk.snr_db);
    append_str(p, "dB");
    set_text_cstr(text_dop, buf);

    p = append_str(buf, "RSSI:");
    p = append_int(p, pk.rssi_dbm);
    p = append_str(p, "dBm  BCH err:");
    append_uint(p, pk.bch_errors);
    set_text_cstr(text_sig, buf);

    p = append_str(buf, "INT:");
    p = append_uint(p, pk.ra_interval);
    p = append_str(p, "  HITS:");
    p = append_uint(p, entry_.hits);
    p = append_str(p, "  AGE:");
    p = append_uint(p, entry_.age_sec);
    append_str(p, "s");
    set_text_cstr(text_meta, buf);

    if ((pk.flags & iridium::kFlagPagesValid) != 0u) {
        p = append_str(buf, "PAGES:");
        p = append_uint(p, pk.page_count);
        if (pk.page_count > 0u) {
            p = append_str(p, " TMSI:");
            p = append_hex32(p, pk.last_tmsi);
            p = append_str(p, " M:");
            append_uint(p, pk.last_msc_id, 2u, '0');
        }
        set_text_cstr(text_pages, buf);
    } else {
        set_text_cstr(text_pages, "");
    }
}

IridiumRxView::IridiumRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_iridium_rx);

    add_children({
        &field_chan,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &field_freq,
        &text_doppler,
        &field_sort,
        &button_log,
        &button_clear,
        &text_status,
        &status_bar,
        &recent_entries_view,
        &detail_view,
    });

    detail_view.hidden(true);

    label_sq.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_cyan);

    if (chan_idx_ > 4u) chan_idx_ = 0u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_chan.set_selected_index(chan_idx_, false);
    field_sort.set_selected_index(sort_idx_, false);
    field_squelch.set_value(squelch_dbm_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    field_chan.on_change = [this](size_t idx, OptionsField::value_t) {
        chan_idx_ = static_cast<uint8_t>(idx);
        tune_freq(kPresetFreqs[chan_idx_ < 5u ? chan_idx_ : 0u]);
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_dbm_ = static_cast<int8_t>(v);
        configure_baseband(false);
    };

    field_freq.set_step(10000);
    field_freq.updated = [this](rf::Frequency f) {
        if (syncing_freq_) {
            return;
        }
        tune_freq(static_cast<uint32_t>(f));
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    button_log.on_select = [this](Button&) {
        logging_enabled_ = !logging_enabled_;
        set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");
    };

    button_clear.on_select = [this](Button&) {
        entries_.clear();
        recent_entries_view.set_dirty();
        update_status_bar();
    };

    recent_entries_view.on_select = [this](const IraEntry& entry) {
        on_show_detail(entry);
    };

    detail_view.on_close = [this]() {
        on_show_list();
    };

    detail_view.on_log_entry = [this](const IraEntry& entry) {
        log_entry_csv(entry);
    };

    receiver_model.set_modulation(ReceiverModel::Mode::SpectrumAnalysis);
    receiver_model.set_sampling_rate(iridium::kFs);
    receiver_model.set_baseband_bandwidth(iridium::kBw);
    receiver_model.enable();

    tune_freq(kPresetFreqs[chan_idx_]);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

IridiumRxView::~IridiumRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void IridiumRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{
        0,
        kHeaderHeight,
        new_parent_rect.width(),
        new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{
        0,
        16,
        new_parent_rect.width(),
        new_parent_rect.height() - 16};
    recent_entries_view.set_parent_rect(list_rect);
    detail_view.set_parent_rect(detail_rect);
}

void IridiumRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void IridiumRxView::focus() {
    if (locked_detail_) {
        detail_view.focus();
    } else {
        field_chan.focus();
    }
}

void IridiumRxView::configure_baseband(bool reset_sync) {
    const IridiumRxConfigureMessage msg{
        squelch_dbm_,
        tune_gen_,
        reset_sync};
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

void IridiumRxView::tune_freq(uint32_t hz) {
    ++tune_gen_;
    syncing_freq_ = true;
    field_freq.set_value(hz);
    syncing_freq_ = false;
    receiver_model.set_target_frequency(hz);
    configure_baseband(true);
    update_status_bar();
}

void IridiumRxView::update_status_bar() {
    char buf[28];
    char* p = append_str(buf, "RX ");
    p = append_int(p, live_peak_dbm_, 4u);
    p = append_str(p, " B:");
    p = append_uint(p, bursts_seen_);
    p = append_str(p, " I:");
    append_uint(p, ira_decoded_);
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }

    char dbuf[22];
    char* q = append_str(dbuf, "DOP:");
    q = append_int(q, last_doppler_hz_, 0u, true);
    append_str(q, "Hz");
    set_text_cstr(text_doppler, dbuf);
}

void IridiumRxView::sort_entries() {
    entries_.sort([this](const IraEntry& a, const IraEntry& b) {
        if (sort_idx_ == 1u) {
            if (a.pkt.sat_id != b.pkt.sat_id) return a.pkt.sat_id < b.pkt.sat_id;
            return a.pkt.beam_id < b.pkt.beam_id;
        }
        if (sort_idx_ == 2u) {
            return a.pkt.snr_db > b.pkt.snr_db;
        }
        return a.age_sec < b.age_sec;
    });
    recent_entries_view.set_dirty();
}

void IridiumRxView::log_entry_csv(const IraEntry& entry) {
    File log_file;
    const auto err = log_file.append(u"/LOGS/IRIDIUM_IRA.CSV");
    if (err.is_valid()) {
        return;
    }
    if (!header_written_ && log_file.size() == 0u) {
        log_file.write_line("TIME,SAT,BEAM,X_KM,Y_KM,Z_KM,R_KM,ALT_KM,LAT,LON,DOPPLER_HZ,RSSI,SNR,BCH_ERR,SLOT,PAGES,TMSI");
        header_written_ = true;
    }

    rtc::RTC dt{};
    rtcGetTime(&RTCD1, &dt);
    const auto& pk = entry.pkt;

    char line[140];
    char* p = append_uint(line, dt.hour(), 2u, '0');
    *p++ = ':';
    p = append_uint(p, dt.minute(), 2u, '0');
    *p++ = ':';
    p = append_uint(p, dt.second(), 2u, '0');
    *p++ = ',';
    p = append_uint(p, pk.sat_id);
    *p++ = ',';
    p = append_uint(p, pk.beam_id);
    *p++ = ',';
    p = append_int(p, pk.pos_x_km);
    *p++ = ',';
    p = append_int(p, pk.pos_y_km);
    *p++ = ',';
    p = append_int(p, pk.pos_z_km);
    *p++ = ',';
    p = append_uint(p, pk.radius_km);
    *p++ = ',';
    p = append_int(p, pk.alt_km);
    *p++ = ',';
    p = append_deg_x100(p, pk.lat_deg_x100);
    *p++ = ',';
    p = append_deg_x100(p, pk.lon_deg_x100);
    *p++ = ',';
    p = append_int(p, pk.doppler_hz);
    *p++ = ',';
    p = append_int(p, pk.rssi_dbm);
    *p++ = ',';
    p = append_int(p, pk.snr_db);
    *p++ = ',';
    p = append_uint(p, pk.bch_errors);
    *p++ = ',';
    p = append_uint(p, pk.slot);
    *p++ = ',';
    if ((pk.flags & iridium::kFlagPagesValid) != 0u) {
        p = append_uint(p, pk.page_count);
        *p++ = ',';
        if (pk.page_count > 0u) {
            append_hex32(p, pk.last_tmsi);
        } else {
            *p = '\0';
        }
    } else {
        *p++ = ',';
        *p = '\0';
    }
    log_file.write_line(line);
}

void IridiumRxView::on_ira_packet(const iridium::IraPacket& pkt) {
    last_doppler_hz_ = pkt.doppler_hz;
    const auto key = IraEntry::make_key(pkt.sat_id, pkt.beam_id);
    auto& entry = ::on_packet(entries_, key);
    entry.pkt = pkt;
    entry.age_sec = 0u;
    if (entry.hits < 65535u) {
        ++entry.hits;
    }

    if (entries_.size() > kMaxEntries) {
        entries_.pop_back();
    }

    if (logging_enabled_) {
        log_entry_csv(entry);
    }

    if (locked_detail_ && detail_view.entry().key() == key) {
        detail_view.set_entry(entry, false);
    } else {
        sort_entries();
        update_status_bar();
    }
}

void IridiumRxView::on_telemetry(const IridiumTelemetryMessage& msg) {
    live_rssi_dbm_ = msg.rssi_dbm;
    live_peak_dbm_ = msg.peak_rssi_dbm;
    bursts_seen_ = msg.bursts_seen;
    ira_decoded_ = msg.ira_decoded;
    if (msg.ira_decoded > 0u) {
        last_doppler_hz_ = msg.last_doppler_hz;
    }

    if (locked_detail_) {
        detail_view.update_signal(live_peak_dbm_);
        return;
    }

    status_bar.set_rssi(live_peak_dbm_);
    update_status_bar();
}

void IridiumRxView::on_tick_second() {
    if (entries_.empty()) {
        return;
    }
    for (auto& e : entries_) {
        if (e.age_sec < 9999u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view.set_dirty();
    }
}

void IridiumRxView::set_list_hidden(bool hide) {
    Widget* const widgets[] = {
        &field_chan,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &field_freq,
        &text_doppler,
        &field_sort,
        &button_log,
        &button_clear,
        &text_status,
        &status_bar,
        &recent_entries_view,
    };
    for (auto* w : widgets) {
        w->hidden(hide);
    }
}

void IridiumRxView::on_show_list() {
    locked_detail_ = false;
    detail_view.hidden(true);
    set_list_hidden(false);
    last_status_buf_[0] = '\0';
    update_status_bar();
    set_dirty();
    recent_entries_view.focus();
}

void IridiumRxView::on_show_detail(const IraEntry& entry) {
    locked_detail_ = true;
    set_list_hidden(true);
    detail_view.hidden(false);
    detail_view.set_entry(entry, true);
    detail_view.focus();
}

}  // namespace ui::external_app::iridium_rx

namespace ui {

template <>
void RecentEntriesTable<ui::external_app::iridium_rx::IraEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace ui::external_app::iridium_rx;
    char buf[36];
    char* p = buf;
    const auto& pk = entry.pkt;

    p = append_uint(p, pk.sat_id, 3u, ' ');
    *p++ = ' ';
    p = append_uint(p, pk.beam_id, 2u, ' ');
    *p++ = ' ';
    p = append_int(p, pk.pos_x_km, 5u);
    *p++ = ' ';
    p = append_int(p, pk.pos_y_km, 5u);
    *p++ = ' ';
    p = append_int(p, pk.pos_z_km, 5u);
    *p++ = ' ';
    if ((pk.flags & iridium::kFlagPagesValid) != 0u) {
        *p++ = (pk.page_count <= 9u) ? static_cast<char>('0' + pk.page_count) : '+';
    } else {
        *p++ = ' ';
    }
    *p++ = ' ';

    if (entry.age_sec < 60u) {
        p = append_uint(p, entry.age_sec, 2u, ' ');
        *p++ = 's';
    } else {
        uint32_t mins = entry.age_sec / 60u;
        if (mins > 99u) mins = 99u;
        p = append_uint(p, mins, 2u, ' ');
        *p++ = 'm';
    }
    while (p < buf + 30) {
        *p++ = ' ';
    }
    *p = '\0';

    Color fg = style.foreground;
    if (!has_focus() || style.background.v == Theme::getInstance()->bg_darkest->background.v) {
        if (entry.age_sec <= 15u) {
            fg = (pk.bch_errors == 0u)
                     ? Theme::getInstance()->fg_green->foreground
                     : Theme::getInstance()->fg_cyan->foreground;
        } else if (entry.age_sec > 60u) {
            fg = Theme::getInstance()->fg_medium->foreground;
        }
    }
    const Style row_style{style.font, style.background, fg};
    painter.draw_string(target_rect.location(), row_style, buf);
}

}  // namespace ui
