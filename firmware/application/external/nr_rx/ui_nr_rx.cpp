#include "ui_nr_rx.hpp"

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::nr_rx {

namespace {

struct BandSpec {
    uint8_t number;
    bool is_tdd;
    uint8_t default_scs_khz;
    uint16_t gscn_min;
    uint16_t gscn_max;
};

static constexpr size_t kBandCount = 14u;

static constexpr BandSpec kBands[kBandCount] = {
    {78u, true, 30u, 7711u, 8051u},
    {28u, false, 15u, 1896u, 2006u},
    {1u, false, 15u, 5279u, 5419u},
    {3u, false, 15u, 4517u, 4693u},
    {7u, false, 15u, 6554u, 6718u},
    {8u, false, 15u, 2318u, 2395u},
    {20u, false, 15u, 1982u, 2047u},
    {41u, true, 30u, 6246u, 6717u},
    {77u, true, 30u, 7711u, 8329u},
    {71u, false, 15u, 1547u, 1624u},
    {2u, false, 15u, 4829u, 4969u},
    {5u, false, 15u, 2177u, 2230u},
    {66u, false, 15u, 5279u, 5494u},
    {40u, true, 30u, 5755u, 5995u},
};

const BandSpec* find_band_by_enum(nr::Band b) {
    const size_t idx = static_cast<size_t>(b);
    return (idx < kBandCount) ? &kBands[idx] : nullptr;
}

const BandSpec* find_band_by_gscn(uint16_t gscn, nr::Band& out_band) {
    for (size_t i = 0u; i < kBandCount; ++i) {
        if (gscn >= kBands[i].gscn_min && gscn <= kBands[i].gscn_max) {
            out_band = static_cast<nr::Band>(i);
            return &kBands[i];
        }
    }
    return nullptr;
}

uint64_t gscn_to_hz(uint16_t gscn) {
    if (gscn >= 2u && gscn <= 7498u) {
        const uint32_t rem = gscn % 3u;
        uint32_t n = 0u;
        uint32_t m = 3u;
        if (rem == 2u) {
            n = (static_cast<uint32_t>(gscn) + 1u) / 3u;
            m = 1u;
        } else if (rem == 0u) {
            n = static_cast<uint32_t>(gscn) / 3u;
            m = 3u;
        } else {
            n = (static_cast<uint32_t>(gscn) - 1u) / 3u;
            m = 5u;
        }
        return static_cast<uint64_t>(n) * 1200000ULL + static_cast<uint64_t>(m) * 50000ULL;
    }
    if (gscn >= 7499u && gscn <= 22255u) {
        return 3000000000ULL + static_cast<uint64_t>(gscn - 7499u) * 1440000ULL;
    }
    return 0ULL;
}

uint16_t hz_to_gscn(uint64_t hz) {
    if (hz < 1250000ULL) {
        return 2u;
    }
    if (hz < 3000000000ULL) {
        const uint32_t n_est = static_cast<uint32_t>(hz / 1200000ULL);
        const uint32_t n_lo = (n_est > 1u) ? (n_est - 1u) : 1u;
        const uint32_t n_hi = (n_est + 2u < 2499u) ? (n_est + 2u) : 2499u;
        uint16_t best_g = 2u;
        uint64_t best_d = 0xFFFFFFFFFFFFFFFFULL;
        for (uint32_t n = n_lo; n <= n_hi; ++n) {
            for (int32_t idx = 0; idx < 3; ++idx) {
                const uint32_t m = static_cast<uint32_t>(1 + idx * 2);
                const int32_t g_i = static_cast<int32_t>(n * 3u) + (idx - 1);
                if (g_i >= 2 && g_i <= 7498) {
                    const uint64_t f = static_cast<uint64_t>(n) * 1200000ULL + static_cast<uint64_t>(m) * 50000ULL;
                    const uint64_t d = (f > hz) ? (f - hz) : (hz - f);
                    if (d < best_d) {
                        best_d = d;
                        best_g = static_cast<uint16_t>(g_i);
                    }
                }
            }
        }
        return best_g;
    }
    const uint64_t n = (hz - 3000000000ULL + 720000ULL) / 1440000ULL;
    const uint64_t g = 7499ULL + n;
    if (g > 22255ULL) return 22255u;
    return static_cast<uint16_t>(g);
}

uint32_t hz_to_nrarfcn(uint64_t hz) {
    if (hz < 3000000000ULL) {
        return static_cast<uint32_t>((hz + 2500ULL) / 5000ULL);
    }
    return 600000u + static_cast<uint32_t>((hz - 3000000000ULL + 7500ULL) / 15000ULL);
}

const char* band_name(nr::Band b) {
    if (b == nr::Band::N78) return "n78";
    if (b == nr::Band::N28) return "n28";
    if (b == nr::Band::N1) return "n1";
    if (b == nr::Band::N3) return "n3";
    if (b == nr::Band::N7) return "n7";
    if (b == nr::Band::N8) return "n8";
    if (b == nr::Band::N20) return "n20";
    if (b == nr::Band::N41) return "n41";
    if (b == nr::Band::N77) return "n77";
    if (b == nr::Band::N71) return "n71";
    if (b == nr::Band::N2) return "n2";
    if (b == nr::Band::N5) return "n5";
    if (b == nr::Band::N66) return "n66";
    if (b == nr::Band::N40) return "n40";
    if (b == nr::Band::ALL) return "ALL";
    return "?";
}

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

char* put_mhz_2(char* p, uint64_t hz) {
    const uint32_t mhz = static_cast<uint32_t>(hz / 1000000ULL);
    const uint32_t cent = static_cast<uint32_t>((hz % 1000000ULL) / 10000ULL);
    p = put_uint(p, mhz);
    *p++ = '.';
    p = put_uint(p, cent, 2u, '0');
    return p;
}

void send_nr_config(uint32_t carrier_hz, uint8_t scs_khz, int8_t squelch_dbm, uint16_t tune_gen, bool reset_sync) {
    const NrRxConfigureMessage message{carrier_hz, scs_khz, squelch_dbm, tune_gen, reset_sync};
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
        chDbgPanic("NR Msg Timeout");
    }
}

nr::Band concrete_band(nr::Band b) {
    return (b == nr::Band::ALL) ? nr::Band::N78 : b;
}

const char* sync_label(nr::SyncState s) {
    if (s == nr::SyncState::PssLock) return "PSS ";
    if (s == nr::SyncState::SssLock) return "SSS ";
    if (s == nr::SyncState::DmrsLock) return "DMRS";
    if (s == nr::SyncState::MibLock) return "MIB ";
    return "SRCH";
}

[[gnu::noinline]] void set_text_cstr(Text& t, const char* s) {
    t.set(s);
}

[[gnu::noinline]] void set_btn_cstr(Button& b, const char* s) {
    b.set_text(s);
}

}  // namespace

}  // namespace ui::external_app::nr_rx

namespace ui {

template <>
void RecentEntriesTable<external_app::nr_rx::NrCellEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace external_app::nr_rx;
    char buf[40];
    char* p = buf;

    p = put_uint(p, entry.gscn, 4u);
    *p++ = ' ';
    p = put_uint(p, entry.info.pci, 4u);
    *p++ = ' ';
    p = put_str(p, (entry.info.ssb_scs_khz == 30u) ? "30k" : "15k");
    *p++ = ' ';

    if (entry.info.flags & nr::CellInfo::kFlagValidDmrs) {
        *p++ = 'B';
        *p++ = static_cast<char>('0' + (entry.info.ssb_index & 7u));
    } else {
        p = put_str(p, "--");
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
            fg = (entry.info.flags & nr::CellInfo::kFlagValidMib)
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

namespace ui::external_app::nr_rx {

void NrSignalBar::set_rssi(int8_t dbm) {
    const int8_t old_rssi = rssi_dbm_;
    const int8_t old_peak = peak_dbm_;

    rssi_dbm_ = dbm;
    if (dbm >= peak_dbm_) {
        peak_dbm_ = dbm;
        peak_hold_ = 16u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_dbm_ > dbm) {
        peak_dbm_ = static_cast<int8_t>(peak_dbm_ - 2);
    }
    if (rssi_dbm_ != old_rssi || peak_dbm_ != old_peak) {
        set_dirty();
    }
}

void NrSignalBar::reset_peak() {
    peak_dbm_ = -120;
    peak_hold_ = 0u;
    set_dirty();
}

void NrSignalBar::paint(Painter& painter) {
    const Rect r = screen_rect();
    const Color border = Theme::getInstance()->fg_medium->foreground;
    const Color bg = Theme::getInstance()->bg_darkest->background;

    painter.draw_rectangle(r, border);

    const Dim inner_w = r.width() - 2;
    const Dim inner_h = r.height() - 2;
    if (inner_w <= 0 || inner_h <= 0) {
        return;
    }

    int32_t clamped = rssi_dbm_;
    if (clamped < -115) clamped = -115;
    if (clamped > -35) clamped = -35;
    const Dim fill_w = static_cast<Dim>(((clamped + 115) * inner_w) / 80);

    Color bar_col = Theme::getInstance()->fg_red->foreground;
    if (clamped >= -75) {
        bar_col = Theme::getInstance()->fg_green->foreground;
    } else if (clamped >= -95) {
        bar_col = Theme::getInstance()->fg_yellow->foreground;
    }

    if (fill_w > 0) {
        painter.fill_rectangle({r.left() + 1, r.top() + 1, fill_w, inner_h}, bar_col);
    }
    if (fill_w < inner_w) {
        painter.fill_rectangle({r.left() + 1 + fill_w, r.top() + 1, inner_w - fill_w, inner_h}, bg);
    }

    int32_t p_clamped = peak_dbm_;
    if (p_clamped < -115) p_clamped = -115;
    if (p_clamped > -35) p_clamped = -35;
    const Dim peak_x = static_cast<Dim>(((p_clamped + 115) * (inner_w - 1)) / 80);
    if (peak_x > 1) {
        painter.fill_rectangle({r.left() + 1 + peak_x, r.top() + 1, 2, inner_h}, Theme::getInstance()->fg_light->foreground);
    }
}

NrCellDetailView::NrCellDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_freq,
        &text_pci,
        &text_scs,
        &text_kssb,
        &text_coreset,
        &text_access,
        &text_sfn,
        &text_rsrp,
        &text_rsrq,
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

void NrCellDetailView::set_entry(const NrCellEntry& entry, bool reset_live) {
    entry_ = entry;
    if (reset_live) {
        live_sync_ = nr::SyncState::Searching;
        live_sfn_ = entry.info.sfn;
        live_cfo_hz_ = entry.info.cfo_hz;
        live_rssi_dbm_ = entry.info.rssi_dbm;
        live_rsrp_dbm_ = entry.info.rsrp_dbm;
        live_rsrq_db_ = entry.info.rsrq_db;
        live_snr_db_ = entry.info.snr_db;
        live_ssb_idx_ = entry.info.ssb_index;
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
        live_ssb_idx_ = entry.info.ssb_index;
    }

    refresh_cell_fields();
    refresh_live_fields(true);
}

void NrCellDetailView::update_telemetry(const NrTelemetryMessage& msg) {
    live_sync_ = msg.sync_state;
    live_rssi_dbm_ = msg.rssi_dbm;
    live_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= nr::SyncState::SssLock) {
        live_rsrp_dbm_ = msg.rsrp_dbm;
        live_rsrq_db_ = msg.rsrq_db;
        live_snr_db_ = msg.snr_db;
    }
    if (msg.sync_state >= nr::SyncState::DmrsLock) {
        live_ssb_idx_ = msg.ssb_index;
    }
    if (msg.sync_state == nr::SyncState::MibLock) {
        live_sfn_ = msg.sfn;
    }

    ++telem_div_;
    if ((telem_div_ & 3u) == 0u) {
        signal_bar.set_rssi(live_rssi_dbm_);
    }
    if (telem_div_ >= 10u) {
        telem_div_ = 0u;
        refresh_live_fields(false);
    }
}

void NrCellDetailView::refresh_cell_fields() {
    char line[36];
    char* p = nullptr;

    const uint64_t hz = gscn_to_hz(entry_.gscn);
    const uint32_t arfcn = hz_to_nrarfcn(hz);
    p = line;
    p = put_mhz_2(p, hz);
    p = put_str(p, "MHz A:");
    p = put_uint(p, arfcn);
    *p = '\0';
    set_text_cstr(text_freq, line);

    p = line;
    p = put_str(p, "PCI:");
    p = put_uint(p, entry_.info.pci);
    p = put_str(p, " (");
    p = put_uint(p, entry_.info.nid1);
    *p++ = '/';
    p = put_uint(p, entry_.info.nid2);
    p = put_str(p, ") SSB:");
    if (entry_.info.flags & nr::CellInfo::kFlagValidDmrs) {
        *p++ = '#';
        p = put_uint(p, entry_.info.ssb_index);
    } else {
        p = put_str(p, "--");
    }
    *p = '\0';
    set_text_cstr(text_pci, line);

    const bool has_mib = (entry_.info.flags & nr::CellInfo::kFlagValidMib) != 0u;
    const auto* spec = find_band_by_enum(entry_.band);
    p = line;
    p = put_str(p, "SCS:");
    p = put_uint(p, entry_.info.ssb_scs_khz);
    p = put_str(p, "k Com:");
    if (has_mib) {
        p = put_uint(p, entry_.info.common_scs_khz);
        *p++ = 'k';
    } else {
        p = put_str(p, "--");
    }
    p = put_str(p, (spec && spec->is_tdd) ? " TDD" : " FDD");
    if (has_mib) {
        p = put_str(p, (entry_.info.flags & nr::CellInfo::kFlagLmax4) ? " L4" : " L8");
    }
    *p = '\0';
    set_text_cstr(text_scs, line);

    p = line;
    if (has_mib) {
        p = put_str(p, "kSSB:");
        p = put_uint(p, entry_.info.k_ssb);
        p = put_str(p, " DMRS:p");
        p = put_uint(p, entry_.info.dmrs_type_a_pos);
        p = put_str(p, (entry_.info.flags & nr::CellInfo::kFlagSib1Present) ? " SIB1:Y" : " SIB1:N");
    } else {
        p = put_str(p, "kSSB:-- DMRS:-- SIB1:--");
    }
    *p = '\0';
    set_text_cstr(text_kssb, line);

    p = line;
    if (has_mib) {
        p = put_str(p, "CORESET0:");
        p = put_uint(p, entry_.info.coreset0);
        p = put_str(p, " SS0:");
        p = put_uint(p, entry_.info.search_space0);
        p = put_str(p, (entry_.info.flags & nr::CellInfo::kFlagCellBarred) ? " Bar:Y" : " Bar:N");
    } else {
        p = put_str(p, "CORESET0:-- SS0:-- Bar:--");
    }
    *p = '\0';
    set_text_cstr(text_coreset, line);

    p = line;
    if (has_mib) {
        p = put_str(p, "Intra:");
        p = put_str(p, (entry_.info.flags & nr::CellInfo::kFlagIntraNotAllowed) ? "Deny " : "Allow");
        p = put_str(p, " HF:");
        *p++ = (entry_.info.flags & nr::CellInfo::kFlagHalfFrame) ? '1' : '0';
        p = put_str(p, " Hits:");
        p = put_uint(p, entry_.hits);
    } else {
        p = put_str(p, "Waiting MIB... Hits:");
        p = put_uint(p, entry_.hits);
    }
    *p = '\0';
    set_text_cstr(text_access, line);
}

void NrCellDetailView::refresh_live_fields(bool force) {
    char line[36];
    char* p = nullptr;

    if (force || live_sync_ != shown_sync_) {
        shown_sync_ = live_sync_;
        p = line;
        p = put_str(p, band_name(entry_.band));
        p = put_str(p, " GSCN:");
        p = put_uint(p, entry_.gscn);
        p = put_str(p, " [");
        p = put_str(p, sync_label(live_sync_));
        *p++ = ']';
        *p = '\0';
        set_text_cstr(text_hdr, line);
    }

    if (force || live_sfn_ != shown_sfn_) {
        shown_sfn_ = live_sfn_;
        p = line;
        p = put_str(p, "SFN:");
        if (entry_.info.flags & nr::CellInfo::kFlagValidMib) {
            p = put_uint(p, live_sfn_, 4u, '0');
            p = put_str(p, "  MIB:OK");
        } else {
            p = put_str(p, "----  MIB:--");
        }
        *p = '\0';
        set_text_cstr(text_sfn, line);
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
        set_text_cstr(text_rsrp, line);
    }

    if (force || live_rsrq_db_ != shown_rsrq_db_ || live_snr_db_ != shown_snr_db_) {
        shown_rsrq_db_ = live_rsrq_db_;
        shown_snr_db_ = live_snr_db_;
        p = line;
        p = put_str(p, "RSRQ:");
        p = put_int(p, live_rsrq_db_);
        p = put_str(p, "dB SINR:");
        p = put_int(p, live_snr_db_, 0u, true);
        p = put_str(p, "dB");
        *p = '\0';
        set_text_cstr(text_rsrq, line);
    }

    if (force || live_cfo_hz_ != shown_cfo_hz_) {
        shown_cfo_hz_ = live_cfo_hz_;
        const uint64_t hz = gscn_to_hz(entry_.gscn);
        const uint32_t mhz_div = static_cast<uint32_t>(hz / 1000000ULL);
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

void NrCellDetailView::focus() {
    button_back.focus();
}

NrRxView::NrRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_nr_rx);

    add_children({
        &field_mode,
        &field_band,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &label_ch,
        &field_gscn,
        &field_freq,
        &text_arfcn,
        &button_scan,
        &field_sort,
        &field_scs,
        &button_log,
        &button_clear,
        &text_status,
        &status_bar,
        &recent_entries_view_,
        &detail_view_,
    });

    detail_view_.hidden(true);

    if (band_idx_ > static_cast<uint8_t>(nr::Band::ALL)) band_idx_ = 0u;
    if (mode_idx_ > 1u) mode_idx_ = 0u;
    if (scs_mode_idx_ > 2u) scs_mode_idx_ = 0u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_mode.set_selected_index(mode_idx_, false);
    field_band.set_selected_index(band_idx_, false);
    field_squelch.set_value(squelch_dbm_, false);
    field_scs.set_selected_index(scs_mode_idx_, false);
    field_sort.set_selected_index(sort_idx_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    field_freq.set_step(1440000);

    receiver_model.set_modulation(ReceiverModel::Mode::SpectrumAnalysis);
    apply_scs_rf(effective_scs_khz(concrete_band(static_cast<nr::Band>(band_idx_))));
    receiver_model.enable();

    field_mode.on_change = [this](size_t idx, OptionsField::value_t) {
        mode_idx_ = static_cast<uint8_t>(idx);
        scanning_ = (mode_idx_ == 0u);
        set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            reset_scan_cursor();
            tune_channel(scan_sub_band_, scan_gscn_);
        }
        update_status_bar();
    };

    field_band.on_change = [this](size_t idx, OptionsField::value_t) {
        band_idx_ = static_cast<uint8_t>(idx);
        reset_scan_cursor();
        tune_channel(scan_sub_band_, scan_gscn_);
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_dbm_ = static_cast<int8_t>(v);
        configure_baseband(false);
    };

    field_scs.on_change = [this](size_t idx, OptionsField::value_t) {
        scs_mode_idx_ = static_cast<uint8_t>(idx);
        tune_channel(active_band_, active_gscn_);
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    field_gscn.on_change = [this](int32_t v) {
        if (syncing_fields_) return;
        const uint16_t ch = static_cast<uint16_t>(v);
        nr::Band b = active_band_;
        find_band_by_gscn(ch, b);
        scanning_ = false;
        mode_idx_ = 1u;
        field_mode.set_selected_index(1u, false);
        set_btn_cstr(button_scan, "Scan");
        tune_channel(b, ch);
    };

    field_freq.updated = [this](rf::Frequency f) {
        if (syncing_fields_) return;
        const uint16_t ch = hz_to_gscn(static_cast<uint64_t>(f));
        nr::Band b = active_band_;
        find_band_by_gscn(ch, b);
        scanning_ = false;
        mode_idx_ = 1u;
        field_mode.set_selected_index(1u, false);
        set_btn_cstr(button_scan, "Scan");
        tune_channel(b, ch);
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
        recent_entries_view_.set_dirty();
    };

    recent_entries_view_.on_select = [this](const NrCellEntry& entry) {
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

    detail_view_.on_log_entry = [this](const NrCellEntry& entry) {
        log_cell_csv(entry);
    };

    reset_scan_cursor();
    scanning_ = (mode_idx_ == 0u);
    set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
    tune_channel(scan_sub_band_, scan_gscn_);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

NrRxView::~NrRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void NrRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(detail_rect);
}

void NrRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void NrRxView::focus() {
    field_mode.focus();
}

uint8_t NrRxView::effective_scs_khz(nr::Band b) const {
    if (scs_mode_idx_ == 1u) return 15u;
    if (scs_mode_idx_ == 2u) return 30u;
    const auto* spec = find_band_by_enum(concrete_band(b));
    return spec ? spec->default_scs_khz : 30u;
}

void NrRxView::apply_scs_rf(uint8_t scs_khz) {
    active_scs_khz_ = (scs_khz == 15u) ? 15u : 30u;
    if (active_scs_khz_ == 30u) {
        receiver_model.set_sampling_rate(nr::kFs30k);
        receiver_model.set_baseband_bandwidth(nr::kBw30k);
    } else {
        receiver_model.set_sampling_rate(nr::kFs15k);
        receiver_model.set_baseband_bandwidth(nr::kBw15k);
    }
}

void NrRxView::configure_baseband(bool reset_sync) {
    if (reset_sync) {
        ++tune_gen_;
    }
    const uint64_t hz = gscn_to_hz(active_gscn_);
    const uint32_t carrier_hz = (hz != 0ULL) ? static_cast<uint32_t>(hz) : static_cast<uint32_t>(receiver_model.target_frequency());
    send_nr_config(carrier_hz, active_scs_khz_, squelch_dbm_, tune_gen_, reset_sync);
}

void NrRxView::tune_channel(nr::Band band, uint16_t gscn) {
    active_band_ = concrete_band(band);
    active_gscn_ = gscn;
    current_got_mib_ = false;
    scan_ticks_ = 0u;
    last_sync_ = nr::SyncState::Searching;

    const uint8_t want_scs = effective_scs_khz(active_band_);
    if (want_scs != active_scs_khz_) {
        apply_scs_rf(want_scs);
    }

    const uint64_t hz = gscn_to_hz(active_gscn_);
    if (hz != 0ULL) {
        syncing_fields_ = true;
        field_gscn.set_value(static_cast<int32_t>(active_gscn_), false);
        field_freq.set_value(static_cast<rf::Frequency>(hz));
        field_freq.set_step((hz >= 3000000000ULL) ? 1440000 : 400000);
        syncing_fields_ = false;
        receiver_model.set_target_frequency(static_cast<rf::Frequency>(hz));
    }

    configure_baseband(true);
    update_freq_and_arfcn_display();
    update_status_bar();
}

void NrRxView::update_freq_and_arfcn_display() {
    const uint64_t hz = gscn_to_hz(active_gscn_);
    const uint32_t arfcn = hz_to_nrarfcn(hz);
    const auto* spec = find_band_by_enum(active_band_);
    char buf[16];
    char* p = buf;
    if (hz != 0ULL) {
        p = put_str(p, (spec && spec->is_tdd) ? "T " : "F ");
        p = put_str(p, "A:");
        p = put_uint(p, arfcn);
    } else {
        p = put_str(p, "Custom");
    }
    *p = '\0';
    set_text_cstr(text_arfcn, buf);
}

void NrRxView::update_status_bar() {
    if (locked_detail_) {
        return;
    }
    char buf[28];
    char* p = buf;
    p = put_str(p, sync_label(last_sync_));
    *p++ = ' ';
    if (last_sync_ >= nr::SyncState::SssLock) {
        p = put_str(p, "P:");
        p = put_uint(p, last_pci_);
        *p++ = ' ';
    }
    p = put_int(p, last_rssi_dbm_);
    p = put_str(p, "dBm ");
    p = put_str(p, (active_scs_khz_ == 30u) ? "30k" : "15k");
    *p = '\0';

    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }
}

void NrRxView::reset_scan_cursor() {
    const nr::Band sel = static_cast<nr::Band>(band_idx_);
    scan_sub_band_ = concrete_band(sel);
    const auto* spec = find_band_by_enum(scan_sub_band_);
    scan_gscn_ = spec ? spec->gscn_min : 7711u;
}

void NrRxView::advance_scan_channel() {
    const nr::Band sel = static_cast<nr::Band>(band_idx_);
    const auto* spec = find_band_by_enum(scan_sub_band_);
    if (!spec) {
        reset_scan_cursor();
        tune_channel(scan_sub_band_, scan_gscn_);
        return;
    }

    if (scan_gscn_ < spec->gscn_max) {
        ++scan_gscn_;
    } else if (sel == nr::Band::ALL) {
        const size_t next_b = (static_cast<size_t>(scan_sub_band_) + 1u) % kBandCount;
        scan_sub_band_ = static_cast<nr::Band>(next_b);
        scan_gscn_ = kBands[next_b].gscn_min;
    } else {
        scan_gscn_ = spec->gscn_min;
    }
    tune_channel(scan_sub_band_, scan_gscn_);
}

void NrRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(recent_, [](const NrCellEntry& e) { return (e.info.rsrp_dbm > -140) ? e.info.rsrp_dbm : static_cast<int16_t>(e.info.rssi_dbm); }, false);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(recent_, [](const NrCellEntry& e) { return e.gscn; }, true);
    } else {
        sortEntriesBy(recent_, [](const NrCellEntry& e) { return e.age_sec; }, true);
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void NrRxView::log_cell_csv(const NrCellEntry& entry) {
    ensure_directory(logs_dir);
    const auto path = logs_dir / u"NR_SCAN.CSV";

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
        static constexpr char kHeader[] = "timestamp,band,gscn,freq_mhz,nrarfcn,pci,scs_khz,ssb_idx,sfn,k_ssb,coreset0,ss0,rsrp_dbm,rsrq_db,sinr_db\r\n";
        f.write(kHeader, sizeof(kHeader) - 1u);
    }

    const auto dt = rtc_time::now();
    const uint64_t hz = gscn_to_hz(entry.gscn);
    const uint32_t arfcn = hz_to_nrarfcn(hz);
    char row[160];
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
    p = put_uint(p, entry.gscn);
    *p++ = ',';
    p = put_mhz_2(p, hz);
    *p++ = ',';
    p = put_uint(p, arfcn);
    *p++ = ',';
    p = put_uint(p, entry.info.pci);
    *p++ = ',';
    p = put_uint(p, entry.info.ssb_scs_khz);
    *p++ = ',';
    p = put_uint(p, entry.info.ssb_index);
    *p++ = ',';
    p = put_uint(p, entry.info.sfn);
    *p++ = ',';
    p = put_uint(p, entry.info.k_ssb);
    *p++ = ',';
    p = put_uint(p, entry.info.coreset0);
    *p++ = ',';
    p = put_uint(p, entry.info.search_space0);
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

void NrRxView::on_cell_message(const nr::CellInfo& info) {
    const auto key = NrCellEntry::make_key(active_gscn_, info.pci);
    auto it = find(recent_, key);
    if (it == recent_.end()) {
        if (recent_.size() >= kMaxCells) {
            recent_.pop_back();
        }
        recent_.emplace_front(key);
        it = recent_.begin();
    }

    NrCellEntry& entry = *it;
    const bool had_mib = (entry.info.flags & nr::CellInfo::kFlagValidMib) != 0u;

    entry.band = active_band_;
    entry.gscn = active_gscn_;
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
    entry.info.ssb_scs_khz = info.ssb_scs_khz;
    entry.info.flags |= info.flags;

    if (info.flags & nr::CellInfo::kFlagValidDmrs) {
        entry.info.ssb_index = info.ssb_index;
    }

    if (info.flags & nr::CellInfo::kFlagValidMib) {
        entry.info.sfn = info.sfn;
        entry.info.common_scs_khz = info.common_scs_khz;
        entry.info.k_ssb = info.k_ssb;
        entry.info.dmrs_type_a_pos = info.dmrs_type_a_pos;
        entry.info.coreset0 = info.coreset0;
        entry.info.search_space0 = info.search_space0;
        current_got_mib_ = true;
    }

    if (logging_enabled_ && !had_mib && (entry.info.flags & nr::CellInfo::kFlagValidMib)) {
        log_cell_csv(entry);
    }

    sort_entries();

    if (locked_detail_ && detail_view_.entry().key() == key) {
        detail_view_.set_entry(entry, false);
    }
}

void NrRxView::on_telemetry_message(const NrTelemetryMessage& msg) {
    last_sync_ = msg.sync_state;
    last_rssi_dbm_ = msg.rssi_dbm;
    last_rsrp_dbm_ = msg.rsrp_dbm;
    last_cfo_hz_ = msg.cfo_hz;
    if (msg.sync_state >= nr::SyncState::SssLock) {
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

    if (scan_ticks_ == 1u && !msg.signal_present) {
        advance_scan_channel();
        return;
    }

#ifdef PRALINE
    const uint16_t search_limit = (active_scs_khz_ == 30u) ? 14u : 9u;
#else
    const uint16_t search_limit = (active_scs_khz_ == 30u) ? 22u : 13u;
#endif
    if (scan_ticks_ >= search_limit && msg.sync_state == nr::SyncState::Searching) {
        advance_scan_channel();
        return;
    }

    if (current_got_mib_) {
        advance_scan_channel();
        return;
    }

    if (scan_ticks_ >= 30u) {
        advance_scan_channel();
    }
}

void NrRxView::on_tick_second() {
    for (auto& e : recent_) {
        if (e.age_sec < 60000u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void NrRxView::on_show_list() {
    locked_detail_ = false;
    detail_view_.hidden(true);

    label_ch.hidden(false);
    field_gscn.hidden(false);
    field_freq.hidden(false);
    text_arfcn.hidden(false);
    button_scan.hidden(false);
    field_sort.hidden(false);
    field_scs.hidden(false);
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

void NrRxView::on_show_detail(const NrCellEntry& entry) {
    locked_detail_ = true;
    scanning_ = false;
    mode_idx_ = 1u;
    field_mode.set_selected_index(1u, false);
    button_scan.set_text("Scan");

    label_ch.hidden(true);
    field_gscn.hidden(true);
    field_freq.hidden(true);
    text_arfcn.hidden(true);
    button_scan.hidden(true);
    field_sort.hidden(true);
    field_scs.hidden(true);
    button_log.hidden(true);
    button_clear.hidden(true);
    text_status.hidden(true);
    status_bar.hidden(true);
    recent_entries_view_.hidden(true);

    detail_view_.set_entry(entry, true);
    detail_view_.hidden(false);
    tune_channel(entry.band, entry.gscn);
    detail_view_.set_dirty();
    detail_view_.focus();
}

}  // namespace ui::external_app::nr_rx
