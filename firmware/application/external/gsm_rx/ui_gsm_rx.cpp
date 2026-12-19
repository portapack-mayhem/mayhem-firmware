#include "ui_gsm_rx.hpp"

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::gsm_rx {

namespace {

char* put_str(char* p, const char* s) {
    while (*s) {
        *p++ = *s++;
    }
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
    return p;
}

char* put_int(char* p, int32_t v, size_t width = 0u, bool show_plus = false) {
    char tmp[14];
    char* t = tmp;
    uint32_t mag = 0u;
    if (v < 0) {
        *t++ = '-';
        mag = static_cast<uint32_t>(-v);
    } else {
        if (show_plus) {
            *t++ = '+';
        }
        mag = static_cast<uint32_t>(v);
    }
    char digits[12];
    size_t n = 0u;
    do {
        digits[n++] = static_cast<char>('0' + (mag % 10u));
        mag /= 10u;
    } while (mag != 0u);
    while (n > 0u) {
        *t++ = digits[--n];
    }
    const size_t total = static_cast<size_t>(t - tmp);
    for (size_t i = total; i < width; ++i) {
        *p++ = ' ';
    }
    for (size_t i = 0u; i < total; ++i) {
        *p++ = tmp[i];
    }
    return p;
}

char* put_hex(char* p, uint32_t v, size_t digits) {
    for (size_t i = digits; i > 0u; --i) {
        const uint8_t nib = static_cast<uint8_t>((v >> ((i - 1u) * 4u)) & 0x0Fu);
        *p++ = static_cast<char>((nib < 10u) ? ('0' + nib) : ('A' + nib - 10u));
    }
    return p;
}

char* put_mhz_1(char* p, uint64_t hz) {
    const uint32_t mhz = static_cast<uint32_t>(hz / 1000000ULL);
    const uint32_t tenth = static_cast<uint32_t>((hz % 1000000ULL) / 100000ULL);
    p = put_uint(p, mhz);
    *p++ = '.';
    *p++ = static_cast<char>('0' + tenth);
    return p;
}

void send_gsm_config(uint32_t carrier_hz, int8_t squelch_dbm, uint16_t tune_gen, bool reset_sync) {
    const GsmRxConfigureMessage message{carrier_hz, squelch_dbm, tune_gen, reset_sync};
    shared_memory.baseband_message = &message;
    lpc43xx::creg::m0apptxevent::assert_event();
#ifdef PRALINE
    auto count = 200000000u;
#else
    auto count = UINT32_MAX;
#endif
    while (shared_memory.baseband_message && --count) {
    }
    if (count == 0u) {
        chDbgPanic("GSM Msg Timeout");
    }
}

uint16_t first_arfcn_for_band(gsm::Band band) {
    if (band == gsm::Band::DCS1800 || band == gsm::Band::PCS1900) return 512u;
    if (band == gsm::Band::GSM850) return 128u;
    return 0u;
}

gsm::Band concrete_band(gsm::Band band) {
    return (band == gsm::Band::ALL) ? gsm::Band::EGSM900 : band;
}

__attribute__((noinline)) void set_text_cstr(Text& t, const char* s) {
    t.set(s);
}

__attribute__((noinline)) void set_btn_cstr(Button& b, const char* s) {
    b.set_text(s);
}

const char* sync_label(gsm::SyncState s) {
    if (s == gsm::SyncState::FcchLock) return "FCCH";
    if (s == gsm::SyncState::SchLock) return "SCH ";
    if (s == gsm::SyncState::BcchLock) return "BCCH";
    return "SRCH";
}

bool is_valid_arfcn(gsm::Band band, uint16_t arfcn) {
    if (band == gsm::Band::EGSM900) {
        return (arfcn <= 124u) || (arfcn >= 975u && arfcn <= 1023u);
    }
    if (band == gsm::Band::GSM850) {
        return (arfcn >= 128u && arfcn <= 251u);
    }
    if (band == gsm::Band::DCS1800) {
        return (arfcn >= 512u && arfcn <= 885u);
    }
    if (band == gsm::Band::PCS1900) {
        return (arfcn >= 512u && arfcn <= 810u);
    }
    if (band == gsm::Band::ALL) {
        return is_valid_arfcn(gsm::Band::EGSM900, arfcn) ||
               is_valid_arfcn(gsm::Band::GSM850, arfcn) ||
               is_valid_arfcn(gsm::Band::DCS1800, arfcn);
    }
    return false;
}

uint64_t arfcn_to_dl_hz(gsm::Band band, uint16_t arfcn) {
    if (band == gsm::Band::EGSM900) {
        if (arfcn <= 124u) {
            return 935000000ULL + static_cast<uint64_t>(arfcn) * 200000ULL;
        }
        if (arfcn >= 975u && arfcn <= 1023u) {
            return 935000000ULL - static_cast<uint64_t>(1024u - arfcn) * 200000ULL;
        }
        return 0ULL;
    }
    if (band == gsm::Band::GSM850) {
        if (arfcn >= 128u && arfcn <= 251u) {
            return 869200000ULL + static_cast<uint64_t>(arfcn - 128u) * 200000ULL;
        }
        return 0ULL;
    }
    if (band == gsm::Band::DCS1800) {
        if (arfcn >= 512u && arfcn <= 885u) {
            return 1805200000ULL + static_cast<uint64_t>(arfcn - 512u) * 200000ULL;
        }
        return 0ULL;
    }
    if (band == gsm::Band::PCS1900) {
        if (arfcn >= 512u && arfcn <= 810u) {
            return 1930200000ULL + static_cast<uint64_t>(arfcn - 512u) * 200000ULL;
        }
        return 0ULL;
    }
    return 0ULL;
}

uint64_t arfcn_to_ul_hz(gsm::Band band, uint16_t arfcn) {
    const uint64_t dl = arfcn_to_dl_hz(band, arfcn);
    if (dl == 0ULL) {
        return 0ULL;
    }
    if (band == gsm::Band::EGSM900 || band == gsm::Band::GSM850) {
        return dl - 45000000ULL;
    }
    if (band == gsm::Band::DCS1800) {
        return dl - 95000000ULL;
    }
    if (band == gsm::Band::PCS1900) {
        return dl - 80000000ULL;
    }
    return 0ULL;
}

bool dl_hz_to_arfcn(uint64_t freq_hz, gsm::Band& out_band, uint16_t& out_arfcn) {
    const uint64_t rounded = ((freq_hz + 100000ULL) / 200000ULL) * 200000ULL;
    if (rounded >= 869200000ULL && rounded <= 893800000ULL) {
        out_band = gsm::Band::GSM850;
        out_arfcn = static_cast<uint16_t>(128ULL + (rounded - 869200000ULL) / 200000ULL);
        return true;
    }
    if (rounded >= 925200000ULL && rounded <= 934800000ULL) {
        out_band = gsm::Band::EGSM900;
        out_arfcn = static_cast<uint16_t>(1024ULL - (935000000ULL - rounded) / 200000ULL);
        return true;
    }
    if (rounded >= 935000000ULL && rounded <= 959800000ULL) {
        out_band = gsm::Band::EGSM900;
        out_arfcn = static_cast<uint16_t>((rounded - 935000000ULL) / 200000ULL);
        return true;
    }
    if (rounded >= 1805200000ULL && rounded <= 1879800000ULL) {
        out_band = gsm::Band::DCS1800;
        out_arfcn = static_cast<uint16_t>(512ULL + (rounded - 1805200000ULL) / 200000ULL);
        return true;
    }
    if (rounded >= 1930200000ULL && rounded <= 1989800000ULL) {
        out_band = gsm::Band::PCS1900;
        out_arfcn = static_cast<uint16_t>(512ULL + (rounded - 1930200000ULL) / 200000ULL);
        return true;
    }
    return false;
}

const char* band_name(gsm::Band band) {
    if (band == gsm::Band::EGSM900) return "EGSM900";
    if (band == gsm::Band::DCS1800) return "DCS1800";
    if (band == gsm::Band::GSM850) return "GSM850";
    if (band == gsm::Band::PCS1900) return "PCS1900";
    if (band == gsm::Band::ALL) return "ALL";
    return "UNK";
}

const char* band_short_name(gsm::Band band) {
    if (band == gsm::Band::EGSM900) return "900";
    if (band == gsm::Band::DCS1800) return "1800";
    if (band == gsm::Band::GSM850) return "850";
    if (band == gsm::Band::PCS1900) return "1900";
    if (band == gsm::Band::ALL) return "ALL";
    return "?";
}

int8_t rxlev_to_dbm(uint8_t rxlev) {
    return static_cast<int8_t>(-110 + static_cast<int8_t>(rxlev & 0x3Fu));
}

int8_t txpwr_to_dbm(gsm::Band band, uint8_t pwr_ctrl) {
    const uint8_t lvl = pwr_ctrl & 0x1Fu;
    if (band == gsm::Band::DCS1800 || band == gsm::Band::PCS1900) {
        if (lvl <= 15u) {
            return static_cast<int8_t>(30 - static_cast<int8_t>(lvl * 2u));
        }
        if (lvl >= 29u) {
            return static_cast<int8_t>(36 - static_cast<int8_t>((lvl - 29u) * 2u));
        }
        return 0;
    }
    if (lvl <= 19u) {
        const int8_t v = static_cast<int8_t>(43 - static_cast<int8_t>(lvl * 2u));
        return (v > 39) ? 39 : v;
    }
    return 5;
}

}  // namespace

}  // namespace ui::external_app::gsm_rx

namespace ui {

template <>
void RecentEntriesTable<external_app::gsm_rx::GsmCellEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace external_app::gsm_rx;
    char buf[40];
    char* p = buf;

    p = put_uint(p, entry.arfcn, 4u);
    *p++ = ' ';

    const bool has_lai = (entry.info.flags & (gsm::CellInfo::kFlagValidSi3 | gsm::CellInfo::kFlagValidSi4)) != 0u;
    if (has_lai && entry.info.mcc != 0u) {
        p = put_uint(p, entry.info.mcc, 3u, '0');
        if (entry.info.flags & gsm::CellInfo::kFlagMnc3Digit) {
            p = put_uint(p, entry.info.mnc, 3u, '0');
        } else {
            *p++ = '-';
            p = put_uint(p, entry.info.mnc, 2u, '0');
        }
    } else {
        p = put_str(p, "------");
    }
    *p++ = ' ';

    if (has_lai) {
        p = put_hex(p, entry.info.lac, 4u);
    } else {
        p = put_str(p, "----");
    }
    *p++ = ' ';

    if (entry.info.flags & gsm::CellInfo::kFlagValidSi3) {
        p = put_hex(p, entry.info.cid, 4u);
    } else {
        p = put_str(p, "----");
    }
    *p++ = ' ';

    p = put_int(p, entry.info.rssi_dbm, 4u);
    *p++ = ' ';

    if (entry.age_sec < 60u) {
        p = put_uint(p, entry.age_sec, 2u);
        *p++ = 's';
    } else {
        uint32_t mins = entry.age_sec / 60u;
        if (mins > 99u) mins = 99u;
        p = put_uint(p, mins, 2u);
        *p++ = 'm';
    }
    *p = '\0';

    Color fg = style.foreground;
    if (!has_focus() || style.background.v == Theme::getInstance()->bg_darkest->background.v) {
        if (entry.age_sec <= 15u) {
            fg = Theme::getInstance()->fg_green->foreground;
        } else if (entry.age_sec > 60u) {
            fg = Theme::getInstance()->fg_medium->foreground;
        }
    }
    const Style row_style{style.font, style.background, fg};

    painter.draw_string(target_rect.location(), row_style, buf);
}

}  // namespace ui

namespace ui::external_app::gsm_rx {

void GsmSignalBar::set_rssi(int8_t dbm) {
    const int8_t old_rssi = rssi_dbm_;
    const int8_t old_peak = peak_dbm_;

    rssi_dbm_ = dbm;
    if (dbm >= peak_dbm_) {
        peak_dbm_ = dbm;
        peak_hold_ = 25u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_dbm_ > dbm) {
        --peak_dbm_;
    }

    if (rssi_dbm_ != old_rssi || peak_dbm_ != old_peak) {
        set_dirty();
    }
}

void GsmSignalBar::reset_peak() {
    peak_dbm_ = -120;
    peak_hold_ = 0u;
    set_dirty();
}

void GsmSignalBar::paint(Painter& painter) {
    const Rect r = screen_rect();
    painter.draw_rectangle(r, Color::dark_grey());

    const Dim inner_w = (r.width() > 2) ? (r.width() - 2) : 0;
    const Dim inner_h = (r.height() > 2) ? (r.height() - 2) : 0;
    if (inner_w == 0 || inner_h == 0) {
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
    const Dim peak_x = static_cast<Dim>(((peak_c + 120) * (inner_w - 2)) / 90);
    painter.fill_rectangle({ix + peak_x, iy, 2, inner_h}, Color::white());
}

GsmCellDetailView::GsmCellDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_freq,
        &text_plmn,
        &text_lac,
        &text_cid,
        &text_bsic,
        &text_rf,
        &text_cfo,
        &text_params,
        &text_flags,
        &signal_bar,
        &text_nb_hdr,
        &text_nb1,
        &text_nb2,
        &label_nb,
        &field_nb,
        &button_tune_nb,
        &button_log,
        &button_unlock,
        &button_back,
    });

    text_hdr.set_style(Theme::getInstance()->fg_green);

    button_tune_nb.on_select = [this](Button&) {
        const auto val = field_nb.selected_index_value();
        if (val >= 0 && on_tune_neighbor) {
            on_tune_neighbor(entry_.band, static_cast<uint16_t>(val));
        }
    };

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

void GsmCellDetailView::set_entry(const GsmCellEntry& entry, bool reset_live) {
    entry_ = entry;
    if (reset_live) {
        live_sync_ = gsm::SyncState::Searching;
        live_fn_ = entry.info.frame_number;
        live_cfo_hz_ = entry.info.cfo_hz;
        live_rssi_dbm_ = entry.info.rssi_dbm;
        live_snr_db_ = entry.info.snr_db;
        live_bsic_ = entry.info.bsic;
        prev_nb_count_ = 0xFFu;
        telem_div_ = 0u;
        signal_bar.reset_peak();
        signal_bar.set_rssi(live_rssi_dbm_);
    } else {
        live_fn_ = entry.info.frame_number;
        live_cfo_hz_ = entry.info.cfo_hz;
        live_rssi_dbm_ = entry.info.rssi_dbm;
        live_snr_db_ = entry.info.snr_db;
        live_bsic_ = entry.info.bsic;
    }

    refresh_cell_fields();
    refresh_live_fields(reset_live);

    if (entry_.neighbor_count != prev_nb_count_) {
        prev_nb_count_ = entry_.neighbor_count;
        rebuild_neighbor_options();
    }
}

void GsmCellDetailView::update_telemetry(const GsmTelemetryMessage& msg) {
    live_sync_ = msg.sync_state;
    live_rssi_dbm_ = msg.rssi_dbm;
    live_snr_db_ = msg.snr_db;
    live_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= gsm::SyncState::SchLock) {
        live_bsic_ = msg.bsic;
        live_fn_ = msg.frame_number;
    }

    ++telem_div_;
    if ((telem_div_ & 1u) == 0u) {
        signal_bar.set_rssi(live_rssi_dbm_);
    }
    if (telem_div_ >= 5u) {
        telem_div_ = 0u;
        refresh_live_fields(false);
    }
}

void GsmCellDetailView::refresh_cell_fields() {
    char line[36];
    char* p = nullptr;

    const uint64_t dl = arfcn_to_dl_hz(entry_.band, entry_.arfcn);
    const uint64_t ul = arfcn_to_ul_hz(entry_.band, entry_.arfcn);
    p = line;
    p = put_str(p, "DL:");
    p = put_mhz_1(p, dl);
    p = put_str(p, " UL:");
    p = put_mhz_1(p, ul);
    p = put_str(p, "MHz");
    *p = '\0';
    set_text_cstr(text_freq, line);

    const bool has_lai = (entry_.info.flags & (gsm::CellInfo::kFlagValidSi3 | gsm::CellInfo::kFlagValidSi4)) != 0u;
    p = line;
    p = put_str(p, "MCC:");
    if (has_lai && entry_.info.mcc != 0u) {
        p = put_uint(p, entry_.info.mcc, 3u, '0');
        p = put_str(p, "  MNC:");
        if (entry_.info.flags & gsm::CellInfo::kFlagMnc3Digit) {
            p = put_uint(p, entry_.info.mnc, 3u, '0');
        } else {
            p = put_uint(p, entry_.info.mnc, 2u, '0');
        }
    } else {
        p = put_str(p, "---  MNC:--");
    }
    *p = '\0';
    set_text_cstr(text_plmn, line);

    p = line;
    p = put_str(p, "LAC:");
    if (has_lai) {
        p = put_uint(p, entry_.info.lac);
        p = put_str(p, " (");
        p = put_hex(p, entry_.info.lac, 4u);
        *p++ = ')';
    } else {
        p = put_str(p, "-----");
    }
    *p = '\0';
    set_text_cstr(text_lac, line);

    p = line;
    p = put_str(p, "CID:");
    if (entry_.info.flags & gsm::CellInfo::kFlagValidSi3) {
        p = put_uint(p, entry_.info.cid);
        p = put_str(p, " (");
        p = put_hex(p, entry_.info.cid, 4u);
        *p++ = ')';
    } else {
        p = put_str(p, "-----");
    }
    *p = '\0';
    set_text_cstr(text_cid, line);

    p = line;
    p = put_str(p, "RXMIN:");
    if (has_lai) {
        p = put_int(p, rxlev_to_dbm(entry_.info.rxlev_access_min));
        p = put_str(p, " TXMAX:");
        p = put_int(p, txpwr_to_dbm(entry_.band, entry_.info.ms_txpwr_max_cch));
        p = put_str(p, "dBm");
    } else {
        p = put_str(p, "--- TXMAX:--");
    }
    *p = '\0';
    set_text_cstr(text_params, line);

    p = line;
    p = put_str(p, "GPRS:");
    p = put_str(p, (entry_.info.flags & gsm::CellInfo::kFlagGprs) ? "Y " : "N ");
    p = put_str(p, "CBCH:");
    p = put_str(p, (entry_.info.flags & gsm::CellInfo::kFlagCbch) ? "Y " : "N ");
    p = put_str(p, "ATT:");
    p = put_str(p, (entry_.info.flags & gsm::CellInfo::kFlagAtt) ? "Y" : "N");
    *p = '\0';
    set_text_cstr(text_flags, line);

    p = line;
    p = put_str(p, "Neighbors (");
    p = put_uint(p, entry_.neighbor_count);
    p = put_str(p, "):");
    *p = '\0';
    set_text_cstr(text_nb_hdr, line);

    p = line;
    size_t idx = 0u;
    while (idx < entry_.neighbor_count && (p - line) < 25) {
        p = put_uint(p, entry_.neighbors[idx++]);
        *p++ = ' ';
    }
    if (idx == 0u) {
        p = put_str(p, "None");
    }
    *p = '\0';
    set_text_cstr(text_nb1, line);

    p = line;
    while (idx < entry_.neighbor_count && (p - line) < 25) {
        p = put_uint(p, entry_.neighbors[idx++]);
        *p++ = ' ';
    }
    *p = '\0';
    set_text_cstr(text_nb2, line);
}

void GsmCellDetailView::refresh_live_fields(bool force) {
    char line[36];
    char* p = nullptr;

    if (force || live_sync_ != shown_sync_) {
        shown_sync_ = live_sync_;
        p = line;
        p = put_str(p, band_name(entry_.band));
        p = put_str(p, " CH:");
        p = put_uint(p, entry_.arfcn);
        p = put_str(p, " [");
        p = put_str(p, sync_label(live_sync_));
        *p++ = ']';
        *p = '\0';
        set_text_cstr(text_hdr, line);
    }

    if (force || live_bsic_ != shown_bsic_ || live_fn_ != shown_fn_) {
        shown_bsic_ = live_bsic_;
        shown_fn_ = live_fn_;
        p = line;
        p = put_str(p, "BSIC:");
        p = put_uint(p, live_bsic_);
        p = put_str(p, " N:");
        p = put_uint(p, (live_bsic_ >> 3) & 7u);
        p = put_str(p, " B:");
        p = put_uint(p, live_bsic_ & 7u);
        p = put_str(p, " FN:");
        p = put_uint(p, live_fn_);
        *p = '\0';
        set_text_cstr(text_bsic, line);
    }

    if (force || live_rssi_dbm_ != shown_rssi_dbm_ || live_snr_db_ != shown_snr_db_) {
        shown_rssi_dbm_ = live_rssi_dbm_;
        shown_snr_db_ = live_snr_db_;
        p = line;
        p = put_str(p, "RSSI:");
        p = put_int(p, live_rssi_dbm_);
        p = put_str(p, "dBm SNR:");
        p = put_int(p, live_snr_db_, 0u, true);
        p = put_str(p, "dB");
        *p = '\0';
        set_text_cstr(text_rf, line);
    }

    if (force || live_cfo_hz_ != shown_cfo_hz_) {
        shown_cfo_hz_ = live_cfo_hz_;
        const uint64_t dl = arfcn_to_dl_hz(entry_.band, entry_.arfcn);
        const uint32_t mhz_div = static_cast<uint32_t>(dl / 1000000ULL);
        const int32_t ppm_x10 = (mhz_div > 0u) ? (static_cast<int32_t>(live_cfo_hz_) * 10 / static_cast<int32_t>(mhz_div)) : 0;
        p = line;
        p = put_str(p, "CFO:");
        p = put_int(p, live_cfo_hz_, 0u, true);
        p = put_str(p, "Hz (");
        if (ppm_x10 < 0) {
            *p++ = '-';
            const uint32_t pm = static_cast<uint32_t>(-ppm_x10);
            p = put_uint(p, pm / 10u);
            *p++ = '.';
            p = put_uint(p, pm % 10u);
        } else {
            *p++ = '+';
            const uint32_t pm = static_cast<uint32_t>(ppm_x10);
            p = put_uint(p, pm / 10u);
            *p++ = '.';
            p = put_uint(p, pm % 10u);
        }
        p = put_str(p, "ppm)");
        *p = '\0';
        set_text_cstr(text_cfo, line);
    }
}

void GsmCellDetailView::rebuild_neighbor_options() {
    OptionsField::options_t opts{};
    if (entry_.neighbor_count == 0u) {
        opts.emplace_back("None", -1);
    } else {
        for (uint8_t i = 0u; i < entry_.neighbor_count; ++i) {
            char buf[8];
            char* p = put_uint(buf, entry_.neighbors[i]);
            *p = '\0';
            opts.emplace_back(std::string{buf}, static_cast<OptionsField::value_t>(entry_.neighbors[i]));
        }
    }
    field_nb.set_options(opts);
}

void GsmCellDetailView::focus() {
    button_back.focus();
}

GsmRxView::GsmRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_gsm_rx);

    add_children({
        &field_mode,
        &field_band,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &label_ch,
        &field_arfcn,
        &field_freq,
        &text_ul,
        &button_scan,
        &field_sort,
        &label_dwell,
        &field_dwell,
        &label_dwell_s,
        &button_log,
        &button_clear,
        &text_status,
        &status_bar,
        &recent_entries_view_,
        &detail_view_,
    });

    detail_view_.hidden(true);

    if (band_idx_ > 4u) band_idx_ = 0u;
    if (mode_idx_ > 1u) mode_idx_ = 0u;
    if (dwell_sec_ < 1u || dwell_sec_ > 9u) dwell_sec_ = 3u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_mode.set_selected_index(mode_idx_, false);
    field_band.set_selected_index(band_idx_, false);
    field_squelch.set_value(squelch_dbm_, false);
    field_dwell.set_value(dwell_sec_, false);
    field_sort.set_selected_index(sort_idx_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    field_freq.set_step(200000);

    receiver_model.set_sampling_rate(gsm::kBasebandFs);
    receiver_model.set_baseband_bandwidth(gsm::kBasebandBw);
    receiver_model.set_modulation(ReceiverModel::Mode::Capture);
    receiver_model.enable();

    field_mode.on_change = [this](size_t idx, OptionsField::value_t) {
        mode_idx_ = static_cast<uint8_t>(idx);
        scanning_ = (mode_idx_ == 0u);
        set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            reset_scan_cursor();
            tune_channel(scan_sub_band_, scan_arfcn_, false);
        }
        update_status_bar();
    };

    field_band.on_change = [this](size_t idx, OptionsField::value_t) {
        band_idx_ = static_cast<uint8_t>(idx);
        reset_scan_cursor();
        tune_channel(scan_sub_band_, scan_arfcn_, false);
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_dbm_ = static_cast<int8_t>(v);
        configure_baseband(false);
    };

    field_dwell.on_change = [this](int32_t v) {
        dwell_sec_ = static_cast<uint8_t>(v);
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    field_arfcn.on_change = [this](int32_t v) {
        if (syncing_fields_) return;
        const uint16_t ch = static_cast<uint16_t>(v);
        gsm::Band target_band = active_band_;
        if (!is_valid_arfcn(target_band, ch)) {
            if (is_valid_arfcn(gsm::Band::EGSM900, ch)) {
                target_band = gsm::Band::EGSM900;
            } else if (is_valid_arfcn(gsm::Band::GSM850, ch)) {
                target_band = gsm::Band::GSM850;
            } else if (is_valid_arfcn(gsm::Band::DCS1800, ch)) {
                target_band = gsm::Band::DCS1800;
            } else {
                return;
            }
        }
        scanning_ = false;
        mode_idx_ = 1u;
        field_mode.set_selected_index(1u, false);
        set_btn_cstr(button_scan, "Scan");
        tune_channel(target_band, ch, false);
    };

    field_freq.updated = [this](rf::Frequency f) {
        if (syncing_fields_) return;
        gsm::Band b = active_band_;
        uint16_t ch = active_arfcn_;
        if (dl_hz_to_arfcn(static_cast<uint64_t>(f), b, ch)) {
            scanning_ = false;
            mode_idx_ = 1u;
            field_mode.set_selected_index(1u, false);
            set_btn_cstr(button_scan, "Scan");
            tune_channel(b, ch, false);
        } else {
            configure_baseband(true);
            update_freq_and_ul_display();
        }
    };

    button_scan.on_select = [this](Button&) {
        scanning_ = !scanning_;
        mode_idx_ = scanning_ ? 0u : 1u;
        field_mode.set_selected_index(mode_idx_, false);
        set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            advance_scan_channel();
        }
        update_status_bar();
    };

    button_log.on_select = [this](Button&) {
        logging_enabled_ = !logging_enabled_;
        set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");
    };

    button_clear.on_select = [this](Button&) {
        recent_.clear();
        for (auto& n : neighbor_queue_) {
            n = NeighborTarget{};
        }
        recent_entries_view_.set_dirty();
    };

    recent_entries_view_.on_select = [this](const GsmCellEntry& entry) {
        on_show_detail(entry);
    };

    detail_view_.on_close = [this]() {
        on_show_list();
    };

    detail_view_.on_unlock = [this]() {
        on_show_list();
        scanning_ = true;
        mode_idx_ = 0u;
        field_mode.set_selected_index(0u, false);
        set_btn_cstr(button_scan, "Lock");
        advance_scan_channel();
    };

    detail_view_.on_tune_neighbor = [this](gsm::Band b, uint16_t ch) {
        on_show_list();
        scanning_ = false;
        mode_idx_ = 1u;
        field_mode.set_selected_index(1u, false);
        set_btn_cstr(button_scan, "Scan");
        tune_channel(b, ch, true);
    };

    detail_view_.on_log_entry = [this](const GsmCellEntry& entry) {
        log_cell_csv(entry);
    };

    reset_scan_cursor();
    scanning_ = (mode_idx_ == 0u);
    set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
    tune_channel(scan_sub_band_, scan_arfcn_, false);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

GsmRxView::~GsmRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void GsmRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(detail_rect);
}

void GsmRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void GsmRxView::focus() {
    field_mode.focus();
}

void GsmRxView::configure_baseband(bool reset_sync) {
    if (reset_sync) {
        ++tune_gen_;
    }
    const uint64_t dl = arfcn_to_dl_hz(active_band_, active_arfcn_);
    const uint32_t carrier_hz = (dl != 0ULL) ? static_cast<uint32_t>(dl) : static_cast<uint32_t>(receiver_model.target_frequency());
    send_gsm_config(carrier_hz, squelch_dbm_, tune_gen_, reset_sync);
}

void GsmRxView::tune_channel(gsm::Band band, uint16_t arfcn, bool from_neighbor) {
    active_band_ = concrete_band(band);
    active_arfcn_ = arfcn;
    current_from_neighbor_ = from_neighbor;
    current_got_si34_ = false;
    current_got_si2_ = false;
    scan_ticks_ = 0u;
    last_sync_ = gsm::SyncState::Searching;

    const uint64_t dl = arfcn_to_dl_hz(active_band_, active_arfcn_);
    if (dl != 0ULL) {
        syncing_fields_ = true;
        field_arfcn.set_value(active_arfcn_, false);
        field_freq.set_value(static_cast<rf::Frequency>(dl));
        syncing_fields_ = false;
        receiver_model.set_target_frequency(static_cast<rf::Frequency>(dl));
    }

    configure_baseband(true);
    update_freq_and_ul_display();
    update_status_bar();
}

void GsmRxView::update_freq_and_ul_display() {
    const uint64_t ul = arfcn_to_ul_hz(active_band_, active_arfcn_);
    char buf[16];
    char* p = buf;
    if (ul != 0ULL) {
        p = put_str(p, "UL:");
        p = put_mhz_1(p, ul);
        *p++ = ' ';
        p = put_str(p, band_short_name(active_band_));
    } else {
        p = put_str(p, "Out of Band");
    }
    *p = '\0';
    set_text_cstr(text_ul, buf);
}

void GsmRxView::update_status_bar() {
    if (locked_detail_) {
        return;
    }
    char buf[28];
    char* p = buf;
    if (scanning_) {
        p = put_str(p, current_from_neighbor_ ? "NB " : "SC ");
    } else {
        p = put_str(p, "LK ");
    }
    p = put_str(p, sync_label(last_sync_));
    *p++ = ' ';
    if (last_sync_ >= gsm::SyncState::SchLock) {
        p = put_str(p, "B:");
        p = put_uint(p, last_bsic_, 2u, '0');
        *p++ = ' ';
        p = put_int(p, last_cfo_hz_, 0u, true);
        p = put_str(p, "Hz");
    } else {
        p = put_int(p, last_rssi_dbm_);
        p = put_str(p, "dBm CH:");
        p = put_uint(p, active_arfcn_);
    }
    *p = '\0';
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }
}

void GsmRxView::reset_scan_cursor() {
    const gsm::Band sel = static_cast<gsm::Band>(band_idx_);
    scan_sub_band_ = concrete_band(sel);
    scan_arfcn_ = first_arfcn_for_band(scan_sub_band_);
}

void GsmRxView::step_band_arfcn(gsm::Band& band, uint16_t& arfcn) {
    const gsm::Band sel = static_cast<gsm::Band>(band_idx_);
    switch (band) {
        case gsm::Band::EGSM900:
            if (arfcn < 124u) {
                ++arfcn;
                return;
            }
            if (arfcn == 124u) {
                arfcn = 975u;
                return;
            }
            if (arfcn < 1023u) {
                ++arfcn;
                return;
            }
            if (sel == gsm::Band::ALL) {
                band = gsm::Band::DCS1800;
                arfcn = 512u;
            } else {
                arfcn = 0u;
            }
            return;
        case gsm::Band::DCS1800:
            if (arfcn < 885u) {
                ++arfcn;
                return;
            }
            if (sel == gsm::Band::ALL) {
                band = gsm::Band::GSM850;
                arfcn = 128u;
            } else {
                arfcn = 512u;
            }
            return;
        case gsm::Band::GSM850:
            if (arfcn < 251u) {
                ++arfcn;
                return;
            }
            if (sel == gsm::Band::ALL) {
                band = gsm::Band::PCS1900;
                arfcn = 512u;
            } else {
                arfcn = 128u;
            }
            return;
        case gsm::Band::PCS1900:
            if (arfcn < 810u) {
                ++arfcn;
                return;
            }
            if (sel == gsm::Band::ALL) {
                band = gsm::Band::EGSM900;
                arfcn = 0u;
            } else {
                arfcn = 512u;
            }
            return;
        default:
            band = gsm::Band::EGSM900;
            arfcn = 0u;
            return;
    }
}

void GsmRxView::enqueue_neighbor(gsm::Band band, uint16_t arfcn) {
    if (!is_valid_arfcn(band, arfcn)) {
        return;
    }
    const gsm::Band sel = static_cast<gsm::Band>(band_idx_);
    if (sel != gsm::Band::ALL && sel != band) {
        return;
    }
    for (const auto& n : neighbor_queue_) {
        if (n.queued && n.band == band && n.arfcn == arfcn) {
            return;
        }
    }
    for (auto& n : neighbor_queue_) {
        if (!n.queued) {
            n.band = band;
            n.arfcn = arfcn;
            n.queued = true;
            n.visited = false;
            return;
        }
    }
}

bool GsmRxView::pop_next_neighbor(gsm::Band& out_band, uint16_t& out_arfcn) {
    for (auto& n : neighbor_queue_) {
        if (n.queued && !n.visited) {
            n.visited = true;
            out_band = n.band;
            out_arfcn = n.arfcn;
            return true;
        }
    }
    return false;
}

void GsmRxView::advance_scan_channel() {
    gsm::Band nb_band = scan_sub_band_;
    uint16_t nb_arfcn = 0u;
    if (pop_next_neighbor(nb_band, nb_arfcn)) {
        tune_channel(nb_band, nb_arfcn, true);
        return;
    }
    step_band_arfcn(scan_sub_band_, scan_arfcn_);
    tune_channel(scan_sub_band_, scan_arfcn_, false);
}

void GsmRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(recent_, [](const GsmCellEntry& e) { return e.info.rssi_dbm; }, false);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(recent_, [](const GsmCellEntry& e) { return e.arfcn; }, true);
    } else {
        sortEntriesBy(recent_, [](const GsmCellEntry& e) { return e.age_sec; }, true);
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void GsmRxView::log_cell_csv(const GsmCellEntry& entry) {
    ensure_directory(logs_dir);
    const auto path = logs_dir / u"GSM_SCAN.CSV";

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
        static constexpr char kHeader[] = "timestamp,band,arfcn,freq_mhz,mcc,mnc,lac,cid,bsic,rssi_dbm\r\n";
        f.write(kHeader, sizeof(kHeader) - 1u);
    }

    const auto dt = rtc_time::now();
    const uint64_t dl = arfcn_to_dl_hz(entry.band, entry.arfcn);
    char row[112];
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
    p = put_str(p, band_name(entry.band));
    *p++ = ',';
    p = put_uint(p, entry.arfcn);
    *p++ = ',';
    p = put_mhz_1(p, dl);
    *p++ = ',';
    p = put_uint(p, entry.info.mcc);
    *p++ = ',';
    p = put_uint(p, entry.info.mnc);
    *p++ = ',';
    p = put_uint(p, entry.info.lac);
    *p++ = ',';
    p = put_uint(p, entry.info.cid);
    *p++ = ',';
    p = put_uint(p, entry.info.bsic);
    *p++ = ',';
    p = put_int(p, entry.info.rssi_dbm);
    *p++ = '\r';
    *p++ = '\n';

    f.write(row, static_cast<size_t>(p - row));
}

void GsmRxView::on_cell_message(const gsm::CellInfo& info) {
    const auto key = GsmCellEntry::make_key(active_band_, active_arfcn_);
    auto it = find(recent_, key);
    if (it == recent_.end()) {
        recent_.emplace_front(key);
        truncate_entries(recent_, kMaxCells);
        it = recent_.begin();
    }

    GsmCellEntry& entry = *it;
    const bool had_si3 = (entry.info.flags & gsm::CellInfo::kFlagValidSi3) != 0u;

    entry.band = active_band_;
    entry.arfcn = active_arfcn_;
    entry.age_sec = 0u;
    ++entry.hits;
    if (current_from_neighbor_) {
        entry.from_neighbor = true;
    }

    entry.info.bsic = info.bsic;
    entry.info.frame_number = info.frame_number;
    entry.info.cfo_hz = info.cfo_hz;
    entry.info.rssi_dbm = info.rssi_dbm;
    entry.info.snr_db = info.snr_db;
    entry.info.flags |= info.flags;
    entry.info.si_mask |= info.si_mask;

    if (info.flags & (gsm::CellInfo::kFlagValidSi3 | gsm::CellInfo::kFlagValidSi4)) {
        entry.info.mcc = info.mcc;
        entry.info.mnc = info.mnc;
        entry.info.lac = info.lac;
        entry.info.rxlev_access_min = info.rxlev_access_min;
        entry.info.ms_txpwr_max_cch = info.ms_txpwr_max_cch;
        current_got_si34_ = true;
    }
    if (info.flags & gsm::CellInfo::kFlagValidSi3) {
        entry.info.cid = info.cid;
        entry.info.ccch_conf = info.ccch_conf;
        entry.info.bs_ag_blks_res = info.bs_ag_blks_res;
        entry.info.bs_pa_mfrms = info.bs_pa_mfrms;
        entry.info.t3212 = info.t3212;
    }

    if (logging_enabled_ && !had_si3 && (entry.info.flags & gsm::CellInfo::kFlagValidSi3)) {
        log_cell_csv(entry);
    }

    sort_entries();

    if (locked_detail_ && detail_view_.entry().key() == key) {
        detail_view_.set_entry(entry, false);
    }
}

void GsmRxView::on_neighbor_message(const gsm::NeighborList& neighbors) {
    current_got_si2_ = true;
    const auto key = GsmCellEntry::make_key(active_band_, active_arfcn_);
    auto it = find(recent_, key);
    if (it != recent_.end()) {
        for (uint8_t i = 0u; i < neighbors.count; ++i) {
            const uint16_t nb = neighbors.arfcns[i];
            bool exists = false;
            for (uint8_t j = 0u; j < it->neighbor_count; ++j) {
                if (it->neighbors[j] == nb) {
                    exists = true;
                    break;
                }
            }
            if (!exists && it->neighbor_count < gsm::kMaxNeighbors) {
                it->neighbors[it->neighbor_count++] = nb;
            }
            enqueue_neighbor(active_band_, nb);
        }
        if (locked_detail_ && detail_view_.entry().key() == key) {
            detail_view_.set_entry(*it, false);
        }
    }
}

void GsmRxView::on_telemetry_message(const GsmTelemetryMessage& msg) {
    last_sync_ = msg.sync_state;
    last_rssi_dbm_ = msg.rssi_dbm;
    last_snr_db_ = msg.snr_db;
    last_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= gsm::SyncState::SchLock) {
        last_bsic_ = msg.bsic;
        last_fn_ = msg.frame_number;
    }

    if (locked_detail_) {
        detail_view_.update_telemetry(msg);
        return;
    }

    status_bar.set_rssi(msg.rssi_dbm);
    update_status_bar();

    if (!scanning_) {
        return;
    }

    ++scan_ticks_;
    const uint16_t max_ticks = static_cast<uint16_t>(dwell_sec_) * 25u;

    if (scan_ticks_ == 3u && !msg.signal_present) {
        advance_scan_channel();
        return;
    }

    if (scan_ticks_ >= 14u && msg.sync_state == gsm::SyncState::Searching) {
        advance_scan_channel();
        return;
    }

    if (current_got_si34_ && (current_got_si2_ || scan_ticks_ >= 30u)) {
        advance_scan_channel();
        return;
    }

    if (scan_ticks_ >= max_ticks) {
        advance_scan_channel();
    }
}

void GsmRxView::on_tick_second() {
    for (auto& e : recent_) {
        if (e.age_sec < 60000u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void GsmRxView::on_show_list() {
    locked_detail_ = false;
    detail_view_.hidden(true);

    Widget* const widgets[] = {
        &label_ch, &field_arfcn, &field_freq, &text_ul, &button_scan,
        &field_sort, &label_dwell, &field_dwell, &label_dwell_s,
        &button_log, &button_clear, &text_status, &status_bar, &recent_entries_view_};
    for (auto* w : widgets) {
        w->hidden(false);
    }
    last_status_buf_[0] = '\0';
    update_status_bar();
    set_dirty();
    recent_entries_view_.set_dirty();
    recent_entries_view_.focus();
}

void GsmRxView::on_show_detail(const GsmCellEntry& entry) {
    locked_detail_ = true;
    scanning_ = false;
    mode_idx_ = 1u;
    field_mode.set_selected_index(1u, false);
    set_btn_cstr(button_scan, "Scan");

    Widget* const widgets[] = {
        &label_ch, &field_arfcn, &field_freq, &text_ul, &button_scan,
        &field_sort, &label_dwell, &field_dwell, &label_dwell_s,
        &button_log, &button_clear, &text_status, &status_bar, &recent_entries_view_};
    for (auto* w : widgets) {
        w->hidden(true);
    }

    detail_view_.set_entry(entry, true);
    detail_view_.hidden(false);
    tune_channel(entry.band, entry.arfcn, entry.from_neighbor);
    detail_view_.set_dirty();
    detail_view_.focus();
}

}  // namespace ui::external_app::gsm_rx
