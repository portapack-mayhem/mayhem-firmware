#include "ui_umts_rx.hpp"

#include <algorithm>
#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"
#include "string_format.hpp"

using namespace portapack;

namespace ui::external_app::umts_rx {

namespace {

struct BandRange {
    umts::Band band;
    uint16_t uarfcn_min;
    uint16_t uarfcn_max;
    uint16_t dl_offset_x10;
    uint16_t ul_duplex_x10;
    const char* name;
};

constexpr BandRange kBandRanges[5] = {
    {umts::Band::B1_2100, 10562u, 10838u, 0u, 1900u, "B1"},
    {umts::Band::B8_900, 2937u, 3088u, 3400u, 450u, "B8"},
    {umts::Band::B2_1900, 9662u, 9938u, 0u, 800u, "B2"},
    {umts::Band::B5_850, 4357u, 4458u, 0u, 450u, "B5"},
    {umts::Band::B4_1700, 1537u, 1738u, 18050u, 4000u, "B4"},
};

const BandRange& band_info(umts::Band b) {
    const uint8_t idx = static_cast<uint8_t>(b);
    return kBandRanges[(idx < 5u) ? idx : 0u];
}

uint32_t uarfcn_to_dl_hz(umts::Band b, uint16_t uarfcn) {
    const auto& br = band_info(b);
    const uint32_t mhz_x10 = static_cast<uint32_t>(br.dl_offset_x10) + static_cast<uint32_t>(uarfcn) * 2u;
    return mhz_x10 * 100000u;
}

uint32_t uarfcn_to_ul_hz(umts::Band b, uint16_t uarfcn) {
    const auto& br = band_info(b);
    const uint32_t dl_x10 = static_cast<uint32_t>(br.dl_offset_x10) + static_cast<uint32_t>(uarfcn) * 2u;
    const uint32_t ul_x10 = (dl_x10 > br.ul_duplex_x10) ? (dl_x10 - br.ul_duplex_x10) : 0u;
    return ul_x10 * 100000u;
}

bool hz_to_band_uarfcn(uint64_t freq_hz, umts::Band& out_band, uint16_t& out_uarfcn) {
    const uint32_t mhz_x10 = static_cast<uint32_t>((freq_hz + 50000ULL) / 100000ULL);
    for (uint8_t i = 0u; i < 5u; ++i) {
        const auto& br = kBandRanges[i];
        const uint32_t f_min = static_cast<uint32_t>(br.dl_offset_x10) + static_cast<uint32_t>(br.uarfcn_min) * 2u;
        const uint32_t f_max = static_cast<uint32_t>(br.dl_offset_x10) + static_cast<uint32_t>(br.uarfcn_max) * 2u;
        if (mhz_x10 >= f_min && mhz_x10 <= f_max) {
            out_band = br.band;
            out_uarfcn = static_cast<uint16_t>((mhz_x10 - br.dl_offset_x10 + 1u) / 2u);
            return true;
        }
    }
    return false;
}

umts::Band uarfcn_to_band(uint16_t uarfcn, umts::Band fallback) {
    for (uint8_t i = 0u; i < 5u; ++i) {
        if (uarfcn >= kBandRanges[i].uarfcn_min && uarfcn <= kBandRanges[i].uarfcn_max) {
            return kBandRanges[i].band;
        }
    }
    return fallback;
}

const char* sync_state_str(umts::SyncState s) {
    switch (s) {
        case umts::SyncState::SlotLock:
            return "SLOT";
        case umts::SyncState::FrameLock:
            return "FRM ";
        case umts::SyncState::PscLock:
            return "PSC ";
        case umts::SyncState::BchLock:
            return "BCH ";
        default:
            return "SRCH";
    }
}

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

char* append_hex(char* dst, uint32_t val, uint8_t digits) {
    static constexpr char kHex[17] = "0123456789ABCDEF";
    for (int8_t i = static_cast<int8_t>(digits) - 1; i >= 0; --i) {
        *dst++ = kHex[(val >> (static_cast<uint8_t>(i) * 4u)) & 0x0Fu];
    }
    *dst = '\0';
    return dst;
}

char* append_mhz_1(char* dst, uint32_t hz) {
    const uint32_t mhz_x10 = (hz + 50000u) / 100000u;
    dst = append_uint(dst, mhz_x10 / 10u);
    *dst++ = '.';
    *dst++ = static_cast<char>('0' + (mhz_x10 % 10u));
    *dst = '\0';
    return dst;
}

uint16_t step_from_idx(uint8_t idx) {
    if (idx == 1u) return 5u;
    if (idx == 2u) return 25u;
    return 1u;
}

}  // namespace

void UmtsSignalBar::set_rssi(int8_t dbm) {
    if (dbm < -120) dbm = -120;
    if (dbm > -30) dbm = -30;
    const int8_t prev_rssi = rssi_dbm_;
    const int8_t prev_peak = peak_dbm_;
    rssi_dbm_ = dbm;
    if (dbm >= peak_dbm_) {
        peak_dbm_ = dbm;
        peak_hold_ = 16u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_dbm_ > dbm) {
        --peak_dbm_;
    }
    if (rssi_dbm_ != prev_rssi || peak_dbm_ != prev_peak) {
        set_dirty();
    }
}

void UmtsSignalBar::reset_peak() {
    rssi_dbm_ = -120;
    peak_dbm_ = -120;
    peak_hold_ = 0u;
    set_dirty();
}

void UmtsSignalBar::paint(Painter& painter) {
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

UmtsCellDetailView::UmtsCellDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_freq,
        &text_psc,
        &text_plmn,
        &text_lac,
        &text_cid,
        &text_sfn,
        &text_rscp,
        &text_rssi,
        &text_cfo,
        &signal_bar,
        &text_info,
        &button_log,
        &button_unlock,
        &button_back,
    });

    text_hdr.set_style(Theme::getInstance()->fg_cyan);
    text_info.set_style(Theme::getInstance()->fg_medium);

    button_log.on_select = [this](Button&) {
        if (on_log_entry) {
            on_log_entry(entry_);
        }
    };

    button_unlock.on_select = [this](Button&) {
        if (on_unlock) {
            on_unlock();
        }
    };

    button_back.on_select = [this](Button&) {
        if (on_close) {
            on_close();
        }
    };
}

void UmtsCellDetailView::focus() {
    button_back.focus();
}

void UmtsCellDetailView::set_entry(const UmtsCellEntry& entry, bool reset_live) {
    entry_ = entry;
    if (reset_live) {
        live_sync_ = (entry_.info.flags & umts::kFlagValidMib) ? umts::SyncState::BchLock : umts::SyncState::PscLock;
        live_sfn_ = entry_.info.sfn;
        live_cfo_hz_ = entry_.info.cfo_hz;
        live_rscp_dbm_ = entry_.info.rscp_dbm;
        live_ecio_db_ = entry_.info.ecio_db;
        live_rssi_dbm_ = entry_.info.rssi_dbm;
        live_snr_db_ = entry_.info.snr_db;
        telem_div_ = 0u;
        signal_bar.reset_peak();
        signal_bar.set_rssi(live_rssi_dbm_);
    } else {
        live_sfn_ = entry_.info.sfn;
        live_cfo_hz_ = entry_.info.cfo_hz;
        live_rscp_dbm_ = entry_.info.rscp_dbm;
        live_ecio_db_ = entry_.info.ecio_db;
        live_rssi_dbm_ = entry_.info.rssi_dbm;
        live_snr_db_ = entry_.info.snr_db;
    }
    refresh_cell_fields();
    refresh_live_fields(true);
}

void UmtsCellDetailView::update_telemetry(const UmtsTelemetryMessage& msg) {
    live_sync_ = msg.sync_state;
    live_rssi_dbm_ = msg.rssi_dbm;
    live_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= umts::SyncState::PscLock) {
        live_rscp_dbm_ = msg.rscp_dbm;
        live_ecio_db_ = msg.ecio_db;
        live_snr_db_ = msg.snr_db;
    }
    if (msg.sync_state == umts::SyncState::BchLock) {
        live_sfn_ = msg.sfn;
    }

    ++telem_div_;
    if ((telem_div_ & 1u) == 0u) {
        const int16_t bar_val = (msg.sync_state >= umts::SyncState::PscLock) ? msg.rscp_dbm : msg.rssi_dbm;
        signal_bar.set_rssi(static_cast<int8_t>(bar_val < -120 ? -120 : bar_val));
    }
    if (telem_div_ >= 4u) {
        telem_div_ = 0u;
        refresh_live_fields(false);
    }
}

void UmtsCellDetailView::refresh_cell_fields() {
    char buf[36];
    const auto& ci = entry_.info;

    char* p = append_str(buf, "DL:");
    p = append_mhz_1(p, uarfcn_to_dl_hz(entry_.band, entry_.uarfcn));
    p = append_str(p, "M UL:");
    p = append_mhz_1(p, uarfcn_to_ul_hz(entry_.band, entry_.uarfcn));
    append_str(p, "M");
    set_text_cstr(text_freq, buf);

    p = append_str(buf, "PSC:");
    p = append_uint(p, ci.psc);
    p = append_str(p, " SCG:");
    p = append_uint(p, ci.scg);
    p = append_str(p, " STTD:");
    append_str(p, (ci.flags & umts::kFlagSttd) ? "Y" : "N");
    set_text_cstr(text_psc, buf);

    p = append_str(buf, "PLMN:");
    if (ci.flags & umts::kFlagValidMib) {
        p = append_uint(p, ci.mcc, 3u, '0');
        *p++ = '-';
        p = append_uint(p, ci.mnc, (ci.flags & umts::kFlagMnc3Digits) ? 3u : 2u, '0');
        p = append_str(p, "  VTag:");
        append_uint(p, ci.mib_vtag);
    } else {
        append_str(p, "---    VTag:-");
    }
    set_text_cstr(text_plmn, buf);

    p = append_str(buf, "LAC:");
    if (ci.flags & umts::kFlagValidSib1) {
        p = append_str(p, "0x");
        p = append_hex(p, ci.lac, 4u);
        p = append_str(p, "  RAC:");
        if (ci.flags & umts::kFlagValidRac) {
            p = append_str(p, "0x");
            append_hex(p, ci.rac, 2u);
        } else {
            append_str(p, "--");
        }
    } else {
        append_str(p, "----    RAC:--");
    }
    set_text_cstr(text_lac, buf);

    p = append_str(buf, "CID:");
    if (ci.flags & umts::kFlagValidSib3) {
        const uint32_t rnc = (ci.cell_id >> 16) & 0x0FFFu;
        const uint32_t cid = ci.cell_id & 0xFFFFu;
        p = append_hex(p, ci.cell_id, 7u);
        p = append_str(p, " (");
        p = append_uint(p, rnc);
        *p++ = '/';
        p = append_uint(p, cid);
        append_str(p, ")");
    } else {
        append_str(p, "-------");
    }
    set_text_cstr(text_cid, buf);
}

void UmtsCellDetailView::refresh_live_fields(bool force) {
    char buf[36];
    const auto& ci = entry_.info;
    const auto& br = band_info(entry_.band);

    if (force || live_sync_ != shown_sync_) {
        shown_sync_ = live_sync_;
        char* p = append_str(buf, br.name);
        p = append_str(p, " UARFCN:");
        p = append_uint(p, entry_.uarfcn);
        p = append_str(p, "  ");
        append_str(p, sync_state_str(live_sync_));
        set_text_cstr(text_hdr, buf);
    }

    if (force || live_sfn_ != shown_sfn_) {
        shown_sfn_ = live_sfn_;
        char* p = append_str(buf, "SFN:");
        if (live_sync_ >= umts::SyncState::BchLock || (ci.flags & umts::kFlagValidMib)) {
            p = append_uint(p, live_sfn_, 4u, '0');
        } else {
            p = append_str(p, "----");
        }
        p = append_str(p, "  SIB:");
        *p++ = (ci.flags & umts::kFlagValidMib) ? 'M' : '-';
        *p++ = ' ';
        *p++ = (ci.flags & umts::kFlagValidSib1) ? '1' : '-';
        *p++ = ' ';
        *p++ = (ci.flags & umts::kFlagValidSib3) ? '3' : '-';
        if (ci.flags & umts::kFlagSib4Present) {
            append_str(p, " S4");
        } else {
            *p = '\0';
        }
        set_text_cstr(text_sfn, buf);
    }

    if (force || live_rscp_dbm_ != shown_rscp_dbm_ || live_ecio_db_ != shown_ecio_db_) {
        shown_rscp_dbm_ = live_rscp_dbm_;
        shown_ecio_db_ = live_ecio_db_;
        char* p = append_str(buf, "RSCP:");
        p = append_int(p, live_rscp_dbm_);
        p = append_str(p, "dBm EcIo:");
        p = append_int(p, live_ecio_db_);
        append_str(p, "dB");
        set_text_cstr(text_rscp, buf);
    }

    if (force || live_rssi_dbm_ != shown_rssi_dbm_ || live_snr_db_ != shown_snr_db_) {
        shown_rssi_dbm_ = live_rssi_dbm_;
        shown_snr_db_ = live_snr_db_;
        char* p = append_str(buf, "RSSI:");
        p = append_int(p, live_rssi_dbm_);
        p = append_str(p, "dBm SNR:");
        p = append_int(p, live_snr_db_);
        append_str(p, "dB");
        set_text_cstr(text_rssi, buf);
    }

    if (force || live_cfo_hz_ != shown_cfo_hz_) {
        shown_cfo_hz_ = live_cfo_hz_;
        const uint32_t dl_mhz = uarfcn_to_dl_hz(entry_.band, entry_.uarfcn) / 1000000u;
        const int32_t ppm_x10 = (dl_mhz > 0u) ? ((static_cast<int32_t>(live_cfo_hz_) * 10) / static_cast<int32_t>(dl_mhz)) : 0;
        const int32_t ap = (ppm_x10 < 0) ? -ppm_x10 : ppm_x10;
        char* p = append_str(buf, "CFO:");
        p = append_int(p, live_cfo_hz_, 0u, true);
        p = append_str(p, "Hz (");
        *p++ = (ppm_x10 < 0) ? '-' : '+';
        p = append_uint(p, static_cast<uint32_t>(ap / 10));
        *p++ = '.';
        *p++ = static_cast<char>('0' + (ap % 10));
        append_str(p, "ppm)");
        set_text_cstr(text_cfo, buf);
    }
}

UmtsRxView::UmtsRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_umts_rx);

    add_children({
        &button_scan,
        &field_band,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &label_ch,
        &field_uarfcn,
        &field_freq,
        &text_ul,
        &field_sort,
        &field_step,
        &button_log,
        &button_clear,
        &text_status,
        &status_bar,
        &recent_entries_view,
        &detail_view,
    });

    detail_view.hidden(true);

    label_sq.set_style(Theme::getInstance()->fg_medium);
    label_ch.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_cyan);

    if (band_idx_ > 5u) band_idx_ = 0u;
    if (step_idx_ > 2u) step_idx_ = 0u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_band.set_selected_index(band_idx_, false);
    field_step.set_selected_index(step_idx_, false);
    field_sort.set_selected_index(sort_idx_, false);
    field_squelch.set_value(squelch_dbm_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    button_scan.on_select = [this](Button&) {
        scanning_ = !scanning_;
        set_btn_cstr(button_scan, scanning_ ? "Stop" : "Scan");
        if (scanning_) {
            reset_scan_cursor();
            tune_channel(current_band_, current_uarfcn_);
        } else {
            update_status_bar();
        }
    };

    field_band.on_change = [this](size_t idx, OptionsField::value_t) {
        band_idx_ = static_cast<uint8_t>(idx);
        reset_scan_cursor();
        tune_channel(current_band_, current_uarfcn_);
    };

    field_step.on_change = [this](size_t idx, OptionsField::value_t) {
        step_idx_ = static_cast<uint8_t>(idx);
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_dbm_ = static_cast<int8_t>(v);
        configure_baseband(false);
    };

    field_uarfcn.on_change = [this](int32_t v) {
        if (syncing_fields_ || locked_detail_) {
            return;
        }
        scanning_ = false;
        set_btn_cstr(button_scan, "Scan");
        const uint16_t ch = static_cast<uint16_t>(v);
        const umts::Band b = uarfcn_to_band(ch, current_band_);
        tune_channel(b, ch);
    };

    field_freq.set_step(200000);
    field_freq.updated = [this](rf::Frequency f) {
        if (syncing_fields_ || locked_detail_) {
            return;
        }
        scanning_ = false;
        set_btn_cstr(button_scan, "Scan");
        umts::Band b = current_band_;
        uint16_t ch = current_uarfcn_;
        if (hz_to_band_uarfcn(static_cast<uint64_t>(f), b, ch)) {
            tune_channel(b, ch);
        } else {
            receiver_model.set_target_frequency(f);
            ++tune_gen_;
            configure_baseband(true);
        }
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

    recent_entries_view.on_select = [this](const UmtsCellEntry& entry) {
        on_show_detail(entry);
    };

    detail_view.on_close = [this]() {
        on_show_list();
    };

    detail_view.on_unlock = [this]() {
        on_show_list();
        scanning_ = true;
        set_btn_cstr(button_scan, "Stop");
        advance_scan_channel();
    };

    detail_view.on_log_entry = [this](const UmtsCellEntry& entry) {
        log_cell_csv(entry);
    };

    receiver_model.set_modulation(ReceiverModel::Mode::SpectrumAnalysis);
    receiver_model.set_sampling_rate(umts::kFs);
    receiver_model.set_baseband_bandwidth(umts::kBw);
    receiver_model.enable();

    reset_scan_cursor();
    scanning_ = true;
    set_btn_cstr(button_scan, "Stop");
    tune_channel(current_band_, current_uarfcn_);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

UmtsRxView::~UmtsRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void UmtsRxView::set_parent_rect(const Rect new_parent_rect) {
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

void UmtsRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void UmtsRxView::focus() {
    if (locked_detail_) {
        detail_view.focus();
    } else {
        button_scan.focus();
    }
}

void UmtsRxView::configure_baseband(bool reset_sync) {
    const UmtsRxConfigureMessage msg{
        uarfcn_to_dl_hz(current_band_, current_uarfcn_),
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

void UmtsRxView::tune_channel(umts::Band band, uint16_t uarfcn) {
    current_band_ = band;
    current_uarfcn_ = uarfcn;
    ++tune_gen_;
    dwell_ms_ = 0u;
    empty_ms_ = 0u;
    got_cell_on_ch_ = false;
    got_mib_on_ch_ = false;
    live_sync_ = umts::SyncState::Searching;
    live_signal_ = false;
    live_psc_ = 0u;

    const uint32_t dl_hz = uarfcn_to_dl_hz(band, uarfcn);
    receiver_model.set_target_frequency(dl_hz);
    configure_baseband(true);
    update_freq_and_uarfcn_display();
    update_status_bar();
}

void UmtsRxView::update_freq_and_uarfcn_display() {
    syncing_fields_ = true;
    field_uarfcn.set_value(current_uarfcn_, false);
    field_freq.set_value(uarfcn_to_dl_hz(current_band_, current_uarfcn_));
    syncing_fields_ = false;

    char buf[16];
    const auto& br = band_info(current_band_);
    char* p = append_str(buf, br.name);
    p = append_str(p, " UL");
    append_mhz_1(p, uarfcn_to_ul_hz(current_band_, current_uarfcn_));
    set_text_cstr(text_ul, buf);
}

void UmtsRxView::update_status_bar() {
    char buf[28];
    char* p = append_str(buf, scanning_ ? "SCN " : "HLD ");
    p = append_str(p, sync_state_str(live_sync_));
    *p++ = ' ';
    p = append_int(p, live_rssi_dbm_, 4u);
    if (live_sync_ >= umts::SyncState::PscLock) {
        p = append_str(p, " P");
        append_uint(p, live_psc_);
    } else {
        p = append_str(p, " C:");
        append_uint(p, static_cast<uint32_t>(entries_.size()));
    }
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }
}

void UmtsRxView::reset_scan_cursor() {
    if (band_idx_ < 5u) {
        scan_band_pos_ = band_idx_;
    } else {
        scan_band_pos_ = 0u;
    }
    const auto& br = kBandRanges[scan_band_pos_];
    current_band_ = br.band;
    current_uarfcn_ = br.uarfcn_min;
}

void UmtsRxView::advance_scan_channel() {
    const auto& br = kBandRanges[scan_band_pos_];
    const uint16_t step = step_from_idx(step_idx_);
    if (current_uarfcn_ + step <= br.uarfcn_max) {
        current_uarfcn_ = static_cast<uint16_t>(current_uarfcn_ + step);
    } else {
        if (band_idx_ == 5u) {
            scan_band_pos_ = static_cast<uint8_t>((scan_band_pos_ + 1u) % 5u);
        }
        const auto& next_br = kBandRanges[scan_band_pos_];
        current_band_ = next_br.band;
        current_uarfcn_ = next_br.uarfcn_min;
    }
    tune_channel(current_band_, current_uarfcn_);
}

void UmtsRxView::sort_entries() {
    entries_.sort([this](const UmtsCellEntry& a, const UmtsCellEntry& b) {
        if (sort_idx_ == 1u) {
            return a.info.rscp_dbm > b.info.rscp_dbm;
        }
        if (sort_idx_ == 2u) {
            if (a.uarfcn != b.uarfcn) return a.uarfcn < b.uarfcn;
            return a.info.psc < b.info.psc;
        }
        return a.age_sec < b.age_sec;
    });
    recent_entries_view.set_dirty();
}

void UmtsRxView::log_cell_csv(const UmtsCellEntry& entry) {
    File log_file;
    const auto err = log_file.append(u"/LOGS/UMTS_SCAN.CSV");
    if (err.is_valid()) {
        return;
    }
    if (!header_written_ && log_file.size() == 0u) {
        log_file.write_line("TIME,BAND,UARFCN,DL_MHZ,UL_MHZ,PSC,SCG,MCC,MNC,LAC,RAC,CELL_ID,SFN,RSCP,ECIO,RSSI,CFO_HZ");
        header_written_ = true;
    }

    rtc::RTC dt{};
    rtcGetTime(&RTCD1, &dt);
    const auto& ci = entry.info;
    const auto& br = band_info(entry.band);

    char line[128];
    char* p = append_uint(line, dt.hour(), 2u, '0');
    *p++ = ':';
    p = append_uint(p, dt.minute(), 2u, '0');
    *p++ = ':';
    p = append_uint(p, dt.second(), 2u, '0');
    *p++ = ',';
    p = append_str(p, br.name);
    *p++ = ',';
    p = append_uint(p, entry.uarfcn);
    *p++ = ',';
    p = append_mhz_1(p, uarfcn_to_dl_hz(entry.band, entry.uarfcn));
    *p++ = ',';
    p = append_mhz_1(p, uarfcn_to_ul_hz(entry.band, entry.uarfcn));
    *p++ = ',';
    p = append_uint(p, ci.psc);
    *p++ = ',';
    p = append_uint(p, ci.scg);
    *p++ = ',';
    p = append_uint(p, ci.mcc, 3u, '0');
    *p++ = ',';
    p = append_uint(p, ci.mnc, (ci.flags & umts::kFlagMnc3Digits) ? 3u : 2u, '0');
    *p++ = ',';
    p = append_hex(p, ci.lac, 4u);
    *p++ = ',';
    p = append_hex(p, ci.rac, 2u);
    *p++ = ',';
    p = append_hex(p, ci.cell_id, 7u);
    *p++ = ',';
    p = append_uint(p, ci.sfn);
    *p++ = ',';
    p = append_int(p, ci.rscp_dbm);
    *p++ = ',';
    p = append_int(p, ci.ecio_db);
    *p++ = ',';
    p = append_int(p, ci.rssi_dbm);
    *p++ = ',';
    append_int(p, ci.cfo_hz);
    log_file.write_line(line);
}

void UmtsRxView::on_cell_message(const umts::CellInfo& info) {
    got_cell_on_ch_ = true;
    if (info.flags & umts::kFlagValidMib) {
        got_mib_on_ch_ = true;
    }

    const auto key = UmtsCellEntry::make_key(current_uarfcn_, info.psc);
    auto& entry = ::on_packet(entries_, key);
    const bool is_new = (entry.hits == 0u);

    entry.band = current_band_;
    entry.uarfcn = current_uarfcn_;
    entry.age_sec = 0u;
    if (entry.hits < 65535u) {
        ++entry.hits;
    }

    const uint8_t prev_flags = entry.info.flags;
    const uint16_t prev_mcc = entry.info.mcc;
    const uint16_t prev_mnc = entry.info.mnc;
    const uint16_t prev_lac = entry.info.lac;
    const uint8_t prev_rac = entry.info.rac;
    const uint32_t prev_cid = entry.info.cell_id;
    const uint8_t prev_vtag = entry.info.mib_vtag;

    entry.info = info;
    if (!(info.flags & umts::kFlagValidMib) && (prev_flags & umts::kFlagValidMib)) {
        entry.info.mcc = prev_mcc;
        entry.info.mnc = prev_mnc;
        entry.info.mib_vtag = prev_vtag;
        entry.info.flags |= umts::kFlagValidMib | (prev_flags & umts::kFlagMnc3Digits);
    }
    if (!(info.flags & umts::kFlagValidSib1) && (prev_flags & umts::kFlagValidSib1)) {
        entry.info.lac = prev_lac;
        entry.info.rac = prev_rac;
        entry.info.flags |= umts::kFlagValidSib1 | (prev_flags & umts::kFlagValidRac);
    }
    if (!(info.flags & umts::kFlagValidSib3) && (prev_flags & umts::kFlagValidSib3)) {
        entry.info.cell_id = prev_cid;
        entry.info.flags |= umts::kFlagValidSib3 | (prev_flags & umts::kFlagSib4Present);
    }

    if (entries_.size() > kMaxCells) {
        entries_.pop_back();
    }

    if (logging_enabled_ && (is_new || (entry.info.flags != prev_flags))) {
        log_cell_csv(entry);
    }

    if (locked_detail_ && detail_view.entry().key() == key) {
        detail_view.set_entry(entry, false);
    } else {
        sort_entries();
        update_status_bar();
    }
}

void UmtsRxView::on_telemetry_message(const UmtsTelemetryMessage& msg) {
    live_sync_ = msg.sync_state;
    live_rssi_dbm_ = msg.rssi_dbm;
    live_signal_ = msg.signal_present;
    live_psc_ = msg.psc;

    if (locked_detail_) {
        detail_view.update_telemetry(msg);
        return;
    }

    status_bar.set_rssi(live_rssi_dbm_);
    update_status_bar();

    if (!scanning_) {
        return;
    }

    dwell_ms_ = static_cast<uint16_t>(dwell_ms_ + 60u);
    if (!msg.signal_present && msg.sync_state == umts::SyncState::Searching) {
        empty_ms_ = static_cast<uint16_t>(empty_ms_ + 60u);
        if (empty_ms_ >= 60u) {
            advance_scan_channel();
            return;
        }
    } else {
        empty_ms_ = 0u;
    }

    if (got_mib_on_ch_ && dwell_ms_ >= 900u) {
        advance_scan_channel();
    } else if (got_cell_on_ch_ && dwell_ms_ >= 1200u) {
        advance_scan_channel();
    } else if (!got_cell_on_ch_ && msg.sync_state == umts::SyncState::Searching && dwell_ms_ >= 240u) {
        advance_scan_channel();
    } else if (!got_cell_on_ch_ && dwell_ms_ >= 600u) {
        advance_scan_channel();
    }
}

void UmtsRxView::on_tick_second() {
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

void UmtsRxView::on_show_list() {
    locked_detail_ = false;
    detail_view.hidden(true);

    button_scan.hidden(false);
    field_band.hidden(false);
    field_rf_amp.hidden(false);
    field_lna.hidden(false);
    field_vga.hidden(false);
    label_sq.hidden(false);
    field_squelch.hidden(false);
    label_ch.hidden(false);
    field_uarfcn.hidden(false);
    field_freq.hidden(false);
    text_ul.hidden(false);
    field_sort.hidden(false);
    field_step.hidden(false);
    button_log.hidden(false);
    button_clear.hidden(false);
    text_status.hidden(false);
    status_bar.hidden(false);
    recent_entries_view.hidden(false);

    set_dirty();
    recent_entries_view.focus();
}

void UmtsRxView::on_show_detail(const UmtsCellEntry& entry) {
    scanning_ = false;
    set_btn_cstr(button_scan, "Scan");
    locked_detail_ = true;

    button_scan.hidden(true);
    field_band.hidden(true);
    field_rf_amp.hidden(true);
    field_lna.hidden(true);
    field_vga.hidden(true);
    label_sq.hidden(true);
    field_squelch.hidden(true);
    label_ch.hidden(true);
    field_uarfcn.hidden(true);
    field_freq.hidden(true);
    text_ul.hidden(true);
    field_sort.hidden(true);
    field_step.hidden(true);
    button_log.hidden(true);
    button_clear.hidden(true);
    text_status.hidden(true);
    status_bar.hidden(true);
    recent_entries_view.hidden(true);

    detail_view.hidden(false);
    detail_view.set_entry(entry, true);
    tune_channel(entry.band, entry.uarfcn);
    detail_view.focus();
}

}  // namespace ui::external_app::umts_rx

namespace ui {

template <>
void RecentEntriesTable<ui::external_app::umts_rx::UmtsCellEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace ui::external_app::umts_rx;
    char buf[36];
    char* p = buf;
    const auto& ci = entry.info;

    p = append_uint(p, entry.uarfcn, 5u, ' ');
    *p++ = ' ';
    p = append_uint(p, ci.psc, 3u, ' ');
    *p++ = ' ';

    if (ci.flags & umts::kFlagValidMib) {
        p = append_uint(p, ci.mcc, 3u, '0');
        if (ci.flags & umts::kFlagMnc3Digits) {
            p = append_uint(p, ci.mnc, 3u, '0');
        } else {
            *p++ = '-';
            p = append_uint(p, ci.mnc, 2u, '0');
        }
    } else {
        p = append_str(p, "---   ");
    }
    *p++ = ' ';

    if (ci.flags & umts::kFlagValidSib1) {
        p = append_hex(p, ci.lac, 4u);
    } else {
        p = append_str(p, "----");
    }
    *p++ = ' ';

    const int16_t lvl = (ci.rscp_dbm > -140) ? ci.rscp_dbm : ci.rssi_dbm;
    p = append_int(p, lvl, 4u);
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
            fg = (ci.flags & umts::kFlagValidMib)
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
