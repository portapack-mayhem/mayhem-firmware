#include "ui_gps_tx.hpp"

#include <cmath>
#include <cstring>

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"

using namespace portapack;

namespace ui::external_app::gps_tx {

namespace {

constexpr char kAmpLabels[2][4] = {"OFF", "ON"};
constexpr char kSvLabels[2][2] = {"4", "5"};

constexpr uint8_t kPrns[5] = {1u, 3u, 7u, 11u, 17u};
constexpr uint16_t kAzDeg[5] = {18u, 90u, 162u, 234u, 306u};
constexpr uint8_t kElDeg[5] = {40u, 55u, 35u, 65u, 45u};

constexpr double kPiGps = 3.1415926535898;
constexpr double kDegToRad = kPiGps / 180.0;
constexpr double kWgs84A = 6378137.0;
constexpr double kWgs84E2 = 6.6943799901413165e-3;
constexpr uint32_t kSqrtAQ19 = 2701991341u;
constexpr double kOrbitA = 26559999.994202;
constexpr uint32_t kGpsWeekMod1024 = 402u;
constexpr uint32_t kIode = 1u;

constexpr uint32_t kParMask25 = 0xEC7CD2u;
constexpr uint32_t kParMask26 = 0x763E69u;
constexpr uint32_t kParMask27 = 0xBB1F34u;
constexpr uint32_t kParMask28 = 0x5D8F9Au;
constexpr uint32_t kParMask29 = 0xAEC7CDu;
constexpr uint32_t kParMask30 = 0x2DEA27u;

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

char* put_signed(char* p, int32_t v, size_t width) {
    char tmp[14];
    char* q = tmp;
    if (v < 0) {
        *q++ = '-';
        v = -v;
    } else {
        *q++ = '+';
    }
    q = put_uint(q, static_cast<uint32_t>(v));
    const size_t len = static_cast<size_t>(q - tmp);
    for (size_t i = len; i < width; ++i) {
        *p++ = ' ';
    }
    return put_str(p, tmp);
}

inline uint32_t parity24(uint32_t v) {
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1u;
}

uint32_t encode_gps_word(uint32_t data24, uint32_t prev_word, bool solve_d29_d30) {
    const uint32_t d29s = (prev_word >> 1) & 1u;
    const uint32_t d30s = prev_word & 1u;
    uint32_t d = data24 & 0xFFFFFFu;

    if (solve_d29_d30) {
        d &= 0xFFFFFCu;
        const uint32_t p29 = d30s ^ parity24(d & kParMask29);
        if (p29 != 0u) {
            d |= 1u;
        }
        const uint32_t p30 = d29s ^ parity24(d & kParMask30);
        if (p30 != 0u) {
            d |= 2u;
        }
    }

    const uint32_t p25 = d29s ^ parity24(d & kParMask25);
    const uint32_t p26 = d30s ^ parity24(d & kParMask26);
    const uint32_t p27 = d29s ^ parity24(d & kParMask27);
    const uint32_t p28 = d30s ^ parity24(d & kParMask28);
    const uint32_t p29 = d30s ^ parity24(d & kParMask29);
    const uint32_t p30 = d29s ^ parity24(d & kParMask30);

    const uint32_t tx_d = (d30s != 0u) ? ((~d) & 0xFFFFFFu) : d;
    const uint32_t par = (p25 << 5) | (p26 << 4) | (p27 << 3) | (p28 << 2) | (p29 << 1) | p30;
    return (tx_d << 6) | par;
}

void encode_subframe_words(uint32_t out_w[10], const uint32_t raw24[10]) {
    uint32_t prev = 0u;
    for (size_t i = 0u; i < 10u; ++i) {
        const bool solve = (i == 1u || i == 9u);
        out_w[i] = encode_gps_word(raw24[i], prev, solve);
        prev = out_w[i];
    }
}

int32_t rad_to_sc31(double rad) {
    double sc = rad / kPiGps;
    while (sc >= 1.0) sc -= 2.0;
    while (sc < -1.0) sc += 2.0;
    const double scaled = sc * 2147483648.0;
    if (scaled >= 2147483647.0) return 2147483647;
    if (scaled <= -2147483648.0) return static_cast<int32_t>(0x80000000u);
    return static_cast<int32_t>(std::llround(scaled));
}

void build_sv_subframes(GpsTxSvPayload& p) {
    const uint32_t m0_u = static_cast<uint32_t>(p.m0_sc);
    const uint32_t om0_u = static_cast<uint32_t>(p.omega0_sc);
    const uint32_t i0_u = static_cast<uint32_t>(p.i0_sc);
    uint32_t raw[10]{};

    std::memset(raw, 0, sizeof(raw));
    raw[0] = 0x8B0000u;
    raw[1] = (1u << 7) | (1u << 2);
    raw[2] = ((kGpsWeekMod1024 & 0x3FFu) << 14) | (1u << 12) | ((kIode >> 8) & 3u);
    raw[7] = (kIode & 0xFFu) << 16;
    encode_subframe_words(p.sf_words[0], raw);

    std::memset(raw, 0, sizeof(raw));
    raw[0] = 0x8B0000u;
    raw[1] = (2u << 7) | (2u << 2);
    raw[2] = (kIode & 0xFFu) << 16;
    raw[3] = (m0_u >> 24) & 0xFFu;
    raw[4] = m0_u & 0xFFFFFFu;
    raw[7] = (kSqrtAQ19 >> 24) & 0xFFu;
    raw[8] = kSqrtAQ19 & 0xFFFFFFu;
    encode_subframe_words(p.sf_words[1], raw);

    std::memset(raw, 0, sizeof(raw));
    raw[0] = 0x8B0000u;
    raw[1] = (3u << 7) | (3u << 2);
    raw[2] = (om0_u >> 24) & 0xFFu;
    raw[3] = om0_u & 0xFFFFFFu;
    raw[4] = (i0_u >> 24) & 0xFFu;
    raw[5] = i0_u & 0xFFFFFFu;
    raw[9] = (kIode & 0xFFu) << 16;
    encode_subframe_words(p.sf_words[2], raw);

    std::memset(raw, 0, sizeof(raw));
    raw[0] = 0x8B0000u;
    raw[1] = (4u << 7) | (4u << 2);
    raw[2] = (1u << 22) | (63u << 16);
    encode_subframe_words(p.sf_words[3], raw);

    std::memset(raw, 0, sizeof(raw));
    raw[0] = 0x8B0000u;
    raw[1] = (5u << 7) | (5u << 2);
    raw[2] = (1u << 22) | (51u << 16);
    encode_subframe_words(p.sf_words[4], raw);
}

}  // namespace

GpsTxView::GpsTxView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &lbl_gain,
        &field_tx_gain,
        &lbl_amp,
        &field_rf_amp,
        &lbl_sv,
        &field_sv_cnt,
        &button_map,
        &geopos,
        &text_hdr,
        &text_sv0,
        &text_sv1,
        &text_sv2,
        &text_sv3,
        &text_sv4,
        &text_status,
        &button_tx,
    });

    lbl_gain.set_style(Theme::getInstance()->fg_light);
    lbl_amp.set_style(Theme::getInstance()->fg_light);
    lbl_sv.set_style(Theme::getInstance()->fg_cyan);
    text_hdr.set_style(Theme::getInstance()->fg_cyan);
    text_sv0.set_style(Theme::getInstance()->fg_light);
    text_sv1.set_style(Theme::getInstance()->fg_light);
    text_sv2.set_style(Theme::getInstance()->fg_light);
    text_sv3.set_style(Theme::getInstance()->fg_light);
    text_sv4.set_style(Theme::getInstance()->fg_light);
    text_status.set_style(Theme::getInstance()->fg_light);
    button_tx.set_style(Theme::getInstance()->fg_green);

    populate_options();

    if (sv_idx_ > 1u) sv_idx_ = 1u;
    if (lat_e4_ < -900000 || lat_e4_ > 900000) lat_e4_ = 474979;
    if (lon_e4_ < -1800000 || lon_e4_ > 1800000) lon_e4_ = 190402;
    if (alt_m_ < -500 || alt_m_ > 50000) alt_m_ = 100;

    if (!settings_.loaded()) {
        transmitter_model.set_tx_gain(20);
    }

    for (size_t i = 0u; i < kMaxSvs; ++i) {
        sv_info_[i].prn = kPrns[i];
        sv_info_[i].el_deg = kElDeg[i];
        sv_info_[i].az_deg = kAzDeg[i];
        sv_info_[i].doppler_hz = 0;
    }

    syncing_ = true;
    field_tx_gain.set_value(transmitter_model.tx_gain());
    field_rf_amp.set_selected_index(transmitter_model.rf_amp() ? 1u : 0u, false);
    field_sv_cnt.set_selected_index(sv_idx_, false);
    geopos.set_report_change(false);
    geopos.set_altitude(alt_m_);
    geopos.set_lat(static_cast<float>(lat_e4_) * 0.0001f);
    geopos.set_lon(static_cast<float>(lon_e4_) * 0.0001f);
    geopos.set_report_change(true);
    syncing_ = false;

    field_tx_gain.on_change = [](int32_t v) {
        transmitter_model.set_tx_gain(static_cast<uint8_t>(v));
    };

    field_rf_amp.on_change = [](size_t, OptionsField::value_t v) {
        transmitter_model.set_rf_amp(v != 0);
    };

    field_sv_cnt.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        sv_idx_ = static_cast<uint8_t>(idx);
        refresh_sv_rows();
        refresh_status();
    };

    geopos.on_change = [this](int32_t altitude, float lat, float lon, int32_t) {
        if (syncing_) return;
        alt_m_ = altitude;
        lat_e4_ = static_cast<int32_t>(std::lround(static_cast<double>(lat) * 10000.0));
        lon_e4_ = static_cast<int32_t>(std::lround(static_cast<double>(lon) * 10000.0));
    };

    button_map.on_select = [this](Button&) {
        const float cur_lat = geopos.lat();
        const float cur_lon = geopos.lon();
        const int32_t cur_alt = geopos.altitude();
        nav_.push<GeoMapView>(
            cur_alt,
            GeoPos::alt_unit::METERS,
            GeoPos::spd_unit::HIDDEN,
            cur_lat,
            cur_lon,
            [this](int32_t altitude, float lat, float lon, int32_t) {
                syncing_ = true;
                alt_m_ = altitude;
                lat_e4_ = static_cast<int32_t>(std::lround(static_cast<double>(lat) * 10000.0));
                lon_e4_ = static_cast<int32_t>(std::lround(static_cast<double>(lon) * 10000.0));
                geopos.set_report_change(false);
                geopos.set_altitude(altitude);
                geopos.set_lat(lat);
                geopos.set_lon(lon);
                geopos.set_report_change(true);
                syncing_ = false;
            });
    };

    button_tx.on_select = [this](Button&) {
        if (transmitting_) {
            stop_tx();
        } else {
            start_tx();
        }
    };

    refresh_sv_rows();
    refresh_status();
}

GpsTxView::~GpsTxView() {
    stop_tx();
}

void GpsTxView::focus() {
    button_tx.focus();
}

void GpsTxView::populate_options() {
    auto& a_opts = field_rf_amp.options();
    a_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        a_opts.emplace_back(kAmpLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& s_opts = field_sv_cnt.options();
    s_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        s_opts.emplace_back(kSvLabels[i], static_cast<OptionsField::value_t>(i));
    }
}

void GpsTxView::send_baseband_msg(const Message& msg) {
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

void GpsTxView::build_and_upload_constellation(int64_t& ux_mm, int64_t& uy_mm, int64_t& uz_mm) {
    const double lat_rad = static_cast<double>(geopos.lat()) * kDegToRad;
    const double lon_rad = static_cast<double>(geopos.lon()) * kDegToRad;
    const double alt = static_cast<double>(geopos.altitude());

    const double sin_lat = std::sin(lat_rad);
    const double cos_lat = std::cos(lat_rad);
    const double sin_lon = std::sin(lon_rad);
    const double cos_lon = std::cos(lon_rad);

    const double rn = kWgs84A / std::sqrt(1.0 - kWgs84E2 * sin_lat * sin_lat);
    const double ux = (rn + alt) * cos_lat * cos_lon;
    const double uy = (rn + alt) * cos_lat * sin_lon;
    const double uz = (rn * (1.0 - kWgs84E2) + alt) * sin_lat;

    ux_mm = std::llround(ux * 1000.0);
    uy_mm = std::llround(uy * 1000.0);
    uz_mm = std::llround(uz * 1000.0);

    const double ex = -sin_lon;
    const double ey = cos_lon;
    const double ez = 0.0;

    const double nx = -sin_lat * cos_lon;
    const double ny = -sin_lat * sin_lon;
    const double nz = cos_lat;

    const double upx = cos_lat * cos_lon;
    const double upy = cos_lat * sin_lon;
    const double upz = sin_lat;

    const size_t n_svs = (sv_idx_ == 0u) ? 4u : 5u;

    for (size_t k = 0u; k < n_svs; ++k) {
        const double az = static_cast<double>(kAzDeg[k]) * kDegToRad;
        const double el = static_cast<double>(kElDeg[k]) * kDegToRad;
        const double ce = std::cos(el);
        const double se = std::sin(el);
        const double sa = std::sin(az);
        const double ca = std::cos(az);

        const double dx = ce * (sa * ex + ca * nx) + se * upx;
        const double dy = ce * (sa * ey + ca * ny) + se * upy;
        const double dz = ce * (sa * ez + ca * nz) + se * upz;

        const double ru_dot_d = ux * dx + uy * dy + uz * dz;
        const double ru_sq = ux * ux + uy * uy + uz * uz;
        const double disc = ru_dot_d * ru_dot_d - (ru_sq - kOrbitA * kOrbitA);
        const double dist = -ru_dot_d + std::sqrt((disc > 0.0) ? disc : 0.0);

        const double sx = ux + dist * dx;
        const double sy = uy + dist * dy;
        const double sz = uz + dist * dz;

        const double sv_lat = std::asin(std::max(-0.999, std::min(0.999, sz / kOrbitA)));
        double inc = 55.0 * kDegToRad;
        const double min_inc = std::fabs(sv_lat) + 8.0 * kDegToRad;
        if (min_inc > inc) {
            inc = std::min(min_inc, 88.0 * kDegToRad);
        }

        const double sin_u = std::max(-0.999, std::min(0.999, sz / (kOrbitA * std::sin(inc))));
        double u0 = std::asin(sin_u);
        if ((k & 1u) != 0u) {
            u0 = kPiGps - u0;
        }

        const double xp = kOrbitA * std::cos(u0);
        const double yp_ci = kOrbitA * std::sin(u0) * std::cos(inc);
        const double om0 = std::atan2(sy * xp - sx * yp_ci, sx * xp + sy * yp_ci);

        GpsTxSvPayload payload{};
        payload.prn = kPrns[k];
        payload.m0_sc = rad_to_sc31(u0);
        payload.omega0_sc = rad_to_sc31(om0);
        payload.i0_sc = rad_to_sc31(inc);
        build_sv_subframes(payload);

        std::memcpy(shared_memory.bb_data.data, &payload, sizeof(payload));
        GpsTxSvDataMessage sv_msg{};
        sv_msg.sv_idx = static_cast<uint8_t>(k);
        send_baseband_msg(sv_msg);

        sv_info_[k].prn = kPrns[k];
        sv_info_[k].el_deg = kElDeg[k];
        sv_info_[k].az_deg = kAzDeg[k];
        sv_info_[k].doppler_hz = 0;
    }
}

void GpsTxView::start_tx() {
    tow_s_ = 0u;
    sf_num_ = 1u;
    transmitting_ = true;

    baseband::run_image(portapack::spi_flash::image_tag_gps_tx);
    transmitter_model.set_sampling_rate(kGpsFs);
    transmitter_model.set_baseband_bandwidth(kGpsBw);
    transmitter_model.set_target_frequency(kGpsFreqHz);

    int64_t ux_mm = 0;
    int64_t uy_mm = 0;
    int64_t uz_mm = 0;
    build_and_upload_constellation(ux_mm, uy_mm, uz_mm);

    transmitter_model.enable();

    GpsTxConfigureMessage cfg{};
    cfg.user_x_mm = ux_mm;
    cfg.user_y_mm = uy_mm;
    cfg.user_z_mm = uz_mm;
    cfg.num_svs = (sv_idx_ == 0u) ? 4u : 5u;
    cfg.tx_enable = true;
    send_baseband_msg(cfg);

    geopos.set_read_only(true);
    set_btn_cstr(button_tx, "STOP");
    button_tx.set_style(Theme::getInstance()->fg_red);
    refresh_sv_rows();
    refresh_status();
}

void GpsTxView::stop_tx() {
    if (!transmitting_) {
        return;
    }
    transmitting_ = false;

    GpsTxConfigureMessage cfg{};
    cfg.tx_enable = false;
    send_baseband_msg(cfg);

    transmitter_model.disable();
    baseband::shutdown();

    geopos.set_read_only(false);
    set_btn_cstr(button_tx, "START");
    button_tx.set_style(Theme::getInstance()->fg_green);
    refresh_status();
}

void GpsTxView::on_gps_status(const GpsTxStatusMessage* msg) {
    if (!transmitting_) {
        return;
    }
    tow_s_ = msg->tow_s;
    sf_num_ = msg->sf_num;
    for (size_t i = 0u; i < kMaxSvs; ++i) {
        sv_info_[i].doppler_hz = msg->doppler_hz[i];
    }
    refresh_sv_rows();
    refresh_status();
}

void GpsTxView::refresh_sv_rows() {
    Text* rows[kMaxSvs] = {&text_sv0, &text_sv1, &text_sv2, &text_sv3, &text_sv4};
    const size_t n_svs = (sv_idx_ == 0u) ? 4u : 5u;
    char buf[34];

    for (size_t i = 0u; i < kMaxSvs; ++i) {
        if (i >= n_svs) {
            set_text_cstr(*rows[i], "");
            continue;
        }
        char* p = put_str(buf, "G");
        p = put_uint(p, sv_info_[i].prn, 2u, '0');
        p = put_str(p, "   ");
        p = put_uint(p, sv_info_[i].el_deg, 2u, ' ');
        p = put_str(p, "  ");
        p = put_uint(p, sv_info_[i].az_deg, 3u, ' ');
        p = put_str(p, "  ");
        if (transmitting_) {
            p = put_signed(p, sv_info_[i].doppler_hz, 6u);
            put_str(p, " Hz");
        } else {
            put_str(p, "   --- Hz");
        }
        set_text_cstr(*rows[i], buf);
    }
}

void GpsTxView::refresh_status() {
    char buf[34];
    const uint32_t n_svs = (sv_idx_ == 0u) ? 4u : 5u;
    if (transmitting_) {
        char* p = put_str(buf, "TX 1575.42M T:");
        p = put_uint(p, tow_s_, 6u, '0');
        p = put_str(p, " SF");
        put_uint(p, sf_num_);
        text_status.set_style(Theme::getInstance()->fg_red);
    } else {
        char* p = put_str(buf, "IDLE ");
        p = put_uint(p, n_svs);
        put_str(p, "SV 2.046Msps L1");
        text_status.set_style(Theme::getInstance()->fg_light);
    }
    set_text_cstr(text_status, buf);
}

}  // namespace ui::external_app::gps_tx
