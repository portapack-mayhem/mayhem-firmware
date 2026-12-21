#include "ui_wifi_rx.hpp"

#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::wifi_rx {

namespace {

constexpr uint8_t kScanOrder2g[13] = {
    1u, 6u, 11u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 10u, 12u, 13u};

constexpr char kSecShort[8][5] = {
    "OPEN",
    "WEP ",
    "WPA ",
    "WPA2",
    "W2-E",
    "W1/2",
    "W2/3",
    "WPA3",
};

constexpr char kSecLong[8][10] = {
    "OPEN",
    "WEP",
    "WPA-PSK",
    "WPA2-PSK",
    "WPA2-ENT",
    "WPA/WPA2",
    "WPA2/WPA3",
    "WPA3-SAE",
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

char* put_int(char* p, int32_t v, size_t width = 0u) {
    char tmp[14];
    char* q = tmp;
    if (v < 0) {
        *q++ = '-';
        v = -v;
    }
    q = put_uint(q, static_cast<uint32_t>(v));
    const size_t len = static_cast<size_t>(q - tmp);
    for (size_t i = len; i < width; ++i) {
        *p++ = ' ';
    }
    return put_str(p, tmp);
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

const char* sec_short_name(wifi::Security s) {
    const uint8_t idx = static_cast<uint8_t>(s);
    return (idx < 8u) ? kSecShort[idx] : kSecShort[0];
}

const char* sec_long_name(wifi::Security s) {
    const uint8_t idx = static_cast<uint8_t>(s);
    return (idx < 8u) ? kSecLong[idx] : kSecLong[0];
}

}  // namespace

void WifiSignalBar::set_db(int8_t db) {
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    level_db_ = db;
    if (db >= peak_db_) {
        peak_db_ = db;
        peak_hold_ = 12u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_db_ > db) {
        peak_db_ = static_cast<int8_t>(peak_db_ - 2);
        if (peak_db_ < db) peak_db_ = db;
    }
    set_dirty();
}

void WifiSignalBar::reset_peak() {
    level_db_ = -96;
    peak_db_ = -96;
    peak_hold_ = 0u;
    set_dirty();
}

void WifiSignalBar::paint(Painter& painter) {
    const Rect r = screen_rect();
    painter.fill_rectangle(r, Color::dark_grey());
    if (r.width() <= 2 || r.height() <= 2) {
        return;
    }

    const int32_t inner_w = r.width() - 2;
    const int32_t inner_h = r.height() - 2;
    const int32_t norm = static_cast<int32_t>(level_db_) + 96;
    int32_t fill_w = (norm * inner_w) / 96;
    if (fill_w < 0) fill_w = 0;
    if (fill_w > inner_w) fill_w = inner_w;

    Color bar_col = Color::red();
    if (level_db_ >= -55) {
        bar_col = Color::green();
    } else if (level_db_ >= -75) {
        bar_col = Color::yellow();
    }

    if (fill_w > 0) {
        painter.fill_rectangle({r.left() + 1, r.top() + 1, fill_w, inner_h}, bar_col);
    }

    const int32_t pnorm = static_cast<int32_t>(peak_db_) + 96;
    int32_t px = (pnorm * inner_w) / 96;
    if (px > 1 && px < inner_w) {
        painter.fill_rectangle({r.left() + 1 + px, r.top() + 1, 2, inner_h}, Color::white());
    }
}

WifiDetailView::WifiDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_ssid,
        &text_bssid,
        &text_ch,
        &text_sec,
        &text_meta,
        &text_rf,
        &signal_bar,
        &text_info,
        &button_log,
        &button_back,
    });

    text_ssid.set_style(Theme::getInstance()->fg_yellow);
    text_bssid.set_style(Theme::getInstance()->fg_cyan);
    text_sec.set_style(Theme::getInstance()->fg_green);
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

void WifiDetailView::focus() {
    button_back.focus();
}

void WifiDetailView::set_entry(const WifiApEntry& entry, bool reset_bar) {
    entry_ = entry;
    if (reset_bar) {
        live_db_ = entry.rssi_db;
        signal_bar.reset_peak();
        signal_bar.set_db(entry.rssi_db);
    }
    refresh_fields();
}

void WifiDetailView::update_db(int8_t db) {
    live_db_ = db;
    signal_bar.set_db(db);
    char buf[34];
    char* p = put_str(buf, "RSSI:");
    p = put_int(p, entry_.rssi_db, 3u);
    p = put_str(p, "dB Live:");
    p = put_int(p, live_db_, 3u);
    put_str(p, "dB");
    set_text_cstr(text_rf, buf);
}

void WifiDetailView::refresh_fields() {
    char buf[40];
    char* p = buf;

    if (entry_.ssid_len > 0u) {
        std::memcpy(buf, entry_.ssid, entry_.ssid_len);
        buf[entry_.ssid_len] = '\0';
        set_text_cstr(text_ssid, buf);
    } else {
        set_text_cstr(text_ssid, "<Hidden SSID>");
    }

    p = put_str(buf, "BSSID: ");
    put_bssid(p, entry_.bssid);
    set_text_cstr(text_bssid, buf);

    const uint32_t mhz = static_cast<uint32_t>(wifi::channel_to_freq_hz(entry_.channel) / 1000000ULL);
    p = put_str(buf, "CH:");
    p = put_uint(p, entry_.channel);
    p = put_str(p, " (");
    p = put_uint(p, mhz);
    p = put_str(p, "M) 11b");
    if (entry_.flags & wifi::kFlagHt11n) p = put_str(p, "/n");
    if (entry_.flags & wifi::kFlagVht11ac) p = put_str(p, "/ac");
    if (entry_.flags & wifi::kFlagHe11ax) put_str(p, "/ax");
    set_text_cstr(text_ch, buf);

    p = put_str(buf, "SEC: ");
    p = put_str(p, sec_long_name(entry_.security));
    if (entry_.flags & wifi::kFlagWps) {
        p = put_str(p, " WPS");
    }
    if (entry_.flags & wifi::kFlagProbeResp) {
        put_str(p, " PRB");
    }
    set_text_cstr(text_sec, buf);

    p = put_str(buf, "BI:");
    p = put_uint(p, entry_.beacon_int);
    p = put_str(p, "TU H:");
    p = put_uint(p, entry_.hits);
    put_str(p, " FCS:OK");
    set_text_cstr(text_meta, buf);

    update_db(live_db_);
}

WifiRxView::WifiRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_wifi_rx);

    add_children({
        &field_ch,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &button_scan,
        &text_status,
        &status_bar,
        &field_sort,
        &button_log,
        &button_clear,
        &text_cnt,
        &recent_entries_view_,
        &detail_view_,
    });

    detail_view_.hidden(true);

    text_cnt.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_cyan);

    if (sort_idx_ > 2u) sort_idx_ = 0u;

    syncing_ch_ = true;
    populate_channel_options();
    field_sort.set_selected_index(sort_idx_, false);
    syncing_ch_ = false;
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    field_ch.on_change = [this](size_t, OptionsField::value_t val) {
        if (syncing_ch_) {
            return;
        }
        if (locked_detail_) {
            on_show_list();
        }
        scanning_ = false;
        set_btn_cstr(button_scan, "Scan");
        tune_channel(static_cast<uint8_t>(val));
    };

    button_scan.on_select = [this](Button&) {
        scanning_ = !scanning_;
        set_btn_cstr(button_scan, scanning_ ? "Stop" : "Scan");
        if (scanning_) {
            scan_pos_ = 0u;
            tune_channel(kScanOrder2g[0]);
        }
        update_status_bar();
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
        recent_entries_view_.set_dirty();
        set_text_cstr(text_cnt, "AP:0");
        update_status_bar();
    };

    recent_entries_view_.on_select = [this](const WifiApEntry& entry) {
        on_show_detail(entry);
    };

    detail_view_.on_close = [this]() {
        on_show_list();
    };

    detail_view_.on_log_entry = [this](const WifiApEntry& entry) {
        log_ap_csv(entry);
    };

    receiver_model.set_sampling_rate(wifi::kDsssFs);
    receiver_model.set_baseband_bandwidth(wifi::kDsssBw);
    receiver_model.set_modulation(ReceiverModel::Mode::SpectrumAnalysis);
    receiver_model.enable();

    scanning_ = true;
    scan_pos_ = 0u;
    set_btn_cstr(button_scan, "Stop");
    tune_channel(kScanOrder2g[0]);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

WifiRxView::~WifiRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void WifiRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(detail_rect);
}

void WifiRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void WifiRxView::focus() {
    if (locked_detail_) {
        detail_view_.focus();
    } else {
        field_ch.focus();
    }
}

void WifiRxView::populate_channel_options() {
    OptionsField::options_t opts{};
    opts.reserve(wifi::kMaxChannel2g);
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

void WifiRxView::configure_baseband(bool reset_sync) {
    const WifiRxConfigureMessage msg{tune_gen_, cur_ch_, reset_sync};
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

void WifiRxView::tune_channel(uint8_t ch) {
    if (ch < wifi::kMinChannel || ch > wifi::kMaxChannel2g) {
        ch = 1u;
    }
    ++tune_gen_;
    cur_ch_ = ch;
    scan_ticks_ = 0u;

    syncing_ch_ = true;
    field_ch.set_selected_index(static_cast<size_t>(ch - 1u), false);
    syncing_ch_ = false;

    receiver_model.set_target_frequency(static_cast<rf::Frequency>(wifi::channel_to_freq_hz(ch)));
    configure_baseband(true);
    update_status_bar();
}

void WifiRxView::advance_scan() {
    scan_pos_ = static_cast<uint8_t>((scan_pos_ + 1u) % 13u);
    tune_channel(kScanOrder2g[scan_pos_]);
}

void WifiRxView::update_status_bar() {
    if (locked_detail_) {
        return;
    }
    char buf[28];
    const uint32_t mhz = static_cast<uint32_t>(wifi::channel_to_freq_hz(cur_ch_) / 1000000ULL);
    char* p = put_str(buf, scanning_ ? "SCN " : "LCK ");
    p = put_uint(p, mhz);
    p = put_str(p, "M B:");
    put_uint(p, total_beacons_);
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }
}

void WifiRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(entries_, [](const WifiApEntry& e) { return e.channel; }, true);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(entries_, [](const WifiApEntry& e) { return e.age_sec; }, true);
    } else {
        sortEntriesBy(entries_, [](const WifiApEntry& e) { return e.rssi_db; }, false);
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void WifiRxView::log_ap_csv(const WifiApEntry& e) {
    ensure_directory(logs_dir);
    const auto path = logs_dir / u"WIFI_BEACON.CSV";

    bool write_header = false;
    {
        File probe;
        if (probe.open(path).is_valid()) {
            write_header = true;
        }
    }

    File f;
    if (f.append(path).is_valid()) {
        return;
    }

    if (write_header) {
        static constexpr char kHeader[] = "timestamp,ch,freq_mhz,bssid,ssid,security,rssi_db,beacon_int\r\n";
        f.write(kHeader, sizeof(kHeader) - 1u);
    }

    const auto dt = rtc_time::now();
    const uint32_t mhz = static_cast<uint32_t>(wifi::channel_to_freq_hz(e.channel) / 1000000ULL);

    char row[144];
    char* p = row;
    p = put_uint(p, dt.year(), 4u, '0');
    *p++ = '-';
    p = put_uint(p, dt.month(), 2u, '0');
    *p++ = '-';
    p = put_uint(p, dt.day(), 2u, '0');
    *p++ = ' ';
    p = put_uint(p, dt.hour(), 2u, '0');
    *p++ = ':';
    p = put_uint(p, dt.minute(), 2u, '0');
    *p++ = ':';
    p = put_uint(p, dt.second(), 2u, '0');
    *p++ = ',';
    p = put_uint(p, e.channel);
    *p++ = ',';
    p = put_uint(p, mhz);
    *p++ = ',';
    p = put_bssid(p, e.bssid);
    *p++ = ',';
    *p++ = '"';
    for (uint8_t i = 0u; i < e.ssid_len; ++i) {
        const char c = e.ssid[i];
        *p++ = (c == '"') ? '\'' : c;
    }
    *p++ = '"';
    *p++ = ',';
    p = put_str(p, sec_long_name(e.security));
    *p++ = ',';
    p = put_int(p, e.rssi_db);
    *p++ = ',';
    p = put_uint(p, e.beacon_int);
    *p++ = '\r';
    *p++ = '\n';

    f.write(row, static_cast<size_t>(p - row));
}

void WifiRxView::on_wifi_beacon(const wifi::BeaconPacket& pkt) {
    ++total_beacons_;
    const auto key = WifiApEntry::make_key(pkt.bssid);
    auto it = find(entries_, key);
    const bool is_new = (it == entries_.end());
    if (is_new) {
        entries_.emplace_front(key);
        truncate_entries(entries_, kMaxAps);
        it = entries_.begin();
    }

    WifiApEntry& e = *it;
    std::memcpy(e.bssid, pkt.bssid, 6u);
    e.channel = (pkt.ds_channel >= 1u && pkt.ds_channel <= 14u) ? pkt.ds_channel : cur_ch_;
    if (pkt.ssid_len > 0u || is_new) {
        e.ssid_len = (pkt.ssid_len > 32u) ? 32u : pkt.ssid_len;
        std::memcpy(e.ssid, pkt.ssid, e.ssid_len);
        e.ssid[e.ssid_len] = '\0';
    }
    e.beacon_int = pkt.beacon_int;
    e.cap_info = pkt.cap_info;
    e.rssi_db = pkt.rssi_db;
    e.security = pkt.security;
    e.flags |= pkt.flags;
    e.age_sec = 0u;
    if (e.hits < 65535u) {
        ++e.hits;
    }

    if (logging_enabled_ && (is_new || (e.hits % 10u) == 0u)) {
        log_ap_csv(e);
    }

    char cnt_buf[10];
    char* p = put_str(cnt_buf, "AP:");
    put_uint(p, static_cast<uint32_t>(entries_.size()));
    set_text_cstr(text_cnt, cnt_buf);

    if (locked_detail_) {
        if (detail_view_.entry().key() == key) {
            detail_view_.set_entry(e, false);
        }
    } else {
        sort_entries();
        update_status_bar();
    }
}

void WifiRxView::on_channel_stats(const ChannelStatistics& stats) {
    int32_t db = stats.max_db;
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    live_db_ = static_cast<int8_t>(db);

    if (locked_detail_) {
        detail_view_.update_db(live_db_);
        return;
    }

    status_bar.set_db(live_db_);
    update_status_bar();

    if (!scanning_) {
        return;
    }

    ++scan_ticks_;
    if (scan_ticks_ >= 6u) {
        advance_scan();
    }
}

void WifiRxView::on_tick_second() {
    for (auto& e : entries_) {
        if (e.age_sec < 60000u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void WifiRxView::set_list_hidden(bool hide) {
    Widget* const widgets[] = {
        &button_scan,
        &text_status,
        &status_bar,
        &field_sort,
        &button_log,
        &button_clear,
        &text_cnt,
        &recent_entries_view_,
    };
    for (auto* w : widgets) {
        w->hidden(hide);
    }
}

void WifiRxView::on_show_list() {
    locked_detail_ = false;
    detail_view_.hidden(true);
    set_list_hidden(false);
    last_status_buf_[0] = '\0';
    update_status_bar();
    set_dirty();
    recent_entries_view_.set_dirty();
    recent_entries_view_.focus();
}

void WifiRxView::on_show_detail(const WifiApEntry& entry) {
    locked_detail_ = true;
    scanning_ = false;
    set_btn_cstr(button_scan, "Scan");
    if (entry.channel != cur_ch_) {
        tune_channel(entry.channel);
    }
    set_list_hidden(true);
    detail_view_.set_entry(entry, true);
    detail_view_.hidden(false);
    detail_view_.set_dirty();
    detail_view_.focus();
}

}  // namespace ui::external_app::wifi_rx

namespace ui {

template <>
void RecentEntriesTable<ui::external_app::wifi_rx::WifiApEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    (void)columns;
    using namespace ui::external_app::wifi_rx;

    char line[34];
    std::memset(line, ' ', 30u);
    line[30] = '\0';

    put_uint(line, entry.channel, 2u);
    line[2] = ' ';

    if (entry.ssid_len > 0u) {
        const size_t n = (entry.ssid_len > 14u) ? 14u : entry.ssid_len;
        std::memcpy(line + 3u, entry.ssid, n);
        for (size_t i = n; i < 14u; ++i) {
            line[3u + i] = ' ';
        }
    } else {
        std::memcpy(line + 3u, "<hidden>      ", 14u);
    }
    line[17] = ' ';

    const char* sec = sec_short_name(entry.security);
    std::memcpy(line + 18u, sec, 4u);
    line[22] = ' ';

    put_int(line + 23u, entry.rssi_db, 3u);
    line[26] = ' ';

    if (entry.age_sec < 1000u) {
        put_uint(line + 27u, entry.age_sec, 3u);
    } else {
        std::memcpy(line + 27u, "999", 3u);
    }
    line[30] = '\0';

    painter.draw_string(target_rect.location(), style, line);
}

}  // namespace ui
