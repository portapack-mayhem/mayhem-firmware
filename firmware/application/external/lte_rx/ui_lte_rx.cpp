#include "ui_lte_rx.hpp"

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::lte_rx {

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

char* put_mhz_1(char* p, uint64_t hz) {
    const uint32_t mhz = static_cast<uint32_t>(hz / 1000000ULL);
    const uint32_t tenth = static_cast<uint32_t>((hz % 1000000ULL) / 100000ULL);
    p = put_uint(p, mhz);
    *p++ = '.';
    *p++ = static_cast<char>('0' + tenth);
    return p;
}

void send_lte_config(uint32_t carrier_hz, int8_t squelch_dbm, uint16_t tune_gen, bool reset_sync) {
    const LteRxConfigureMessage message{carrier_hz, squelch_dbm, tune_gen, reset_sync};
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
        chDbgPanic("LTE Msg Timeout");
    }
}

lte::Band concrete_band(lte::Band b) {
    return (b == lte::Band::ALL) ? lte::Band::B1 : b;
}

const char* sync_label(lte::SyncState s) {
    if (s == lte::SyncState::PssLock) return "PSS ";
    if (s == lte::SyncState::SssLock) return "SSS ";
    if (s == lte::SyncState::MibLock) return "MIB ";
    return "SRCH";
}

uint32_t step_value_for_idx(uint8_t idx) {
    if (idx == 1u) return 2u;
    if (idx == 2u) return 5u;
    if (idx == 3u) return 10u;
    return 1u;
}

struct BandSpec {
    uint8_t number;
    bool is_tdd;
    uint32_t dl_low_100k;
    uint32_t ul_low_100k;
    uint32_t earfcn_min;
    uint32_t earfcn_max;
};

static constexpr size_t kBandCount = 14u;

static constexpr BandSpec kBands[kBandCount] = {
    {1u, false, 21100u, 19200u, 0u, 599u},
    {3u, false, 18050u, 17100u, 1200u, 1949u},
    {7u, false, 26200u, 25000u, 2750u, 3449u},
    {8u, false, 9250u, 8800u, 3450u, 3799u},
    {20u, false, 7910u, 8320u, 6150u, 6449u},
    {28u, false, 7580u, 7030u, 9210u, 9659u},
    {2u, false, 19300u, 18500u, 600u, 1199u},
    {4u, false, 21100u, 17100u, 1950u, 2399u},
    {5u, false, 8690u, 8240u, 2400u, 2649u},
    {12u, false, 7290u, 6990u, 5010u, 5179u},
    {13u, false, 7460u, 7770u, 5180u, 5279u},
    {38u, true, 25700u, 25700u, 37750u, 38249u},
    {40u, true, 23000u, 23000u, 38650u, 39649u},
    {41u, true, 24960u, 24960u, 39650u, 41589u},
};

const BandSpec* find_band_by_enum(lte::Band b) {
    const size_t idx = static_cast<size_t>(b);
    return (idx < kBandCount) ? &kBands[idx] : nullptr;
}

const BandSpec* find_band_by_earfcn(uint32_t earfcn, lte::Band& out_band) {
    for (size_t i = 0u; i < kBandCount; ++i) {
        if (earfcn >= kBands[i].earfcn_min && earfcn <= kBands[i].earfcn_max) {
            out_band = static_cast<lte::Band>(i);
            return &kBands[i];
        }
    }
    return nullptr;
}

uint64_t earfcn_to_dl_hz(uint32_t earfcn) {
    lte::Band b = lte::Band::B1;
    const auto* spec = find_band_by_earfcn(earfcn, b);
    if (!spec) {
        return 0ULL;
    }
    return static_cast<uint64_t>(spec->dl_low_100k + (earfcn - spec->earfcn_min)) * 100000ULL;
}

uint64_t earfcn_to_ul_hz(uint32_t earfcn) {
    lte::Band b = lte::Band::B1;
    const auto* spec = find_band_by_earfcn(earfcn, b);
    if (!spec) {
        return 0ULL;
    }
    return static_cast<uint64_t>(spec->ul_low_100k + (earfcn - spec->earfcn_min)) * 100000ULL;
}

bool dl_hz_to_earfcn(uint64_t freq_hz, lte::Band& out_band, uint32_t& out_earfcn) {
    const uint32_t f100k = static_cast<uint32_t>((freq_hz + 50000ULL) / 100000ULL);
    for (size_t i = 0u; i < kBandCount; ++i) {
        const uint32_t span = kBands[i].earfcn_max - kBands[i].earfcn_min;
        if (f100k >= kBands[i].dl_low_100k && f100k <= kBands[i].dl_low_100k + span) {
            out_band = static_cast<lte::Band>(i);
            out_earfcn = kBands[i].earfcn_min + (f100k - kBands[i].dl_low_100k);
            return true;
        }
    }
    return false;
}

const char* band_name(lte::Band b) {
    if (b == lte::Band::B1) return "B1";
    if (b == lte::Band::B3) return "B3";
    if (b == lte::Band::B7) return "B7";
    if (b == lte::Band::B8) return "B8";
    if (b == lte::Band::B20) return "B20";
    if (b == lte::Band::B28) return "B28";
    if (b == lte::Band::B2) return "B2";
    if (b == lte::Band::B4) return "B4";
    if (b == lte::Band::B5) return "B5";
    if (b == lte::Band::B12) return "B12";
    if (b == lte::Band::B13) return "B13";
    if (b == lte::Band::B38) return "B38";
    if (b == lte::Band::B40) return "B40";
    if (b == lte::Band::B41) return "B41";
    if (b == lte::Band::ALL) return "ALL";
    return "?";
}

const char* bw_short_str(uint8_t bw_idx) {
    if (bw_idx == 0u) return "1.4";
    if (bw_idx == 1u) return " 3M";
    if (bw_idx == 2u) return " 5M";
    if (bw_idx == 3u) return "10M";
    if (bw_idx == 4u) return "15M";
    if (bw_idx == 5u) return "20M";
    return "---";
}

const char* bw_long_str(uint8_t bw_idx) {
    if (bw_idx == 0u) return "1.4MHz (6RB)";
    if (bw_idx == 1u) return "3MHz (15RB)";
    if (bw_idx == 2u) return "5MHz (25RB)";
    if (bw_idx == 3u) return "10MHz (50RB)";
    if (bw_idx == 4u) return "15MHz (75RB)";
    if (bw_idx == 5u) return "20MHz (100RB)";
    return "Unknown";
}

uint8_t bw_mhz_x10(uint8_t bw_idx) {
    if (bw_idx == 0u) return 14u;
    if (bw_idx == 1u) return 30u;
    if (bw_idx == 2u) return 50u;
    if (bw_idx == 3u) return 100u;
    if (bw_idx == 4u) return 150u;
    if (bw_idx == 5u) return 200u;
    return 0u;
}

const char* phich_ng_str(uint8_t ng) {
    if (ng == 0u) return "1/6";
    if (ng == 1u) return "1/2";
    if (ng == 2u) return "1";
    if (ng == 3u) return "2";
    return "?";
}

}  // namespace

}  // namespace ui::external_app::lte_rx

namespace ui {

template <>
void RecentEntriesTable<external_app::lte_rx::LteCellEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace external_app::lte_rx;
    char buf[40];
    char* p = buf;

    p = put_uint(p, entry.earfcn, 5u);
    *p++ = ' ';
    p = put_uint(p, entry.info.pci, 3u);
    *p++ = ' ';

    if (entry.info.flags & lte::CellInfo::kFlagValidMib) {
        p = put_str(p, bw_short_str(entry.info.bw_idx));
        *p++ = ' ';
        p = put_uint(p, entry.info.tx_antennas);
        *p++ = 'T';
    } else {
        p = put_str(p, "--- --");
    }
    *p++ = ' ';

    const int16_t lvl = (entry.info.rsrp_dbm > -140) ? entry.info.rsrp_dbm : entry.info.rssi_dbm;
    p = put_int(p, lvl, 4u);
    *p++ = ' ';

    if (entry.info.rsrp_dbm > -140) {
        p = put_int(p, entry.info.rsrq_db, 3u);
    } else {
        p = put_str(p, "---");
    }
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
    while (p < buf + 30) {
        *p++ = ' ';
    }
    *p = '\0';

    Color fg = style.foreground;
    if (!has_focus() || style.background.v == Theme::getInstance()->bg_darkest->background.v) {
        if (entry.age_sec <= 15u) {
            fg = (entry.info.flags & lte::CellInfo::kFlagValidMib)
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

namespace ui::external_app::lte_rx {

void LteSignalBar::set_rssi(int8_t dbm) {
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

void LteSignalBar::reset_peak() {
    peak_dbm_ = -120;
    peak_hold_ = 0u;
    set_dirty();
}

void LteSignalBar::paint(Painter& painter) {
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

LteCellDetailView::LteCellDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_freq,
        &text_pci,
        &text_mode,
        &text_bw,
        &text_phich,
        &text_sfn,
        &text_rsrp,
        &text_rsrq,
        &text_cfo,
        &signal_bar,
        &text_hits,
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

void LteCellDetailView::set_entry(const LteCellEntry& entry, bool reset_live) {
    entry_ = entry;
    if (reset_live) {
        live_sync_ = lte::SyncState::Searching;
        live_sfn_ = entry.info.sfn;
        live_cfo_hz_ = entry.info.cfo_hz;
        live_rssi_dbm_ = entry.info.rssi_dbm;
        live_rsrp_dbm_ = entry.info.rsrp_dbm;
        live_rsrq_db_ = entry.info.rsrq_db;
        live_snr_db_ = entry.info.snr_db;
        telem_div_ = 0u;
        signal_bar.reset_peak();
        signal_bar.set_rssi(live_rssi_dbm_);
    } else {
        live_sfn_ = entry.info.sfn;
        live_cfo_hz_ = entry.info.cfo_hz;
        live_rssi_dbm_ = entry.info.rssi_dbm;
        live_rsrp_dbm_ = entry.info.rsrp_dbm;
        live_rsrq_db_ = entry.info.rsrq_db;
        live_snr_db_ = entry.info.snr_db;
    }

    refresh_cell_fields();
    refresh_live_fields(reset_live);
}

void LteCellDetailView::update_telemetry(const LteTelemetryMessage& msg) {
    live_sync_ = msg.sync_state;
    live_rssi_dbm_ = msg.rssi_dbm;
    live_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= lte::SyncState::SssLock) {
        live_rsrp_dbm_ = msg.rsrp_dbm;
        live_rsrq_db_ = msg.rsrq_db;
        live_snr_db_ = msg.snr_db;
    }
    if (msg.sync_state == lte::SyncState::MibLock) {
        live_sfn_ = msg.sfn;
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

void LteCellDetailView::refresh_cell_fields() {
    char line[36];
    char* p = nullptr;

    const uint64_t dl = earfcn_to_dl_hz(entry_.earfcn);
    const uint64_t ul = earfcn_to_ul_hz(entry_.earfcn);
    p = line;
    p = put_str(p, "DL:");
    p = put_mhz_1(p, dl);
    if (dl == ul) {
        p = put_str(p, " MHz (TDD)");
    } else {
        p = put_str(p, " UL:");
        p = put_mhz_1(p, ul);
        p = put_str(p, "MHz");
    }
    *p = '\0';
    text_freq.set(line);

    p = line;
    p = put_str(p, "PCI:");
    p = put_uint(p, entry_.info.pci);
    p = put_str(p, " (G:");
    p = put_uint(p, entry_.info.nid1);
    p = put_str(p, " S:");
    p = put_uint(p, entry_.info.nid2);
    *p++ = ')';
    *p = '\0';
    text_pci.set(line);

    p = line;
    p = put_str(p, "Duplex:");
    p = put_str(p, (entry_.info.flags & lte::CellInfo::kFlagTdd) ? "TDD " : "FDD ");
    p = put_str(p, "CP:");
    p = put_str(p, (entry_.info.flags & lte::CellInfo::kFlagExtCp) ? "Extended" : "Normal");
    *p = '\0';
    text_mode.set(line);

    const bool has_mib = (entry_.info.flags & lte::CellInfo::kFlagValidMib) != 0u;
    p = line;
    p = put_str(p, "BW:");
    if (has_mib) {
        p = put_str(p, bw_long_str(entry_.info.bw_idx));
        p = put_str(p, " ");
        p = put_uint(p, entry_.info.tx_antennas);
        *p++ = 'T';
    } else {
        p = put_str(p, "Waiting MIB...");
    }
    *p = '\0';
    text_bw.set(line);

    p = line;
    p = put_str(p, "PHICH:");
    if (has_mib) {
        p = put_str(p, entry_.info.phich_dur ? "Ext " : "Norm ");
        p = put_str(p, "Ng:");
        p = put_str(p, phich_ng_str(entry_.info.phich_ng));
    } else {
        p = put_str(p, "---  Ng:---");
    }
    *p = '\0';
    text_phich.set(line);

    p = line;
    p = put_str(p, "Hits:");
    p = put_uint(p, entry_.hits);
    p = put_str(p, has_mib ? "  MIB:OK" : "  MIB:--");
    *p = '\0';
    text_hits.set(line);
}

void LteCellDetailView::refresh_live_fields(bool force) {
    char line[36];
    char* p = nullptr;

    if (force || live_sync_ != shown_sync_) {
        shown_sync_ = live_sync_;
        p = line;
        p = put_str(p, band_name(entry_.band));
        p = put_str(p, " E:");
        p = put_uint(p, entry_.earfcn);
        p = put_str(p, " [");
        p = put_str(p, sync_label(live_sync_));
        *p++ = ']';
        *p = '\0';
        text_hdr.set(line);
    }

    if (force || live_sfn_ != shown_sfn_) {
        shown_sfn_ = live_sfn_;
        p = line;
        p = put_str(p, "SFN:");
        if (entry_.info.flags & lte::CellInfo::kFlagValidMib) {
            p = put_uint(p, live_sfn_, 4u, '0');
        } else {
            p = put_str(p, "----");
        }
        *p = '\0';
        text_sfn.set(line);
    }

    if (force || live_rsrp_dbm_ != shown_rsrp_dbm_ || live_rssi_dbm_ != shown_rssi_dbm_) {
        shown_rsrp_dbm_ = live_rsrp_dbm_;
        shown_rssi_dbm_ = live_rssi_dbm_;
        p = line;
        p = put_str(p, "RSRP:");
        p = put_int(p, live_rsrp_dbm_);
        p = put_str(p, " RSSI:");
        p = put_int(p, live_rssi_dbm_);
        p = put_str(p, "dBm");
        *p = '\0';
        text_rsrp.set(line);
    }

    if (force || live_rsrq_db_ != shown_rsrq_db_ || live_snr_db_ != shown_snr_db_) {
        shown_rsrq_db_ = live_rsrq_db_;
        shown_snr_db_ = live_snr_db_;
        p = line;
        p = put_str(p, "RSRQ:");
        p = put_int(p, live_rsrq_db_);
        p = put_str(p, "dB SNR:");
        p = put_int(p, live_snr_db_, 0u, true);
        p = put_str(p, "dB");
        *p = '\0';
        text_rsrq.set(line);
    }

    if (force || live_cfo_hz_ != shown_cfo_hz_) {
        shown_cfo_hz_ = live_cfo_hz_;
        const uint64_t dl = earfcn_to_dl_hz(entry_.earfcn);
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
        text_cfo.set(line);
    }
}

void LteCellDetailView::focus() {
    button_back.focus();
}

LteRxView::LteRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_lte_rx);

    add_children({
        &field_mode,
        &field_band,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &label_ch,
        &field_earfcn,
        &field_freq,
        &text_ul,
        &button_scan,
        &field_sort,
        &field_step,
        &button_log,
        &button_clear,
        &text_status,
        &status_bar,
        &recent_entries_view_,
        &detail_view_,
    });

    detail_view_.hidden(true);

    if (band_idx_ > static_cast<uint8_t>(lte::Band::ALL)) band_idx_ = 4u;
    if (mode_idx_ > 1u) mode_idx_ = 0u;
    if (step_idx_ > 3u) step_idx_ = 1u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_mode.set_selected_index(mode_idx_, false);
    field_band.set_selected_index(band_idx_, false);
    field_squelch.set_value(squelch_dbm_, false);
    field_step.set_selected_index(step_idx_, false);
    field_sort.set_selected_index(sort_idx_, false);
    button_log.set_text(logging_enabled_ ? "Log:Y" : "Log:N");

    field_freq.set_step(100000);

    receiver_model.set_sampling_rate(lte::kBasebandFs);
    receiver_model.set_baseband_bandwidth(lte::kBasebandBw);
    receiver_model.set_modulation(ReceiverModel::Mode::SpectrumAnalysis);
    receiver_model.enable();

    field_mode.on_change = [this](size_t idx, OptionsField::value_t) {
        mode_idx_ = static_cast<uint8_t>(idx);
        scanning_ = (mode_idx_ == 0u);
        button_scan.set_text(scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            reset_scan_cursor();
            tune_channel(scan_sub_band_, scan_earfcn_);
        }
        update_status_bar();
    };

    field_band.on_change = [this](size_t idx, OptionsField::value_t) {
        band_idx_ = static_cast<uint8_t>(idx);
        reset_scan_cursor();
        tune_channel(scan_sub_band_, scan_earfcn_);
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_dbm_ = static_cast<int8_t>(v);
        configure_baseband(false);
    };

    field_step.on_change = [this](size_t idx, OptionsField::value_t) {
        step_idx_ = static_cast<uint8_t>(idx);
        field_earfcn.set_step(static_cast<int32_t>(step_value_for_idx(step_idx_)));
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    field_earfcn.on_change = [this](int32_t v) {
        if (syncing_fields_) return;
        const uint32_t ch = static_cast<uint32_t>(v);
        lte::Band b = active_band_;
        if (!find_band_by_earfcn(ch, b)) {
            return;
        }
        scanning_ = false;
        mode_idx_ = 1u;
        field_mode.set_selected_index(1u, false);
        button_scan.set_text("Scan");
        tune_channel(b, ch);
    };

    field_freq.updated = [this](rf::Frequency f) {
        if (syncing_fields_) return;
        lte::Band b = active_band_;
        uint32_t ch = active_earfcn_;
        if (dl_hz_to_earfcn(static_cast<uint64_t>(f), b, ch)) {
            scanning_ = false;
            mode_idx_ = 1u;
            field_mode.set_selected_index(1u, false);
            button_scan.set_text("Scan");
            tune_channel(b, ch);
        } else {
            configure_baseband(true);
            update_freq_and_ul_display();
        }
    };

    button_scan.on_select = [this](Button&) {
        scanning_ = !scanning_;
        mode_idx_ = scanning_ ? 0u : 1u;
        field_mode.set_selected_index(mode_idx_, false);
        button_scan.set_text(scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            advance_scan_channel();
        }
        update_status_bar();
    };

    button_log.on_select = [this](Button&) {
        logging_enabled_ = !logging_enabled_;
        button_log.set_text(logging_enabled_ ? "Log:Y" : "Log:N");
    };

    button_clear.on_select = [this](Button&) {
        recent_.clear();
        recent_entries_view_.set_dirty();
    };

    recent_entries_view_.on_select = [this](const LteCellEntry& entry) {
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
        button_scan.set_text("Lock");
        advance_scan_channel();
    };

    detail_view_.on_log_entry = [this](const LteCellEntry& entry) {
        log_cell_csv(entry);
    };

    field_earfcn.set_step(static_cast<int32_t>(step_value_for_idx(step_idx_)));
    reset_scan_cursor();
    scanning_ = (mode_idx_ == 0u);
    button_scan.set_text(scanning_ ? "Lock" : "Scan");
    tune_channel(scan_sub_band_, scan_earfcn_);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

LteRxView::~LteRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void LteRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(detail_rect);
}

void LteRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void LteRxView::focus() {
    field_mode.focus();
}

void LteRxView::configure_baseband(bool reset_sync) {
    if (reset_sync) {
        ++tune_gen_;
    }
    const uint64_t dl = earfcn_to_dl_hz(active_earfcn_);
    const uint32_t carrier_hz = (dl != 0ULL) ? static_cast<uint32_t>(dl) : static_cast<uint32_t>(receiver_model.target_frequency());
    send_lte_config(carrier_hz, squelch_dbm_, tune_gen_, reset_sync);
}

void LteRxView::tune_channel(lte::Band band, uint32_t earfcn) {
    active_band_ = concrete_band(band);
    active_earfcn_ = earfcn;
    current_got_mib_ = false;
    scan_ticks_ = 0u;
    last_sync_ = lte::SyncState::Searching;

    const uint64_t dl = earfcn_to_dl_hz(active_earfcn_);
    if (dl != 0ULL) {
        syncing_fields_ = true;
        field_earfcn.set_value(static_cast<int32_t>(active_earfcn_), false);
        field_freq.set_value(static_cast<rf::Frequency>(dl));
        syncing_fields_ = false;
        receiver_model.set_target_frequency(static_cast<rf::Frequency>(dl));
    }

    configure_baseband(true);
    update_freq_and_ul_display();
    update_status_bar();
}

void LteRxView::update_freq_and_ul_display() {
    const uint64_t dl = earfcn_to_dl_hz(active_earfcn_);
    const uint64_t ul = earfcn_to_ul_hz(active_earfcn_);
    char buf[16];
    char* p = buf;
    if (dl != 0ULL) {
        if (dl == ul) {
            p = put_str(p, "TDD ");
            p = put_str(p, band_name(active_band_));
        } else {
            p = put_str(p, "UL:");
            p = put_mhz_1(p, ul);
            *p++ = ' ';
            p = put_str(p, band_name(active_band_));
        }
    } else {
        p = put_str(p, "Out of Band");
    }
    *p = '\0';
    text_ul.set(buf);
}

void LteRxView::update_status_bar() {
    if (locked_detail_) {
        return;
    }
    char buf[28];
    char* p = buf;
    p = put_str(p, scanning_ ? "SC " : "LK ");
    p = put_str(p, sync_label(last_sync_));
    *p++ = ' ';
    if (last_sync_ >= lte::SyncState::SssLock) {
        p = put_str(p, "P:");
        p = put_uint(p, last_pci_, 3u);
        *p++ = ' ';
        p = put_int(p, last_cfo_hz_, 0u, true);
        p = put_str(p, "Hz");
    } else {
        p = put_int(p, last_rssi_dbm_);
        p = put_str(p, "dBm ");
        p = put_str(p, band_name(active_band_));
    }
    *p = '\0';
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        text_status.set(buf);
    }
}

void LteRxView::reset_scan_cursor() {
    const lte::Band sel = static_cast<lte::Band>(band_idx_);
    scan_sub_band_ = concrete_band(sel);
    const auto* spec = find_band_by_enum(scan_sub_band_);
    scan_earfcn_ = spec ? spec->earfcn_min : 0u;
}

void LteRxView::advance_scan_channel() {
    const lte::Band sel = static_cast<lte::Band>(band_idx_);
    const uint32_t step = step_value_for_idx(step_idx_);
    const auto* spec = find_band_by_enum(scan_sub_band_);
    if (!spec) {
        reset_scan_cursor();
        tune_channel(scan_sub_band_, scan_earfcn_);
        return;
    }

    if (scan_earfcn_ + step <= spec->earfcn_max) {
        scan_earfcn_ += step;
    } else if (sel == lte::Band::ALL) {
        const size_t next_b = (static_cast<size_t>(scan_sub_band_) + 1u) % kBandCount;
        scan_sub_band_ = static_cast<lte::Band>(next_b);
        scan_earfcn_ = kBands[next_b].earfcn_min;
    } else {
        scan_earfcn_ = spec->earfcn_min;
    }

    tune_channel(scan_sub_band_, scan_earfcn_);
}

void LteRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(recent_, [](const LteCellEntry& e) { return (e.info.rsrp_dbm > -140) ? e.info.rsrp_dbm : e.info.rssi_dbm; }, false);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(recent_, [](const LteCellEntry& e) { return e.earfcn; }, true);
    } else {
        sortEntriesBy(recent_, [](const LteCellEntry& e) { return e.age_sec; }, true);
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void LteRxView::log_cell_csv(const LteCellEntry& entry) {
    ensure_directory(logs_dir);
    const auto path = logs_dir / u"LTE_SCAN.CSV";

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
        static constexpr char kHeader[] = "timestamp,band,earfcn,freq_mhz,pci,duplex,cp,bw_mhz,tx_ant,sfn,rsrp_dbm,rsrq_db,snr_db\r\n";
        f.write(kHeader, sizeof(kHeader) - 1u);
    }

    const auto dt = rtc_time::now();
    const uint64_t dl = earfcn_to_dl_hz(entry.earfcn);
    const uint8_t bw10 = bw_mhz_x10(entry.info.bw_idx);
    char row[128];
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
    p = put_uint(p, entry.earfcn);
    *p++ = ',';
    p = put_mhz_1(p, dl);
    *p++ = ',';
    p = put_uint(p, entry.info.pci);
    *p++ = ',';
    p = put_str(p, (entry.info.flags & lte::CellInfo::kFlagTdd) ? "TDD" : "FDD");
    *p++ = ',';
    p = put_str(p, (entry.info.flags & lte::CellInfo::kFlagExtCp) ? "EXT" : "NORM");
    *p++ = ',';
    p = put_uint(p, bw10 / 10u);
    *p++ = '.';
    p = put_uint(p, bw10 % 10u);
    *p++ = ',';
    p = put_uint(p, entry.info.tx_antennas);
    *p++ = ',';
    p = put_uint(p, entry.info.sfn);
    *p++ = ',';
    p = put_int(p, entry.info.rsrp_dbm);
    *p++ = ',';
    p = put_int(p, entry.info.rsrq_db);
    *p++ = ',';
    p = put_int(p, entry.info.snr_db);
    *p++ = '\r';
    *p++ = '\n';

    f.write(row, static_cast<size_t>(p - row));
}

void LteRxView::on_cell_message(const lte::CellInfo& info) {
    const auto key = LteCellEntry::make_key(active_earfcn_, info.pci);
    auto it = find(recent_, key);
    if (it == recent_.end()) {
        recent_.emplace_front(key);
        truncate_entries(recent_, kMaxCells);
        it = recent_.begin();
    }

    LteCellEntry& entry = *it;
    const bool had_mib = (entry.info.flags & lte::CellInfo::kFlagValidMib) != 0u;

    entry.band = active_band_;
    entry.earfcn = active_earfcn_;
    entry.age_sec = 0u;
    ++entry.hits;

    entry.info.pci = info.pci;
    entry.info.nid1 = info.nid1;
    entry.info.nid2 = info.nid2;
    entry.info.cfo_hz = info.cfo_hz;
    entry.info.rssi_dbm = info.rssi_dbm;
    if (info.rsrp_dbm > -140) {
        entry.info.rsrp_dbm = info.rsrp_dbm;
        entry.info.rsrq_db = info.rsrq_db;
    }
    entry.info.snr_db = info.snr_db;
    entry.info.flags |= info.flags;

    if (info.flags & lte::CellInfo::kFlagValidMib) {
        entry.info.bw_idx = info.bw_idx;
        entry.info.tx_antennas = info.tx_antennas;
        entry.info.phich_dur = info.phich_dur;
        entry.info.phich_ng = info.phich_ng;
        entry.info.sfn = info.sfn;
        current_got_mib_ = true;
    }

    if (logging_enabled_ && !had_mib && (entry.info.flags & lte::CellInfo::kFlagValidMib)) {
        log_cell_csv(entry);
    }

    sort_entries();

    if (locked_detail_ && detail_view_.entry().key() == key) {
        detail_view_.set_entry(entry, false);
    }
}

void LteRxView::on_telemetry_message(const LteTelemetryMessage& msg) {
    last_sync_ = msg.sync_state;
    last_rssi_dbm_ = msg.rssi_dbm;
    last_rsrp_dbm_ = msg.rsrp_dbm;
    last_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= lte::SyncState::SssLock) {
        last_pci_ = msg.pci;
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

    if (scan_ticks_ == 2u && !msg.signal_present) {
        advance_scan_channel();
        return;
    }

    if (scan_ticks_ >= 6u && msg.sync_state == lte::SyncState::Searching) {
        advance_scan_channel();
        return;
    }

    if (current_got_mib_ && scan_ticks_ >= 4u) {
        advance_scan_channel();
        return;
    }

    if (scan_ticks_ >= 25u) {
        advance_scan_channel();
    }
}

void LteRxView::on_tick_second() {
    for (auto& e : recent_) {
        if (e.age_sec < 60000u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void LteRxView::on_show_list() {
    locked_detail_ = false;
    detail_view_.hidden(true);

    label_ch.hidden(false);
    field_earfcn.hidden(false);
    field_freq.hidden(false);
    text_ul.hidden(false);
    button_scan.hidden(false);
    field_sort.hidden(false);
    field_step.hidden(false);
    button_log.hidden(false);
    button_clear.hidden(false);
    text_status.hidden(false);
    status_bar.hidden(false);
    recent_entries_view_.hidden(false);
    last_status_buf_[0] = '\0';
    update_status_bar();
    set_dirty();
    recent_entries_view_.set_dirty();
    recent_entries_view_.focus();
}

void LteRxView::on_show_detail(const LteCellEntry& entry) {
    locked_detail_ = true;
    scanning_ = false;
    mode_idx_ = 1u;
    field_mode.set_selected_index(1u, false);
    button_scan.set_text("Scan");

    label_ch.hidden(true);
    field_earfcn.hidden(true);
    field_freq.hidden(true);
    text_ul.hidden(true);
    button_scan.hidden(true);
    field_sort.hidden(true);
    field_step.hidden(true);
    button_log.hidden(true);
    button_clear.hidden(true);
    text_status.hidden(true);
    status_bar.hidden(true);
    recent_entries_view_.hidden(true);

    detail_view_.set_entry(entry, true);
    detail_view_.hidden(false);
    tune_channel(entry.band, entry.earfcn);
    detail_view_.set_dirty();
    detail_view_.focus();
}

}  // namespace ui::external_app::lte_rx
