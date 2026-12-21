#include "ui_antplus_rx.hpp"

#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::antplus_rx {

namespace {

constexpr uint8_t kPresetCount = 4u;

constexpr uint32_t kPresetFreqs[kPresetCount] = {
    2457000000u,
    2450000000u,
    2466000000u,
    2478000000u,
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

char* put_int(char* p, int32_t v, size_t width = 0u, bool show_plus = false) {
    char tmp[14];
    char* q = tmp;
    if (v < 0) {
        *q++ = '-';
        v = -v;
    } else if (show_plus) {
        *q++ = '+';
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

inline uint16_t le16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[1]) << 8) | p[0]);
}

struct DevTypeName {
    uint8_t id;
    char name[5];
};

constexpr DevTypeName kDevTypeNames[] = {
    {antplus::kDevHrm, "HRM "},
    {antplus::kDevPower, "PWR "},
    {antplus::kDevBikeSpdCad, "BSC "},
    {antplus::kDevBikeCad, "CAD "},
    {antplus::kDevBikeSpd, "SPD "},
    {antplus::kDevStride, "SDM "},
    {antplus::kDevEnv, "ENV "},
    {antplus::kDevFec, "FEC "},
    {antplus::kDevRadar, "RDR "},
    {antplus::kDevBikeLight, "LGT "},
    {antplus::kDevShifting, "SHF "},
    {antplus::kDevWeight, "WGT "},
    {antplus::kDevLev, "LEV "},
    {antplus::kDevMuscleO2, "MO2 "},
    {antplus::kDevControl, "CTL "},
};

struct MfrName {
    uint16_t id;
    char name[11];
};

constexpr MfrName kMfrNames[] = {
    {1u, "Garmin"},
    {15u, "Dynastream"},
    {23u, "Suunto"},
    {32u, "Wahoo"},
    {69u, "Stages"},
    {89u, "Tacx"},
    {107u, "Magene"},
    {123u, "Polar"},
    {260u, "Zwift"},
    {263u, "Favero"},
};

constexpr char kBattStatusNames[6][5] = {
    "--",
    "New",
    "Good",
    "OK",
    "Low",
    "Crit",
};

const char* dev_type_short(uint8_t dt) {
    for (const auto& entry : kDevTypeNames) {
        if (entry.id == dt) {
            return entry.name;
        }
    }
    return "ANT ";
}

const char* mfr_name(uint16_t id) {
    for (const auto& entry : kMfrNames) {
        if (entry.id == id) {
            return entry.name;
        }
    }
    return "MFR";
}

const char* batt_status_name(uint8_t s) {
    return (s <= 5u) ? kBattStatusNames[s] : kBattStatusNames[0];
}

void parse_common_pages(AntSensorEntry& e, const uint8_t* d) {
    const uint8_t page = d[0];
    if (page == 80u) {
        e.mfr_id = le16(d + 4u);
        e.model_num = le16(d + 6u);
    } else if (page == 82u) {
        const uint8_t frac = d[6];
        const uint8_t coarse = static_cast<uint8_t>(d[7] & 0x0Fu);
        e.batt_status = static_cast<uint8_t>((d[7] >> 4) & 0x07u);
        if (coarse != 0x0Fu) {
            e.batt_mv = static_cast<uint16_t>(coarse * 1000u + (static_cast<uint32_t>(frac) * 1000u) / 256u);
        }
    }
}

void update_speed_from_delta(AntSensorEntry& e, uint16_t t1024, uint16_t rev) {
    if (e.has_prev_spd) {
        const uint16_t dt = static_cast<uint16_t>(t1024 - e.prev_spd_time);
        const uint16_t dr = static_cast<uint16_t>(rev - e.prev_spd_rev);
        if (dt > 0u && dr > 0u && dr < 64u) {
            const uint32_t kmh_x10 = (static_cast<uint32_t>(dr) * 77260u) / dt;
            e.speed_x10_kmh = static_cast<uint16_t>((kmh_x10 > 999u) ? 999u : kmh_x10);
        }
    }
    e.prev_spd_time = t1024;
    e.prev_spd_rev = rev;
    e.has_prev_spd = true;
}

void update_cadence_from_delta(AntSensorEntry& e, uint16_t t1024, uint16_t rev) {
    if (e.has_prev_cad) {
        const uint16_t dt = static_cast<uint16_t>(t1024 - e.prev_cad_time);
        const uint16_t dr = static_cast<uint16_t>(rev - e.prev_cad_rev);
        if (dt > 0u && dr > 0u && dr < 32u) {
            const uint32_t rpm = (static_cast<uint32_t>(dr) * 61440u) / dt;
            e.cadence_rpm = static_cast<uint8_t>((rpm > 250u) ? 250u : rpm);
        }
    }
    e.prev_cad_time = t1024;
    e.prev_cad_rev = rev;
    e.has_prev_cad = true;
}

void parse_ant_payload(AntSensorEntry& e, const uint8_t* d) {
    const uint8_t page = static_cast<uint8_t>(d[0] & 0x7Fu);
    e.last_page = page;
    std::memcpy(e.last_data, d, 8u);

    if (e.device_type == antplus::kDevHrm) {
        const uint16_t beat_time = le16(d + 4u);
        e.hr_beats = d[6];
        e.hr_bpm = d[7];
        if (page == 4u) {
            const uint16_t prev_t = le16(d + 2u);
            const uint16_t dt = static_cast<uint16_t>(beat_time - prev_t);
            if (dt > 0u && dt < 4096u) {
                e.hr_rr_ms = static_cast<uint16_t>((static_cast<uint32_t>(dt) * 1000u) >> 10);
            }
        } else if (e.has_prev_beat && beat_time != e.prev_beat_time) {
            const uint16_t dt = static_cast<uint16_t>(beat_time - e.prev_beat_time);
            if (dt > 100u && dt < 4096u) {
                e.hr_rr_ms = static_cast<uint16_t>((static_cast<uint32_t>(dt) * 1000u) >> 10);
            }
        }
        e.prev_beat_time = beat_time;
        e.has_prev_beat = true;
        if (page == 2u) {
            e.mfr_id = d[1];
        } else if (page == 7u) {
            if (d[1] <= 100u) {
                e.batt_pct = d[1];
            }
            const uint8_t coarse = static_cast<uint8_t>(d[3] & 0x0Fu);
            e.batt_status = static_cast<uint8_t>((d[3] >> 4) & 0x07u);
            if (coarse != 0x0Fu) {
                e.batt_mv = static_cast<uint16_t>(coarse * 1000u + (static_cast<uint32_t>(d[2]) * 1000u) / 256u);
            }
        }
        return;
    }

    parse_common_pages(e, d);

    if (e.device_type == antplus::kDevPower) {
        if (d[0] == 0x10u) {
            e.pedal_bal = d[2];
            e.cadence_rpm = d[3];
            e.power_w = le16(d + 6u);
        }
    } else if (e.device_type == antplus::kDevBikeSpdCad) {
        update_cadence_from_delta(e, le16(d), le16(d + 2u));
        update_speed_from_delta(e, le16(d + 4u), le16(d + 6u));
    } else if (e.device_type == antplus::kDevBikeCad) {
        update_cadence_from_delta(e, le16(d + 4u), le16(d + 6u));
    } else if (e.device_type == antplus::kDevBikeSpd) {
        update_speed_from_delta(e, le16(d + 4u), le16(d + 6u));
    } else if (e.device_type == antplus::kDevStride) {
        if (d[0] == 1u || d[0] == 2u) {
            const uint32_t ms_x256 = (static_cast<uint32_t>(d[4] & 0x0Fu) << 8) | d[5];
            e.speed_x10_kmh = static_cast<uint16_t>((ms_x256 * 36u) >> 8);
            if (d[0] == 2u) {
                e.cadence_rpm = d[3];
            }
        }
    } else if (e.device_type == antplus::kDevEnv) {
        if (d[0] == 1u) {
            int32_t lo = static_cast<int32_t>(d[3] | ((d[4] & 0x0Fu) << 8));
            if (lo >= 2048) lo -= 4096;
            int32_t hi = static_cast<int32_t>((d[4] >> 4) | (static_cast<uint16_t>(d[5]) << 4));
            if (hi >= 2048) hi -= 4096;
            e.temp_lo_x10_c = static_cast<int16_t>(lo);
            e.temp_hi_x10_c = static_cast<int16_t>(hi);
            e.temp_x100_c = static_cast<int16_t>(le16(d + 6u));
            e.has_temp = true;
        }
    } else if (e.device_type == antplus::kDevRadar) {
        if (d[0] == 0x30u || d[0] == 0x31u) {
            uint8_t tgts = 0u;
            uint8_t max_t = 0u;
            for (uint8_t t = 0u; t < 4u; ++t) {
                const uint8_t th = static_cast<uint8_t>((d[1] >> (t * 2u)) & 0x03u);
                if (th > 0u) {
                    ++tgts;
                    if (th > max_t) max_t = th;
                }
            }
            e.radar_targets = tgts;
            e.radar_threat = max_t;
        }
    } else if (e.device_type == antplus::kDevFec) {
        if (d[0] == 0x10u) {
            const uint16_t spd_mm_s = le16(d + 4u);
            if (spd_mm_s != 0xFFFFu) {
                e.speed_x10_kmh = static_cast<uint16_t>((static_cast<uint32_t>(spd_mm_s) * 36u) / 1000u);
            }
        } else if (d[0] == 0x19u) {
            e.cadence_rpm = d[2];
            e.power_w = static_cast<uint16_t>(d[5] | ((d[6] & 0x0Fu) << 8));
        }
    }
}

char* format_short_value(char* p, const AntSensorEntry& e) {
    char* start = p;
    if (e.device_type == antplus::kDevHrm) {
        p = put_uint(p, e.hr_bpm, 3u);
        p = put_str(p, " BPM");
    } else if (e.device_type == antplus::kDevPower || e.device_type == antplus::kDevFec) {
        p = put_uint(p, e.power_w, 4u);
        *p++ = 'W';
        if (e.cadence_rpm != 0xFFu) {
            *p++ = ' ';
            p = put_uint(p, e.cadence_rpm, 3u);
        }
    } else if (e.device_type == antplus::kDevEnv && e.has_temp) {
        int32_t t10 = e.temp_x100_c / 10;
        if (t10 < 0) {
            *p++ = '-';
            t10 = -t10;
        } else {
            *p++ = '+';
        }
        p = put_uint(p, static_cast<uint32_t>(t10 / 10));
        *p++ = '.';
        p = put_uint(p, static_cast<uint32_t>(t10 % 10));
        *p++ = 'C';
    } else if (e.device_type == antplus::kDevBikeSpdCad) {
        p = put_uint(p, e.speed_x10_kmh / 10u, 2u);
        *p++ = '.';
        p = put_uint(p, e.speed_x10_kmh % 10u);
        *p++ = ' ';
        if (e.cadence_rpm != 0xFFu) {
            p = put_uint(p, e.cadence_rpm, 3u);
        } else {
            p = put_str(p, "---");
        }
    } else if (e.device_type == antplus::kDevBikeCad) {
        if (e.cadence_rpm != 0xFFu) {
            p = put_uint(p, e.cadence_rpm, 3u);
            p = put_str(p, " RPM");
        } else {
            p = put_str(p, "--- RPM");
        }
    } else if (e.device_type == antplus::kDevBikeSpd || e.device_type == antplus::kDevStride) {
        p = put_uint(p, e.speed_x10_kmh / 10u, 2u);
        *p++ = '.';
        p = put_uint(p, e.speed_x10_kmh % 10u);
        p = put_str(p, " km/h");
    } else if (e.device_type == antplus::kDevRadar) {
        p = put_str(p, "TGT:");
        p = put_uint(p, e.radar_targets);
        p = put_str(p, " T");
        p = put_uint(p, e.radar_threat);
    } else {
        p = put_str(p, "P:");
        p = put_hex8(p, e.last_page);
        *p++ = ' ';
        p = put_hex8(p, e.last_data[7]);
    }
    while (p < start + 9) {
        *p++ = ' ';
    }
    *p = '\0';
    return start + 9;
}

}

void AntSignalBar::set_db(int8_t db) {
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    const int8_t prev = level_db_;
    const int8_t prev_pk = peak_db_;
    level_db_ = db;
    if (db >= peak_db_) {
        peak_db_ = db;
        peak_hold_ = 12u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_db_ > db) {
        --peak_db_;
    }
    if (level_db_ != prev || peak_db_ != prev_pk) {
        set_dirty();
    }
}

void AntSignalBar::reset_peak() {
    level_db_ = -96;
    peak_db_ = -96;
    peak_hold_ = 0u;
    set_dirty();
}

void AntSignalBar::paint(Painter& painter) {
    const auto r = screen_rect();
    painter.draw_rectangle(r, Color::dark_grey());

    const Dim inner_w = r.width() - 2;
    const Dim inner_h = r.height() - 2;
    if (inner_w <= 2 || inner_h <= 0) {
        return;
    }

    int32_t clamped = level_db_;
    if (clamped < -96) clamped = -96;
    if (clamped > 0) clamped = 0;
    const Dim fill_w = static_cast<Dim>(((clamped + 96) * inner_w) / 96);

    Color bar_col = Color::red();
    if (clamped >= -38) {
        bar_col = Color::green();
    } else if (clamped >= -62) {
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

    int32_t pk = peak_db_;
    if (pk < -96) pk = -96;
    if (pk > 0) pk = 0;
    const Dim pk_x = static_cast<Dim>(((pk + 96) * (inner_w - 2)) / 96);
    painter.fill_rectangle({ix + pk_x, iy, 2, inner_h}, Color::white());
}

AntPlusDetailView::AntPlusDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_primary,
        &text_secondary,
        &text_mfr,
        &text_batt,
        &text_rf,
        &text_raw,
        &signal_bar,
        &text_info,
        &button_log,
        &button_back,
    });

    text_hdr.set_style(Theme::getInstance()->fg_cyan);
    text_primary.set_style(Theme::getInstance()->fg_yellow);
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

void AntPlusDetailView::focus() {
    button_back.focus();
}

void AntPlusDetailView::set_entry(const AntSensorEntry& entry, bool reset_bar) {
    entry_ = entry;
    if (reset_bar) {
        signal_bar.reset_peak();
        live_db_ = entry_.max_db;
    }
    signal_bar.set_db(live_db_);
    refresh_fields();
}

void AntPlusDetailView::update_db(int8_t max_db) {
    live_db_ = max_db;
    signal_bar.set_db(max_db);
}

void AntPlusDetailView::refresh_fields() {
    char buf[38];
    const auto& e = entry_;

    char* p = put_str(buf, dev_type_short(e.device_type));
    p = put_str(p, "(");
    p = put_uint(p, e.device_type);
    p = put_str(p, ") ID:");
    p = put_uint(p, e.device_id);
    p = put_str(p, " TT:");
    put_hex8(p, e.trans_type);
    set_text_cstr(text_hdr, buf);

    if (e.device_type == antplus::kDevHrm) {
        p = put_str(buf, "HR: ");
        p = put_uint(p, e.hr_bpm);
        p = put_str(p, " BPM  BEATS:");
        put_uint(p, e.hr_beats);
        set_text_cstr(text_primary, buf);

        p = put_str(buf, "RR: ");
        if (e.hr_rr_ms > 0u) {
            p = put_uint(p, e.hr_rr_ms);
            p = put_str(p, " ms");
        } else {
            p = put_str(p, "---");
        }
        p = put_str(p, "  PAGE:0x");
        put_hex8(p, e.last_page);
        set_text_cstr(text_secondary, buf);
    } else if (e.device_type == antplus::kDevPower || e.device_type == antplus::kDevFec) {
        p = put_str(buf, "PWR: ");
        p = put_uint(p, e.power_w);
        p = put_str(p, " W  CAD:");
        if (e.cadence_rpm != 0xFFu) {
            p = put_uint(p, e.cadence_rpm);
            put_str(p, " RPM");
        } else {
            put_str(p, "---");
        }
        set_text_cstr(text_primary, buf);

        p = put_str(buf, "BAL:");
        if (e.pedal_bal != 0xFFu) {
            p = put_uint(p, e.pedal_bal & 0x7Fu);
            p = put_str(p, (e.pedal_bal & 0x80u) ? "%R" : "%L");
        } else {
            p = put_str(p, "--");
        }
        p = put_str(p, "  SPD:");
        p = put_uint(p, e.speed_x10_kmh / 10u);
        *p++ = '.';
        p = put_uint(p, e.speed_x10_kmh % 10u);
        put_str(p, " km/h");
        set_text_cstr(text_secondary, buf);
    } else if (e.device_type == antplus::kDevEnv && e.has_temp) {
        int32_t t = e.temp_x100_c;
        p = put_str(buf, "TEMP: ");
        if (t < 0) {
            *p++ = '-';
            t = -t;
        } else {
            *p++ = '+';
        }
        p = put_uint(p, static_cast<uint32_t>(t / 100));
        *p++ = '.';
        p = put_uint(p, static_cast<uint32_t>(t % 100), 2u, '0');
        put_str(p, " C");
        set_text_cstr(text_primary, buf);

        p = put_str(buf, "24H LO:");
        p = put_int(p, e.temp_lo_x10_c / 10, 0u, true);
        p = put_str(p, " HI:");
        p = put_int(p, e.temp_hi_x10_c / 10, 0u, true);
        put_str(p, " C");
        set_text_cstr(text_secondary, buf);
    } else if (e.device_type == antplus::kDevRadar) {
        p = put_str(buf, "RADAR TARGETS: ");
        put_uint(p, e.radar_targets);
        set_text_cstr(text_primary, buf);

        p = put_str(buf, "THREAT LEVEL: ");
        p = put_uint(p, e.radar_threat);
        p = put_str(p, "  PG:0x");
        put_hex8(p, e.last_page);
        set_text_cstr(text_secondary, buf);
    } else {
        p = put_str(buf, "SPD:");
        p = put_uint(p, e.speed_x10_kmh / 10u);
        *p++ = '.';
        p = put_uint(p, e.speed_x10_kmh % 10u);
        p = put_str(p, "km/h CAD:");
        if (e.cadence_rpm != 0xFFu) {
            put_uint(p, e.cadence_rpm);
        } else {
            put_str(p, "---");
        }
        set_text_cstr(text_primary, buf);

        p = put_str(buf, "PAGE:0x");
        p = put_hex8(p, e.last_page);
        p = put_str(p, "  HITS:");
        put_uint(p, e.hits);
        set_text_cstr(text_secondary, buf);
    }

    p = put_str(buf, "MFR:");
    if (e.mfr_id > 0u) {
        p = put_str(p, mfr_name(e.mfr_id));
        *p++ = '(';
        p = put_uint(p, e.mfr_id);
        *p++ = ')';
        if (e.model_num > 0u) {
            p = put_str(p, " M:");
            put_uint(p, e.model_num);
        } else {
            *p = '\0';
        }
    } else {
        put_str(p, "---");
    }
    set_text_cstr(text_mfr, buf);

    p = put_str(buf, "BAT:");
    if (e.batt_pct <= 100u) {
        p = put_uint(p, e.batt_pct);
        *p++ = '%';
        *p++ = ' ';
    }
    if (e.batt_mv > 0u) {
        p = put_uint(p, e.batt_mv / 1000u);
        *p++ = '.';
        p = put_uint(p, (e.batt_mv % 1000u) / 10u, 2u, '0');
        p = put_str(p, "V ");
    }
    put_str(p, batt_status_name(e.batt_status));
    set_text_cstr(text_batt, buf);

    const uint32_t mhz = e.freq_hz / 1000000u;
    const uint32_t ch = (mhz >= 2400u) ? (mhz - 2400u) : 0u;
    p = put_uint(buf, mhz);
    p = put_str(p, "MHz CH:");
    p = put_uint(p, ch);
    p = put_str(p, " DB:");
    p = put_int(p, live_db_);
    p = put_str(p, " H:");
    put_uint(p, e.hits);
    set_text_cstr(text_rf, buf);

    p = put_str(buf, "RAW:");
    for (uint8_t i = 0u; i < 8u; ++i) {
        *p++ = ' ';
        p = put_hex8(p, e.last_data[i]);
    }
    set_text_cstr(text_raw, buf);
}

AntPlusRxView::AntPlusRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_antplus_rx);

    add_children({
        &field_chan,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &field_freq,
        &text_rf_ch,
        &button_scan,
        &field_sort,
        &button_log,
        &button_clear,
        &text_cnt,
        &text_status,
        &status_bar,
        &recent_entries_view_,
        &detail_view_,
    });

    detail_view_.hidden(true);

    label_sq.set_style(Theme::getInstance()->fg_medium);
    text_rf_ch.set_style(Theme::getInstance()->fg_medium);
    text_cnt.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_cyan);

    if (chan_idx_ >= kPresetCount) chan_idx_ = 0u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_chan.set_selected_index(chan_idx_, false);
    field_sort.set_selected_index(sort_idx_, false);
    field_squelch.set_value(squelch_db_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    field_chan.on_change = [this](size_t idx, OptionsField::value_t) {
        if (locked_detail_) {
            on_show_list();
        }
        chan_idx_ = static_cast<uint8_t>(idx);
        scanning_ = false;
        set_btn_cstr(button_scan, "Scan");
        tune_freq(kPresetFreqs[chan_idx_]);
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_db_ = static_cast<int8_t>(v);
    };

    field_freq.set_step(1000000);
    field_freq.updated = [this](rf::Frequency f) {
        if (syncing_freq_) {
            return;
        }
        scanning_ = false;
        set_btn_cstr(button_scan, "Scan");
        tune_freq(static_cast<uint32_t>(f));
    };

    button_scan.on_select = [this](Button&) {
        scanning_ = !scanning_;
        set_btn_cstr(button_scan, scanning_ ? "Stop" : "Scan");
        if (scanning_) {
            scan_ch_ = chan_idx_;
            advance_scan();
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
        set_text_cstr(text_cnt, "D:0");
        update_status_bar();
    };

    recent_entries_view_.on_select = [this](const AntSensorEntry& entry) {
        on_show_detail(entry);
    };

    detail_view_.on_close = [this]() {
        on_show_list();
    };

    detail_view_.on_log_entry = [this](const AntSensorEntry& entry) {
        log_sensor_csv(entry);
    };

    receiver_model.set_modulation(ReceiverModel::Mode::WidebandFMAudio);
    receiver_model.set_sampling_rate(antplus::kFs);
    receiver_model.set_baseband_bandwidth(antplus::kBw);
    receiver_model.enable();

    scanning_ = false;
    set_btn_cstr(button_scan, "Scan");
    tune_freq(kPresetFreqs[chan_idx_]);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

AntPlusRxView::~AntPlusRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
}

void AntPlusRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(detail_rect);
}

void AntPlusRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void AntPlusRxView::focus() {
    if (locked_detail_) {
        detail_view_.focus();
    } else {
        field_chan.focus();
    }
}

void AntPlusRxView::configure_baseband(bool reset_sync) {
    const AntPlusRxConfigureMessage msg{tune_gen_, reset_sync};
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

void AntPlusRxView::tune_freq(uint32_t hz) {
    ++tune_gen_;
    cur_freq_hz_ = hz;
    scan_ticks_ = 0u;
    syncing_freq_ = true;
    field_freq.set_value(hz);
    syncing_freq_ = false;
    receiver_model.set_target_frequency(hz);
    configure_baseband(true);
    update_channel_display();
    update_status_bar();
}

void AntPlusRxView::advance_scan() {
    scan_ch_ = static_cast<uint8_t>((scan_ch_ + 1u) % kPresetCount);
    chan_idx_ = scan_ch_;
    field_chan.set_selected_index(chan_idx_, false);
    tune_freq(kPresetFreqs[scan_ch_]);
}

void AntPlusRxView::update_channel_display() {
    char buf[16];
    const uint32_t mhz = cur_freq_hz_ / 1000000u;
    char* p = put_str(buf, "CH:");
    if (mhz >= 2400u && mhz <= 2525u) {
        p = put_uint(p, mhz - 2400u);
        if (mhz == 2457u) {
            put_str(p, " ANT+");
        } else if (mhz == 2450u) {
            put_str(p, " FS");
        }
    } else {
        put_str(p, "--");
    }
    set_text_cstr(text_rf_ch, buf);
}

void AntPlusRxView::update_status_bar() {
    if (locked_detail_) {
        return;
    }
    char buf[28];
    char* p = put_str(buf, scanning_ ? "SC " : "RX ");
    p = put_int(p, live_db_, 3u);
    p = put_str(p, "dB P:");
    put_uint(p, total_pkts_);
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }
}

void AntPlusRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(entries_, [](const AntSensorEntry& e) { return e.max_db; }, false);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(entries_, [](const AntSensorEntry& e) { return e.device_id; }, true);
    } else {
        sortEntriesBy(entries_, [](const AntSensorEntry& e) { return e.age_sec; }, true);
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void AntPlusRxView::log_sensor_csv(const AntSensorEntry& e) {
    ensure_directory(logs_dir);
    const auto path = logs_dir / u"ANTPLUS.CSV";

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
        static constexpr char kHeader[] = "timestamp,freq_mhz,ch,dev_id,dev_type,type_name,trans_type,page,value,db,raw_hex\r\n";
        f.write(kHeader, sizeof(kHeader) - 1u);
    }

    const auto dt = rtc_time::now();
    const uint32_t mhz = e.freq_hz / 1000000u;
    const uint32_t ch = (mhz >= 2400u) ? (mhz - 2400u) : 0u;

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
    p = put_uint(p, mhz);
    *p++ = ',';
    p = put_uint(p, ch);
    *p++ = ',';
    p = put_uint(p, e.device_id);
    *p++ = ',';
    p = put_uint(p, e.device_type);
    *p++ = ',';
    p = put_str(p, dev_type_short(e.device_type));
    *p++ = ',';
    p = put_hex8(p, e.trans_type);
    *p++ = ',';
    p = put_hex8(p, e.last_page);
    *p++ = ',';
    p = format_short_value(p, e);
    *p++ = ',';
    p = put_int(p, e.max_db);
    *p++ = ',';
    for (uint8_t i = 0u; i < 8u; ++i) {
        p = put_hex8(p, e.last_data[i]);
    }
    *p++ = '\r';
    *p++ = '\n';

    f.write(row, static_cast<size_t>(p - row));
}

void AntPlusRxView::on_ant_packet(const antplus::Packet& pkt) {
    ++total_pkts_;
    const auto key = AntSensorEntry::make_key(pkt.device_type, pkt.device_id);
    auto it = find(entries_, key);
    const bool is_new = (it == entries_.end());
    if (is_new) {
        entries_.emplace_front(key);
        truncate_entries(entries_, kMaxSensors);
        it = entries_.begin();
    }

    AntSensorEntry& e = *it;
    e.freq_hz = cur_freq_hz_;
    e.device_id = pkt.device_id;
    e.device_type = pkt.device_type;
    e.trans_type = pkt.trans_type;
    e.max_db = pkt.max_db;
    e.age_sec = 0u;
    if (e.hits < 65535u) ++e.hits;

    parse_ant_payload(e, pkt.data);

    if (logging_enabled_) {
        log_sensor_csv(e);
    }

    if (locked_detail_ && detail_view_.entry().key() == key) {
        detail_view_.set_entry(e, false);
    } else if (!locked_detail_) {
        if (is_new) {
            char cbuf[10];
            char* cp = put_str(cbuf, "D:");
            put_uint(cp, static_cast<uint32_t>(entries_.size()));
            set_text_cstr(text_cnt, cbuf);
        }
        sort_entries();
        update_status_bar();
    }
}

void AntPlusRxView::on_channel_stats(const ChannelStatistics& stats) {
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
    if (scan_ticks_ >= 15u) {
        advance_scan();
    }
}

void AntPlusRxView::on_tick_second() {
    for (auto& e : entries_) {
        if (e.age_sec < 60000u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void AntPlusRxView::set_list_hidden(bool hide) {
    Widget* const widgets[] = {
        &field_freq,
        &text_rf_ch,
        &button_scan,
        &field_sort,
        &button_log,
        &button_clear,
        &text_cnt,
        &text_status,
        &status_bar,
        &recent_entries_view_,
    };
    for (auto* w : widgets) {
        w->hidden(hide);
    }
}

void AntPlusRxView::on_show_list() {
    locked_detail_ = false;
    detail_view_.hidden(true);
    set_list_hidden(false);
    last_status_buf_[0] = '\0';
    update_status_bar();
    set_dirty();
    recent_entries_view_.set_dirty();
    recent_entries_view_.focus();
}

void AntPlusRxView::on_show_detail(const AntSensorEntry& entry) {
    locked_detail_ = true;
    scanning_ = false;
    set_btn_cstr(button_scan, "Scan");
    if (entry.freq_hz != cur_freq_hz_) {
        tune_freq(entry.freq_hz);
    }
    set_list_hidden(true);
    detail_view_.set_entry(entry, true);
    detail_view_.hidden(false);
    detail_view_.set_dirty();
    detail_view_.focus();
}

}

namespace ui {

template <>
void RecentEntriesTable<ui::external_app::antplus_rx::AntSensorEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace ui::external_app::antplus_rx;
    char buf[36];
    char* p = buf;

    p = put_str(p, dev_type_short(entry.device_type));
    *p++ = ' ';
    p = put_uint(p, entry.device_id, 5u);
    *p++ = ' ';
    p = format_short_value(p, entry);
    *p++ = ' ';
    p = put_int(p, entry.max_db, 3u);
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
        if (entry.age_sec <= 10u) {
            fg = Theme::getInstance()->fg_green->foreground;
        } else if (entry.age_sec > 60u) {
            fg = Theme::getInstance()->fg_medium->foreground;
        }
    }
    const Style row_style{style.font, style.background, fg};
    painter.draw_string(target_rect.location(), row_style, buf);
}

}
