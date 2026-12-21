#include "ui_ehs_rx.hpp"

#include <cstring>

#include "portapack.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::ehs_rx {

namespace {

constexpr char kTurbNames[4][4] = {
    "NIL",
    "LGT",
    "MOD",
    "SEV",
};

constexpr char kSrcNames[4][4] = {
    "UNK",
    "A/C",
    "MCP",
    "FMS",
};

constexpr char kLayerLabels[EhsWxProfileView::kNumLayers][8] = {
    "FL00-09",
    "FL10-17",
    "FL18-25",
    "FL26-31",
    "FL32-36",
    "FL37+  ",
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

char* put_int(char* p, int32_t v, size_t width = 0u, bool plus = false) {
    char tmp[14];
    char* q = tmp;
    if (v < 0) {
        *q++ = '-';
        v = -v;
    } else if (plus) {
        *q++ = '+';
    }
    q = put_uint(q, static_cast<uint32_t>(v));
    const size_t len = static_cast<size_t>(q - tmp);
    for (size_t i = len; i < width; ++i) {
        *p++ = ' ';
    }
    return put_str(p, tmp);
}

char* put_fixed1(char* p, int32_t v_x10, bool plus = false) {
    if (v_x10 < 0) {
        *p++ = '-';
        v_x10 = -v_x10;
    } else if (plus) {
        *p++ = '+';
    }
    p = put_uint(p, static_cast<uint32_t>(v_x10 / 10));
    *p++ = '.';
    *p++ = static_cast<char>('0' + (v_x10 % 10));
    *p = '\0';
    return p;
}

char* put_hex24(char* p, uint32_t v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (int8_t sh = 20; sh >= 0; sh -= 4) {
        *p++ = kHex[(v >> sh) & 0xFu];
    }
    *p = '\0';
    return p;
}

size_t alt_to_layer(int32_t alt_ft) {
    if (alt_ft < 10000) return 0u;
    if (alt_ft < 18000) return 1u;
    if (alt_ft < 26000) return 2u;
    if (alt_ft < 32000) return 3u;
    if (alt_ft < 37000) return 4u;
    return 5u;
}

}  // namespace

EhsDetailView::EhsDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_bds,
        &lbl_ap,
        &text_ap1,
        &text_ap2,
        &text_ap3,
        &lbl_kin,
        &text_kin1,
        &text_kin2,
        &lbl_wx,
        &text_wx1,
        &text_wx2,
        &text_wx3,
        &text_acas,
        &button_log,
        &button_back,
    });

    text_hdr.set_style(Theme::getInstance()->fg_yellow);
    text_bds.set_style(Theme::getInstance()->fg_medium);
    lbl_ap.set_style(Theme::getInstance()->fg_cyan);
    lbl_kin.set_style(Theme::getInstance()->fg_cyan);
    lbl_wx.set_style(Theme::getInstance()->fg_green);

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

void EhsDetailView::focus() {
    button_back.focus();
}

void EhsDetailView::paint(Painter& painter) {
    painter.fill_rectangle(screen_rect(), style().background);
}

void EhsDetailView::set_entry(const EhsAircraft& entry) {
    entry_ = entry;
    refresh_fields();
}

void EhsDetailView::refresh_fields() {
    char buf[42];
    char* p = buf;

    if (entry_.callsign[0] != '\0') {
        p = put_str(p, entry_.callsign);
        *p++ = ' ';
    }
    p = put_hex24(p, entry_.icao);
    if (entry_.squawk != 0u) {
        p = put_str(p, " SQ:");
        p = put_uint(p, entry_.squawk, 4u, '0');
    }
    set_text_cstr(text_hdr, buf);

    p = put_str(buf, "BDS:");
    if (entry_.bds_mask & kBdsFlag40) p = put_str(p, " 40");
    if (entry_.bds_mask & kBdsFlag50) p = put_str(p, " 50");
    if (entry_.bds_mask & kBdsFlag60) p = put_str(p, " 60");
    if (entry_.bds_mask & kBdsFlag44) p = put_str(p, " 44");
    if (entry_.bds_mask & kBdsFlagAcas) p = put_str(p, " ACAS");
    if (entry_.bds_mask & kBdsFlagTc29) p = put_str(p, " T29");
    if (entry_.bds_mask == 0u) p = put_str(p, " --");
    p = put_str(p, " H:");
    put_uint(p, entry_.ehs_hits);
    set_text_cstr(text_bds, buf);

    p = put_str(buf, "ALT:");
    if (entry_.alt_valid) {
        p = put_int(p, entry_.alt_ft);
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " MCP:");
    if (entry_.mcp_valid) {
        p = put_int(p, entry_.mcp_alt_ft);
    } else {
        p = put_str(p, "---");
    }
    if (entry_.fms_valid) {
        p = put_str(p, " F:");
        put_int(p, entry_.fms_alt_ft / 100);
    }
    set_text_cstr(text_ap1, buf);

    p = put_str(buf, "QNH:");
    if (entry_.qnh_valid) {
        p = put_fixed1(p, entry_.qnh_x10);
        p = put_str(p, "hPa");
    } else {
        p = put_str(p, "------");
    }
    p = put_str(p, " SHDG:");
    if (entry_.sel_hdg_valid) {
        p = put_uint(p, entry_.sel_hdg_deg, 3u, '0');
    } else {
        put_str(p, "---");
    }
    set_text_cstr(text_ap2, buf);

    p = put_str(buf, "MD:");
    if (entry_.ap_modes_valid) {
        if (entry_.ap_modes & kApModeAp) p = put_str(p, " AP");
        if (entry_.ap_modes & kApModeVnav) p = put_str(p, " VN");
        if (entry_.ap_modes & kApModeLnav) p = put_str(p, " LN");
        if (entry_.ap_modes & kApModeAltHold) p = put_str(p, " ALT");
        if (entry_.ap_modes & kApModeApp) p = put_str(p, " APP");
        if (entry_.ap_modes & kApModeTcas) p = put_str(p, " TCAS");
        if (entry_.ap_modes == 0u) p = put_str(p, " OFF");
    } else {
        p = put_str(p, " ---");
    }
    if (entry_.target_src < 4u && (entry_.bds_mask & kBdsFlag40) != 0u) {
        p = put_str(p, " S:");
        put_str(p, kSrcNames[entry_.target_src]);
    }
    set_text_cstr(text_ap3, buf);

    p = put_str(buf, "GS:");
    if (entry_.gs_valid || entry_.adsb_vel_valid) {
        p = put_uint(p, entry_.gs_valid ? entry_.gs_kt : entry_.adsb_gs_kt);
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " TAS:");
    if (entry_.tas_valid) {
        p = put_uint(p, entry_.tas_kt);
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " IAS:");
    if (entry_.ias_valid) {
        p = put_uint(p, entry_.ias_kt);
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " M");
    if (entry_.mach_valid) {
        p = put_uint(p, entry_.mach_x1000 / 1000u);
        *p++ = '.';
        put_uint(p, (entry_.mach_x1000 % 1000u) / 10u, 2u, '0');
    } else {
        put_str(p, "-.--");
    }
    set_text_cstr(text_kin1, buf);

    p = put_str(buf, "TK:");
    if (entry_.trk_valid || entry_.adsb_vel_valid) {
        const uint16_t tk = entry_.trk_valid ? entry_.trk_x10 : entry_.adsb_trk_x10;
        p = put_uint(p, (tk + 5u) / 10u, 3u, '0');
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " HD:");
    if (entry_.hdg_valid) {
        p = put_uint(p, (entry_.hdg_x10 + 5u) / 10u, 3u, '0');
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " R:");
    if (entry_.roll_valid) {
        p = put_fixed1(p, entry_.roll_x10, true);
    } else {
        p = put_str(p, "--");
    }
    p = put_str(p, " VR:");
    if (entry_.baro_vr_valid || entry_.inert_vr_valid || entry_.adsb_vel_valid) {
        const int16_t vr = entry_.baro_vr_valid ? entry_.baro_vr_fpm : (entry_.inert_vr_valid ? entry_.inert_vr_fpm : entry_.adsb_vr_fpm);
        put_int(p, vr, 0u, true);
    } else {
        put_str(p, "---");
    }
    set_text_cstr(text_kin2, buf);

    p = put_str(buf, "OAT:");
    if (entry_.oat_valid) {
        p = put_fixed1(p, entry_.oat_x10);
        p = put_str(p, "C");
        if (entry_.alt_valid) {
            p = put_str(p, " (ISA");
            p = put_fixed1(p, entry_.isa_dev_x10, true);
            *p++ = ')';
        }
        p = put_str(p, (entry_.oat_src == kWxSrcBds44) ? " [B44]" : " [EHS]");
    } else {
        put_str(p, "waiting BDS50+60");
    }
    set_text_cstr(text_wx1, buf);

    p = put_str(buf, "WIND:");
    if (entry_.wind_valid) {
        p = put_uint(p, entry_.wind_dir_deg, 3u, '0');
        p = put_str(p, "d / ");
        p = put_uint(p, entry_.wind_spd_kt);
        p = put_str(p, "kt");
        p = put_str(p, (entry_.wind_src == kWxSrcBds44) ? " [B44]" : " [EHS]");
    } else {
        put_str(p, "---d / --kt");
    }
    set_text_cstr(text_wx2, buf);

    p = buf;
    *p = '\0';
    if (entry_.static_p_valid) {
        p = put_str(p, "P:");
        p = put_uint(p, entry_.static_p_hpa);
        p = put_str(p, "hPa ");
    }
    if (entry_.turb_valid) {
        p = put_str(p, "TURB:");
        p = put_str(p, kTurbNames[entry_.turb_lvl & 3u]);
        *p++ = ' ';
    }
    if (entry_.hum_valid) {
        p = put_str(p, "HUM:");
        p = put_uint(p, entry_.hum_pct);
        *p++ = '%';
        *p = '\0';
    }
    if (buf[0] == '\0') {
        put_str(buf, "Age:");
        p = buf + 4u;
        p = put_uint(p, entry_.age_sec);
        p = put_str(p, "s  Hits:");
        put_uint(p, entry_.hits);
    }
    set_text_cstr(text_wx3, buf);

    if (entry_.acas_ra_active()) {
        text_acas.set_style(Theme::getInstance()->fg_red);
        p = put_str(buf, "RA:");
        const uint16_t ara = entry_.acas_ara;
        if (ara & 0x2000u) {
            if (ara & 0x0080u) {
                p = put_str(p, (ara & 0x0800u) ? "DESC" : "CLMB");
            } else {
                p = put_str(p, (ara & 0x0800u) ? "!CLM" : "!DSC");
            }
            if (ara & 0x0400u) p = put_str(p, "+");
            if (ara & 0x0200u) p = put_str(p, " REV");
            if (ara & 0x0100u) p = put_str(p, " X");
        } else if (ara != 0u) {
            p = put_str(p, "MULTI");
        } else {
            p = put_str(p, "ACT");
        }
        if (entry_.acas_rac & 0x08u) p = put_str(p, " !BLW");
        if (entry_.acas_rac & 0x04u) p = put_str(p, " !ABV");
        if (entry_.acas_tti == 1u && entry_.acas_threat_icao != 0u) {
            p = put_str(p, " T:");
            put_hex24(p, entry_.acas_threat_icao);
        } else if (entry_.acas_tti == 2u) {
            p = put_str(p, " R:");
            p = put_fixed1(p, entry_.acas_threat_rng_x10);
            p = put_str(p, " B:");
            put_uint(p, entry_.acas_threat_brg);
        }
    } else if (entry_.acas_ra_seen && entry_.acas_rat) {
        text_acas.set_style(Theme::getInstance()->fg_yellow);
        p = put_str(buf, "ACAS RA: CLEAR");
        if (entry_.acas_tti == 1u && entry_.acas_threat_icao != 0u) {
            p = put_str(p, " T:");
            put_hex24(p, entry_.acas_threat_icao);
        }
    } else if (entry_.acas_sl_valid) {
        text_acas.set_style(Theme::getInstance()->fg_cyan);
        p = put_str(buf, "ACAS SL:");
        p = put_uint(p, entry_.acas_sl);
        p = put_str(p, " ");
        if (entry_.acas_sl == 0u || entry_.acas_ri == 0u) {
            put_str(p, "STBY");
        } else if (entry_.acas_ri == 2u) {
            put_str(p, "TA-ONLY");
        } else if (entry_.acas_ri == 3u) {
            put_str(p, "V-RA");
        } else if (entry_.acas_ri == 4u) {
            put_str(p, "VH-RA");
        } else {
            p = put_str(p, "RI:");
            put_uint(p, entry_.acas_ri);
        }
    } else {
        text_acas.set_style(Theme::getInstance()->fg_medium);
        put_str(buf, (entry_.ap_modes & kApModeTcas) ? "ACAS: TCAS OP" : "ACAS: ---");
    }
    set_text_cstr(text_acas, buf);
}

EhsWxProfileView::EhsWxProfileView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_title,
        &text_qnh,
        &text_cols,
        &text_row0,
        &text_row1,
        &text_row2,
        &text_row3,
        &text_row4,
        &text_row5,
        &text_note,
        &button_back,
    });

    text_title.set_style(Theme::getInstance()->fg_cyan);
    text_qnh.set_style(Theme::getInstance()->fg_yellow);
    text_cols.set_style(Theme::getInstance()->fg_medium);
    text_note.set_style(Theme::getInstance()->fg_medium);

    button_back.on_select = [this](Button&) {
        if (on_close) {
            on_close();
        }
    };
}

void EhsWxProfileView::focus() {
    button_back.focus();
}

void EhsWxProfileView::paint(Painter& painter) {
    painter.fill_rectangle(screen_rect(), style().background);
}

void EhsWxProfileView::update_profile(const EhsEntries& entries) {
    for (size_t i = 0u; i < kNumLayers; ++i) {
        layers_[i] = WxLayerSummary{};
    }
    uint32_t qnh_sum = 0u;
    sfc_qnh_cnt_ = 0u;
    wx_ac_cnt_ = 0u;

    for (const auto& ac : entries) {
        if (ac.age_sec > 90u) {
            continue;
        }
        if (ac.qnh_valid && (!ac.alt_valid || ac.alt_ft < 12000)) {
            qnh_sum += ac.qnh_x10;
            ++sfc_qnh_cnt_;
        }
        if (!ac.alt_valid || (!ac.oat_valid && !ac.wind_valid)) {
            continue;
        }
        ++wx_ac_cnt_;
        WxLayerSummary& lay = layers_[alt_to_layer(ac.alt_ft)];
        if (ac.oat_valid) {
            lay.oat_sum_x10 += ac.oat_x10;
            lay.isa_sum_x10 += ac.isa_dev_x10;
            ++lay.oat_cnt;
        }
        if (ac.wind_valid) {
            const int32_t dir_x10 = static_cast<int32_t>(ac.wind_dir_deg) * 10;
            lay.wn_sum += (static_cast<int32_t>(ac.wind_spd_kt) * cos_deg_q14(dir_x10)) >> 10;
            lay.we_sum += (static_cast<int32_t>(ac.wind_spd_kt) * sin_deg_q14(dir_x10)) >> 10;
            ++lay.wind_cnt;
        }
    }

    sfc_qnh_x10_ = (sfc_qnh_cnt_ > 0u) ? static_cast<uint16_t>(qnh_sum / sfc_qnh_cnt_) : 0u;

    char buf[36];
    char* p = put_str(buf, "SFC QNH: ");
    if (sfc_qnh_cnt_ > 0u) {
        p = put_fixed1(p, sfc_qnh_x10_);
        p = put_str(p, " hPa (");
        p = put_uint(p, sfc_qnh_cnt_);
        p = put_str(p, ")");
    } else {
        p = put_str(p, "----.- hPa");
    }
    p = put_str(p, "  WX:");
    put_uint(p, wx_ac_cnt_);
    set_text_cstr(text_qnh, buf);

    Text* const rows[kNumLayers] = {
        &text_row0, &text_row1, &text_row2,
        &text_row3, &text_row4, &text_row5};

    for (size_t i = 0u; i < kNumLayers; ++i) {
        WxLayerSummary& lay = layers_[i];
        p = put_str(buf, kLayerLabels[i]);
        *p++ = ' ';
        if (lay.oat_cnt > 0u) {
            lay.mean_oat_x10 = static_cast<int16_t>(lay.oat_sum_x10 / static_cast<int32_t>(lay.oat_cnt));
            lay.mean_isa_x10 = static_cast<int16_t>(lay.isa_sum_x10 / static_cast<int32_t>(lay.oat_cnt));
            p = put_int(p, (lay.mean_oat_x10 + (lay.mean_oat_x10 >= 0 ? 5 : -5)) / 10, 3u);
            p = put_str(p, "C ");
            p = put_int(p, (lay.mean_isa_x10 + (lay.mean_isa_x10 >= 0 ? 5 : -5)) / 10, 3u, true);
            *p++ = ' ';
        } else {
            p = put_str(p, " --  --- ");
        }
        if (lay.wind_cnt > 0u) {
            const int32_t mn = lay.wn_sum / static_cast<int32_t>(lay.wind_cnt);
            const int32_t me = lay.we_sum / static_cast<int32_t>(lay.wind_cnt);
            lay.mean_wind_spd = static_cast<uint16_t>((isqrt32(static_cast<uint32_t>(mn * mn + me * me)) + 8u) >> 4);
            lay.mean_wind_dir = (lay.mean_wind_spd > 0u) ? atan2_deg(me, mn) : 0u;
            p = put_uint(p, lay.mean_wind_dir, 3u, '0');
            *p++ = '/';
            p = put_uint(p, lay.mean_wind_spd, 3u);
            *p++ = ' ';
        } else {
            p = put_str(p, "---/--  ");
        }
        const uint16_t n = (lay.oat_cnt > lay.wind_cnt) ? lay.oat_cnt : lay.wind_cnt;
        put_uint(p, n, 2u);
        set_text_cstr(*rows[i], buf);
    }
}

EhsRxView::EhsRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_adsb_rx);

    add_children({
        &field_lna,
        &field_vga,
        &field_rf_amp,
        &rssi,
        &status_frame,
        &status_ehs,
        &text_stats,
        &lbl_mv,
        &field_magvar,
        &field_sort,
        &button_wx,
        &button_log,
        &button_clear,
        &recent_entries_view_,
        &detail_view_,
        &wx_view_,
    });

    detail_view_.hidden(true);
    wx_view_.hidden(true);

    text_stats.set_style(Theme::getInstance()->fg_cyan);
    lbl_mv.set_style(Theme::getInstance()->fg_medium);

    if (mag_var_deg_ < -30 || mag_var_deg_ > 30) mag_var_deg_ = 5;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_magvar.set_value(mag_var_deg_);
    field_sort.set_selected_index(sort_idx_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    if (!settings_.loaded()) {
        field_rf_amp.set_value(1);
    }

    field_magvar.on_change = [this](int32_t v) {
        mag_var_deg_ = v;
        for (auto& ac : entries_) {
            recompute_derived_weather(ac, static_cast<int8_t>(mag_var_deg_));
        }
        if (sub_view_ == SubView::WxProfile) {
            wx_view_.update_profile(entries_);
        }
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    button_wx.on_select = [this](Button&) {
        show_wx_profile();
    };

    button_log.on_select = [this](Button&) {
        logging_enabled_ = !logging_enabled_;
        set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");
    };

    button_clear.on_select = [this](Button&) {
        entries_.clear();
        total_ehs_ = 0u;
        recent_entries_view_.set_dirty();
        update_stats_text();
    };

    recent_entries_view_.on_select = [this](const EhsAircraft& ac) {
        show_detail(ac);
    };

    detail_view_.on_close = [this]() {
        show_list();
    };

    detail_view_.on_log_entry = [this](const EhsAircraft& ac) {
        log_aircraft_csv(ac);
    };

    wx_view_.on_close = [this]() {
        show_list();
    };

    receiver_model.enable();
    baseband::set_adsb();
    update_stats_text();

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

EhsRxView::~EhsRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void EhsRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect sub_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(sub_rect);
    wx_view_.set_parent_rect(sub_rect);
}

void EhsRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (sub_view_ != SubView::List) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void EhsRxView::focus() {
    if (sub_view_ == SubView::Detail) {
        detail_view_.focus();
    } else if (sub_view_ == SubView::WxProfile) {
        wx_view_.focus();
    } else {
        field_vga.focus();
    }
}

void EhsRxView::on_frame(const ADSBFrameMessage* msg) {
    auto frame = msg->frame;
    status_frame.toggle();

    const uint8_t df = frame.get_DF();
    const uint32_t crc = frame.check_CRC();
    uint32_t icao = 0u;

    if (df == 17u || df == 18u || df == 11u) {
        if (crc != 0u) {
            return;
        }
        icao = frame.get_ICAO_address();
        if (icao == 0u || icao == 0xFFFFFFu) {
            return;
        }
    } else if (df == 20u || df == 21u || df == 0u || df == 16u) {
        if (crc == 0u || crc == 0xFFFFFFu) {
            return;
        }
        if (find(entries_, crc) == entries_.end()) {
            return;
        }
        icao = crc;
    } else {
        return;
    }

    auto it = find(entries_, icao);
    if (it == entries_.end()) {
        entries_.emplace_front(icao);
        truncate_entries(entries_, kMaxAircraft);
        it = entries_.begin();
    }

    EhsAircraft& ac = *it;
    if (ac.hits < 65535u) ++ac.hits;
    ac.age_sec = 0u;
    ac.amp = (ac.hits <= 1u) ? msg->amp : ((ac.amp * 7u + msg->amp) >> 3);

    const uint8_t* raw = frame.get_raw_data();
    const int8_t mv = static_cast<int8_t>(mag_var_deg_);
    bool got_ehs = false;

    if (df == 17u || df == 18u) {
        const uint8_t tc = static_cast<uint8_t>(raw[4] >> 3);
        const bool ok = decode_adsb_frame(raw, ac, mv);
        if (ok && (tc == 29u || tc == 28u)) {
            got_ehs = true;
        }
    } else if (df == 20u || df == 21u) {
        got_ehs = decode_commb_frame(raw, df, ac, mv);
    } else if (df == 0u || df == 16u) {
        got_ehs = decode_acas_frame(raw, df, ac);
    }

    if (got_ehs) {
        ++total_ehs_;
        status_ehs.toggle();
        if (logging_enabled_ && (ac.ehs_hits == 1u || (ac.ehs_hits % 8u) == 0u)) {
            log_aircraft_csv(ac);
        }
    }
}

void EhsRxView::on_tick_second() {
    status_frame.reset();
    status_ehs.reset();

    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->age_sec < 60000u) ++it->age_sec;
        if (it->bds50_age < 999u) ++it->bds50_age;
        if (it->bds60_age < 999u) ++it->bds60_age;
        if (it->age_sec >= kExpireSec && it->icao != detail_icao_) {
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }

    ++tick_div_;
    if (sub_view_ == SubView::Detail) {
        auto it = find(entries_, detail_icao_);
        if (it != entries_.end()) {
            detail_view_.set_entry(*it);
        }
    } else if (sub_view_ == SubView::WxProfile) {
        wx_view_.update_profile(entries_);
    } else {
        if ((tick_div_ & 1u) == 0u) {
            sort_entries();
        } else {
            recent_entries_view_.set_dirty();
        }
        update_stats_text();
    }
}

void EhsRxView::update_stats_text() {
    if (sub_view_ != SubView::List) {
        return;
    }
    uint16_t ehs_ac = 0u;
    uint16_t wx_ac = 0u;
    uint16_t ra_ac = 0u;
    for (const auto& ac : entries_) {
        if (ac.ehs_hits > 0u) ++ehs_ac;
        if (ac.oat_valid || ac.wind_valid) ++wx_ac;
        if (ac.acas_ra_active()) ++ra_ac;
    }
    char buf[32];
    char* p = put_str(buf, "AC:");
    p = put_uint(p, static_cast<uint32_t>(entries_.size()));
    if (ra_ac > 0u) {
        p = put_str(p, " RA:");
        p = put_uint(p, ra_ac);
        p = put_str(p, " WX:");
        put_uint(p, wx_ac);
        text_stats.set_style(Theme::getInstance()->fg_red);
    } else {
        p = put_str(p, " EHS:");
        p = put_uint(p, ehs_ac);
        p = put_str(p, " WX:");
        put_uint(p, wx_ac);
        text_stats.set_style(Theme::getInstance()->fg_cyan);
    }
    if (std::strcmp(buf, last_stats_buf_) != 0) {
        std::strcpy(last_stats_buf_, buf);
        set_text_cstr(text_stats, buf);
    }
}

void EhsRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(entries_, [](const EhsAircraft& e) { return e.alt_valid ? e.alt_ft : -9999; }, false);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(entries_, [](const EhsAircraft& e) { return e.age_sec; }, true);
    } else {
        entries_.sort([](const EhsAircraft& a, const EhsAircraft& b) {
            const uint8_t ra = a.acas_ra_active() ? 3u : ((a.oat_valid || a.wind_valid) ? 2u : (a.ehs_hits > 0u ? 1u : 0u));
            const uint8_t rb = b.acas_ra_active() ? 3u : ((b.oat_valid || b.wind_valid) ? 2u : (b.ehs_hits > 0u ? 1u : 0u));
            if (ra != rb) return ra > rb;
            return a.age_sec < b.age_sec;
        });
    }
    if (sub_view_ == SubView::List) {
        recent_entries_view_.set_dirty();
    }
}

void EhsRxView::log_aircraft_csv(const EhsAircraft& ac) {
    ensure_directory(logs_dir);
    const auto path = logs_dir / u"EHS_WX.CSV";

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
        static constexpr char kHdr[] =
            "timestamp,icao,callsign,alt_ft,mcp_ft,qnh_hpa,gs_kt,tas_kt,ias_kt,mach,hdg,trk,roll,vr_fpm,oat_c,wind_dir,wind_kt,src,acas_sl,acas_ara,acas_thr\r\n";
        f.write(kHdr, sizeof(kHdr) - 1u);
    }

    const auto dt = rtc_time::now();
    char row[192];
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
    p = put_hex24(p, ac.icao);
    *p++ = ',';
    p = put_str(p, ac.callsign);
    *p++ = ',';
    if (ac.alt_valid) p = put_int(p, ac.alt_ft);
    *p++ = ',';
    if (ac.mcp_valid) p = put_int(p, ac.mcp_alt_ft);
    *p++ = ',';
    if (ac.qnh_valid) p = put_fixed1(p, ac.qnh_x10);
    *p++ = ',';
    if (ac.gs_valid || ac.adsb_vel_valid) p = put_uint(p, ac.gs_valid ? ac.gs_kt : ac.adsb_gs_kt);
    *p++ = ',';
    if (ac.tas_valid) p = put_uint(p, ac.tas_kt);
    *p++ = ',';
    if (ac.ias_valid) p = put_uint(p, ac.ias_kt);
    *p++ = ',';
    if (ac.mach_valid) {
        p = put_uint(p, ac.mach_x1000 / 1000u);
        *p++ = '.';
        p = put_uint(p, ac.mach_x1000 % 1000u, 3u, '0');
    }
    *p++ = ',';
    if (ac.hdg_valid) p = put_fixed1(p, ac.hdg_x10);
    *p++ = ',';
    if (ac.trk_valid) p = put_fixed1(p, ac.trk_x10);
    *p++ = ',';
    if (ac.roll_valid) p = put_fixed1(p, ac.roll_x10);
    *p++ = ',';
    if (ac.baro_vr_valid || ac.inert_vr_valid) p = put_int(p, ac.baro_vr_valid ? ac.baro_vr_fpm : ac.inert_vr_fpm);
    *p++ = ',';
    if (ac.oat_valid) p = put_fixed1(p, ac.oat_x10);
    *p++ = ',';
    if (ac.wind_valid) p = put_uint(p, ac.wind_dir_deg);
    *p++ = ',';
    if (ac.wind_valid) p = put_uint(p, ac.wind_spd_kt);
    *p++ = ',';
    p = put_str(p, (ac.oat_src == kWxSrcBds44 || ac.wind_src == kWxSrcBds44) ? "B44" : ((ac.oat_valid || ac.wind_valid) ? "EHS" : ""));
    *p++ = ',';
    if (ac.acas_sl_valid) p = put_uint(p, ac.acas_sl);
    *p++ = ',';
    if (ac.acas_ra_seen) p = put_uint(p, ac.acas_ara);
    *p++ = ',';
    if (ac.acas_ra_seen && ac.acas_tti == 1u && ac.acas_threat_icao != 0u) p = put_hex24(p, ac.acas_threat_icao);
    *p++ = '\r';
    *p++ = '\n';

    f.write(row, static_cast<size_t>(p - row));
}

void EhsRxView::set_list_hidden(bool hide) {
    Widget* const widgets[] = {
        &text_stats,
        &lbl_mv,
        &field_magvar,
        &field_sort,
        &button_wx,
        &button_log,
        &button_clear,
        &recent_entries_view_,
    };
    for (auto* w : widgets) {
        w->hidden(hide);
    }
}

void EhsRxView::show_list() {
    sub_view_ = SubView::List;
    detail_icao_ = EhsAircraft::invalid_key;
    detail_view_.hidden(true);
    wx_view_.hidden(true);
    set_list_hidden(false);
    last_stats_buf_[0] = '\0';
    update_stats_text();
    set_dirty();
    recent_entries_view_.set_dirty();
    recent_entries_view_.focus();
}

void EhsRxView::show_detail(const EhsAircraft& ac) {
    sub_view_ = SubView::Detail;
    detail_icao_ = ac.icao;
    set_list_hidden(true);
    wx_view_.hidden(true);
    detail_view_.set_entry(ac);
    detail_view_.hidden(false);
    detail_view_.set_dirty();
    detail_view_.focus();
}

void EhsRxView::show_wx_profile() {
    sub_view_ = SubView::WxProfile;
    detail_icao_ = EhsAircraft::invalid_key;
    set_list_hidden(true);
    detail_view_.hidden(true);
    wx_view_.update_profile(entries_);
    wx_view_.hidden(false);
    wx_view_.set_dirty();
    wx_view_.focus();
}

}  // namespace ui::external_app::ehs_rx

namespace ui {

template <>
void RecentEntriesTable<ui::external_app::ehs_rx::EhsEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    (void)columns;
    using namespace ui::external_app::ehs_rx;

    char line[36];
    std::memset(line, ' ', 30u);
    line[30] = '\0';

    if (entry.callsign[0] != '\0') {
        size_t len = std::strlen(entry.callsign);
        if (len > 7u) len = 7u;
        std::memcpy(line, entry.callsign, len);
    } else {
        put_hex24(line, entry.icao);
        line[6] = ' ';
    }
    line[7] = ' ';

    if (entry.alt_valid) {
        int32_t fl = entry.alt_ft / 100;
        if (fl < 0) fl = 0;
        if (fl > 999) fl = 999;
        put_uint(line + 8u, static_cast<uint32_t>(fl), 3u, '0');
    } else {
        std::memcpy(line + 8u, "---", 3u);
    }
    line[11] = ' ';

    if (entry.mcp_valid) {
        int32_t mfl = entry.mcp_alt_ft / 100;
        if (mfl < 0) mfl = 0;
        if (mfl > 999) mfl = 999;
        put_uint(line + 12u, static_cast<uint32_t>(mfl), 3u, '0');
    } else {
        std::memcpy(line + 12u, "---", 3u);
    }
    line[15] = ' ';

    if (entry.oat_valid) {
        const int32_t deg = (entry.oat_x10 + (entry.oat_x10 >= 0 ? 5 : -5)) / 10;
        put_int(line + 16u, deg, 3u);
        line[19] = 'C';
    } else {
        std::memcpy(line + 16u, " -- ", 4u);
    }
    line[20] = ' ';

    if (entry.wind_valid) {
        put_uint(line + 21u, entry.wind_dir_deg, 3u, '0');
        if (entry.wind_spd_kt < 100u) {
            line[24] = '/';
            put_uint(line + 25u, entry.wind_spd_kt, 2u, '0');
        } else {
            put_uint(line + 24u, entry.wind_spd_kt, 3u);
        }
    } else {
        std::memcpy(line + 21u, "---/--", 6u);
    }
    line[27] = ' ';

    if (entry.age_sec < 100u) {
        put_uint(line + 28u, entry.age_sec, 2u);
    } else {
        std::memcpy(line + 28u, "99", 2u);
    }
    line[30] = '\0';

    Color fg = style.foreground;
    if (entry.acas_ra_active()) {
        fg = Theme::getInstance()->fg_red->foreground;
    } else if (entry.age_sec > 30u) {
        fg = Theme::getInstance()->fg_medium->foreground;
    } else if (entry.oat_valid || entry.wind_valid) {
        fg = Theme::getInstance()->fg_green->foreground;
    } else if (entry.ehs_hits > 0u) {
        fg = Theme::getInstance()->fg_cyan->foreground;
    }
    const Style row_style{style.font, style.background, fg};

    painter.draw_string(target_rect.location(), row_style, line);
}

}  // namespace ui
