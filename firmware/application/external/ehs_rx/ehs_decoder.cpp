#include "ehs_decoder.hpp"

#include <cstring>

namespace ui::external_app::ehs_rx {

namespace {

constexpr int16_t kSinLutQ14[19] = {
    0, 1428, 2845, 4240, 5604, 6924,
    8192, 9397, 10531, 11585, 12551, 13421,
    14189, 14849, 15396, 15826, 16135, 16322,
    16384};

constexpr char kIcaoLut[65] =
    "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";

inline int32_t iabs32(int32_t v) {
    return (v < 0) ? -v : v;
}

uint32_t get_bits(const uint8_t* mb, uint8_t start1, uint8_t end1) {
    uint32_t v = 0u;
    for (uint8_t b = start1; b <= end1; ++b) {
        const uint8_t idx = static_cast<uint8_t>(b - 1u);
        const uint8_t bit = static_cast<uint8_t>((mb[idx >> 3] >> (7u - (idx & 7u))) & 1u);
        v = (v << 1) | bit;
    }
    return v;
}

int32_t sign_extend(uint32_t v, uint8_t bits) {
    const uint32_t mask = 1u << (bits - 1u);
    if (v & mask) {
        return static_cast<int32_t>(v | (~0u << bits));
    }
    return static_cast<int32_t>(v);
}

uint16_t angle_diff_x10(uint16_t a, uint16_t b) {
    int32_t d = static_cast<int32_t>(a) - static_cast<int32_t>(b);
    if (d < 0) d = -d;
    if (d > 1800) d = 3600 - d;
    return static_cast<uint16_t>(d);
}

bool decode_ac13_altitude(const uint8_t* raw, int32_t& alt_ft) {
    const uint8_t m_bit = static_cast<uint8_t>(raw[3] & 0x40u);
    const uint8_t q_bit = static_cast<uint8_t>(raw[3] & 0x10u);
    if (m_bit != 0u || q_bit == 0u) {
        return false;
    }
    const int32_t n =
        ((static_cast<int32_t>(raw[2] & 0x1Fu)) << 6) |
        ((static_cast<int32_t>(raw[3] & 0x80u)) >> 2) |
        ((static_cast<int32_t>(raw[3] & 0x20u)) >> 1) |
        static_cast<int32_t>(raw[3] & 0x0Fu);
    alt_ft = n * 25 - 1000;
    return (alt_ft >= -1000 && alt_ft <= 65000);
}

uint16_t decode_squawk13(const uint8_t* s) {
    uint16_t sq = static_cast<uint16_t>(((s[1] & 0x80u) >> 5) | ((s[0] & 0x02u) >> 0) | ((s[0] & 0x08u) >> 3));
    sq = static_cast<uint16_t>(sq * 10u + (((s[1] & 0x02u) << 1) | ((s[1] & 0x08u) >> 2) | ((s[1] & 0x20u) >> 5)));
    sq = static_cast<uint16_t>(sq * 10u + (((s[0] & 0x01u) << 2) | ((s[0] & 0x04u) >> 1) | ((s[0] & 0x10u) >> 4)));
    sq = static_cast<uint16_t>(sq * 10u + (((s[1] & 0x01u) << 2) | ((s[1] & 0x04u) >> 1) | ((s[1] & 0x10u) >> 4)));
    return sq;
}

bool decode_callsign_6bit(const uint8_t* bytes6, char out9[9]) {
    uint8_t codes[8];
    codes[0] = static_cast<uint8_t>(bytes6[0] >> 2);
    codes[1] = static_cast<uint8_t>(((bytes6[0] & 0x03u) << 4) | (bytes6[1] >> 4));
    codes[2] = static_cast<uint8_t>(((bytes6[1] & 0x0Fu) << 2) | (bytes6[2] >> 6));
    codes[3] = static_cast<uint8_t>(bytes6[2] & 0x3Fu);
    codes[4] = static_cast<uint8_t>(bytes6[3] >> 2);
    codes[5] = static_cast<uint8_t>(((bytes6[3] & 0x03u) << 4) | (bytes6[4] >> 4));
    codes[6] = static_cast<uint8_t>(((bytes6[4] & 0x0Fu) << 2) | (bytes6[5] >> 6));
    codes[7] = static_cast<uint8_t>(bytes6[5] & 0x3Fu);

    bool has_non_space = false;
    for (uint8_t i = 0u; i < 8u; ++i) {
        const char ch = kIcaoLut[codes[i] & 0x3Fu];
        if (ch == '#') {
            return false;
        }
        if (ch != ' ') {
            has_non_space = true;
        }
        out9[i] = ch;
    }
    out9[8] = '\0';
    int8_t end = 7;
    while (end >= 0 && out9[end] == ' ') {
        out9[end] = '\0';
        --end;
    }
    return has_non_space;
}

struct Bds40Data {
    bool mcp_st;
    int32_t mcp_alt;
    bool fms_st;
    int32_t fms_alt;
    bool baro_st;
    uint16_t qnh_x10;
    bool mode_st;
    uint8_t modes;
    bool src_st;
    uint8_t src;
};

struct Bds50Data {
    bool roll_st;
    int16_t roll_x10;
    bool trk_st;
    uint16_t trk_x10;
    bool gs_st;
    uint16_t gs_kt;
    bool trk_rate_st;
    int16_t trk_rate_x10;
    bool tas_st;
    uint16_t tas_kt;
    uint8_t active_cnt;
};

struct Bds60Data {
    bool hdg_st;
    uint16_t hdg_x10;
    bool ias_st;
    uint16_t ias_kt;
    bool mach_st;
    uint16_t mach_x1000;
    bool bvr_st;
    int16_t bvr_fpm;
    bool ivr_st;
    int16_t ivr_fpm;
    uint8_t active_cnt;
};

struct Bds44Data {
    bool wind_st;
    uint16_t wind_spd;
    uint16_t wind_dir;
    int16_t oat_x10;
    bool pres_st;
    uint16_t pres_hpa;
    bool turb_st;
    uint8_t turb_lvl;
    bool hum_st;
    uint8_t hum_pct;
};

bool try_parse_bds40(const uint8_t* mb, Bds40Data& d) {
    if (get_bits(mb, 40u, 47u) != 0u || get_bits(mb, 52u, 53u) != 0u) {
        return false;
    }
    const uint32_t mcp_st = get_bits(mb, 1u, 1u);
    const uint32_t mcp_raw = get_bits(mb, 2u, 13u);
    const uint32_t fms_st = get_bits(mb, 14u, 14u);
    const uint32_t fms_raw = get_bits(mb, 15u, 26u);
    const uint32_t baro_st = get_bits(mb, 27u, 27u);
    const uint32_t baro_raw = get_bits(mb, 28u, 39u);
    const uint32_t mode_st = get_bits(mb, 48u, 48u);
    const uint32_t mode_bits = get_bits(mb, 49u, 51u);
    const uint32_t src_st = get_bits(mb, 54u, 54u);
    const uint32_t src_val = get_bits(mb, 55u, 56u);

    if ((mcp_st == 0u && mcp_raw != 0u) ||
        (fms_st == 0u && fms_raw != 0u) ||
        (baro_st == 0u && baro_raw != 0u) ||
        (mode_st == 0u && mode_bits != 0u) ||
        (src_st == 0u && src_val != 0u)) {
        return false;
    }
    if (mcp_st == 0u && fms_st == 0u && baro_st == 0u) {
        return false;
    }

    const int32_t mcp_alt = static_cast<int32_t>(mcp_raw * 16u);
    const int32_t fms_alt = static_cast<int32_t>(fms_raw * 16u);
    const uint16_t qnh_x10 = static_cast<uint16_t>(8000u + baro_raw);

    if (mcp_st != 0u && mcp_alt > 54000) return false;
    if (fms_st != 0u && fms_alt > 54000) return false;
    if (baro_st != 0u && (qnh_x10 < 9000u || qnh_x10 > 10800u)) return false;

    d.mcp_st = (mcp_st != 0u);
    d.mcp_alt = mcp_alt;
    d.fms_st = (fms_st != 0u);
    d.fms_alt = fms_alt;
    d.baro_st = (baro_st != 0u);
    d.qnh_x10 = qnh_x10;
    d.mode_st = (mode_st != 0u);
    d.modes = 0u;
    if (mode_bits & 4u) d.modes |= kApModeVnav;
    if (mode_bits & 2u) d.modes |= kApModeAltHold;
    if (mode_bits & 1u) d.modes |= kApModeApp;
    d.src_st = (src_st != 0u);
    d.src = static_cast<uint8_t>(src_val);
    return true;
}

bool try_parse_bds50(const uint8_t* mb, Bds50Data& d) {
    const uint32_t roll_st = get_bits(mb, 1u, 1u);
    const uint32_t roll_raw = get_bits(mb, 2u, 11u);
    const uint32_t trk_st = get_bits(mb, 12u, 12u);
    const uint32_t trk_raw = get_bits(mb, 13u, 23u);
    const uint32_t gs_st = get_bits(mb, 24u, 24u);
    const uint32_t gs_raw = get_bits(mb, 25u, 34u);
    const uint32_t tar_st = get_bits(mb, 35u, 35u);
    const uint32_t tar_raw = get_bits(mb, 36u, 45u);
    const uint32_t tas_st = get_bits(mb, 46u, 46u);
    const uint32_t tas_raw = get_bits(mb, 47u, 56u);

    if ((roll_st == 0u && roll_raw != 0u) ||
        (trk_st == 0u && trk_raw != 0u) ||
        (gs_st == 0u && gs_raw != 0u) ||
        (tar_st == 0u && tar_raw != 0u) ||
        (tas_st == 0u && tas_raw != 0u)) {
        return false;
    }

    const uint8_t active = static_cast<uint8_t>(roll_st + trk_st + gs_st + tar_st + tas_st);
    if (active < 3u) {
        return false;
    }

    const int32_t roll_s = sign_extend(roll_raw, 10u);
    const int32_t roll_x10 = (roll_s * 450) / 256;
    if (roll_st != 0u && iabs32(roll_x10) > 500) {
        return false;
    }

    int32_t trk_s = sign_extend(trk_raw, 11u);
    int32_t trk_x10 = (trk_s * 900) / 512;
    if (trk_x10 < 0) trk_x10 += 3600;
    if (trk_x10 >= 3600) trk_x10 %= 3600;

    const uint16_t gs_kt = static_cast<uint16_t>(gs_raw * 2u);
    const uint16_t tas_kt = static_cast<uint16_t>(tas_raw * 2u);
    if (gs_st != 0u && gs_kt > 700u) return false;
    if (tas_st != 0u && tas_kt > 700u) return false;
    if (gs_st != 0u && tas_st != 0u && iabs32(static_cast<int32_t>(gs_kt) - static_cast<int32_t>(tas_kt)) > 200) {
        return false;
    }

    const int32_t tar_s = sign_extend(tar_raw, 10u);
    const int32_t tar_x10 = (tar_s * 80) / 256;
    if (tar_st != 0u && iabs32(tar_x10) > 80) {
        return false;
    }

    d.roll_st = (roll_st != 0u);
    d.roll_x10 = static_cast<int16_t>(roll_x10);
    d.trk_st = (trk_st != 0u);
    d.trk_x10 = static_cast<uint16_t>(trk_x10);
    d.gs_st = (gs_st != 0u);
    d.gs_kt = gs_kt;
    d.trk_rate_st = (tar_st != 0u);
    d.trk_rate_x10 = static_cast<int16_t>(tar_x10);
    d.tas_st = (tas_st != 0u);
    d.tas_kt = tas_kt;
    d.active_cnt = active;
    return true;
}

bool try_parse_bds60(const uint8_t* mb, Bds60Data& d) {
    const uint32_t hdg_st = get_bits(mb, 1u, 1u);
    const uint32_t hdg_raw = get_bits(mb, 2u, 12u);
    const uint32_t ias_st = get_bits(mb, 13u, 13u);
    const uint32_t ias_raw = get_bits(mb, 14u, 23u);
    const uint32_t mach_st = get_bits(mb, 24u, 24u);
    const uint32_t mach_raw = get_bits(mb, 25u, 34u);
    const uint32_t bvr_st = get_bits(mb, 35u, 35u);
    const uint32_t bvr_raw = get_bits(mb, 36u, 45u);
    const uint32_t ivr_st = get_bits(mb, 46u, 46u);
    const uint32_t ivr_raw = get_bits(mb, 47u, 56u);

    if ((hdg_st == 0u && hdg_raw != 0u) ||
        (ias_st == 0u && ias_raw != 0u) ||
        (mach_st == 0u && mach_raw != 0u) ||
        (bvr_st == 0u && bvr_raw != 0u) ||
        (ivr_st == 0u && ivr_raw != 0u)) {
        return false;
    }

    const uint8_t active = static_cast<uint8_t>(hdg_st + ias_st + mach_st + bvr_st + ivr_st);
    if (active < 3u) {
        return false;
    }

    int32_t hdg_s = sign_extend(hdg_raw, 11u);
    int32_t hdg_x10 = (hdg_s * 900) / 512;
    if (hdg_x10 < 0) hdg_x10 += 3600;
    if (hdg_x10 >= 3600) hdg_x10 %= 3600;

    const uint16_t ias_kt = static_cast<uint16_t>(ias_raw);
    const uint16_t mach_x1000 = static_cast<uint16_t>(mach_raw * 4u);
    if (ias_st != 0u && ias_kt > 500u) return false;
    if (mach_st != 0u && mach_x1000 > 1050u) return false;
    if (ias_st != 0u && mach_st != 0u && ias_kt > 80u && mach_x1000 > 100u) {
        const uint32_t m_kt = (static_cast<uint32_t>(mach_x1000) * 660u) / 1000u;
        if (static_cast<uint32_t>(ias_kt) > m_kt + 100u) {
            return false;
        }
    }

    const int32_t bvr_fpm = sign_extend(bvr_raw, 10u) * 32;
    const int32_t ivr_fpm = sign_extend(ivr_raw, 10u) * 32;
    if (bvr_st != 0u && iabs32(bvr_fpm) > 8000) return false;
    if (ivr_st != 0u && iabs32(ivr_fpm) > 8000) return false;
    if (bvr_st != 0u && ivr_st != 0u && iabs32(bvr_fpm - ivr_fpm) > 1500) {
        return false;
    }

    d.hdg_st = (hdg_st != 0u);
    d.hdg_x10 = static_cast<uint16_t>(hdg_x10);
    d.ias_st = (ias_st != 0u);
    d.ias_kt = ias_kt;
    d.mach_st = (mach_st != 0u);
    d.mach_x1000 = mach_x1000;
    d.bvr_st = (bvr_st != 0u);
    d.bvr_fpm = static_cast<int16_t>(bvr_fpm);
    d.ivr_st = (ivr_st != 0u);
    d.ivr_fpm = static_cast<int16_t>(ivr_fpm);
    d.active_cnt = active;
    return true;
}

bool try_parse_bds44(const uint8_t* mb, Bds44Data& d) {
    const uint32_t fom = get_bits(mb, 1u, 4u);
    if (fom < 1u || fom > 4u) {
        return false;
    }
    const uint32_t wind_st = get_bits(mb, 5u, 5u);
    const uint32_t wspd = get_bits(mb, 6u, 14u);
    const uint32_t wdir = get_bits(mb, 15u, 23u);
    const uint32_t sat_raw = get_bits(mb, 24u, 34u);
    const uint32_t pres_st = get_bits(mb, 35u, 35u);
    const uint32_t pres_raw = get_bits(mb, 36u, 46u);
    const uint32_t turb_st = get_bits(mb, 47u, 47u);
    const uint32_t turb_raw = get_bits(mb, 48u, 49u);
    const uint32_t hum_st = get_bits(mb, 50u, 50u);
    const uint32_t hum_raw = get_bits(mb, 51u, 56u);

    if ((wind_st == 0u && (wspd != 0u || wdir != 0u)) ||
        (pres_st == 0u && pres_raw != 0u) ||
        (turb_st == 0u && turb_raw != 0u) ||
        (hum_st == 0u && hum_raw != 0u)) {
        return false;
    }
    if (wind_st == 0u && pres_st == 0u) {
        return false;
    }
    if (wind_st != 0u && wspd > 250u) {
        return false;
    }
    if (pres_st != 0u && (pres_raw < 100u || pres_raw > 1100u)) {
        return false;
    }

    const int32_t sat_s = sign_extend(sat_raw, 11u);
    const int32_t oat_x10 = (sat_s * 10) / 4;
    if (oat_x10 < -850 || oat_x10 > 550) {
        return false;
    }

    d.wind_st = (wind_st != 0u);
    d.wind_spd = static_cast<uint16_t>(wspd);
    d.wind_dir = static_cast<uint16_t>(((wdir * 180u + 128u) >> 8) % 360u);
    d.oat_x10 = static_cast<int16_t>(oat_x10);
    d.pres_st = (pres_st != 0u);
    d.pres_hpa = static_cast<uint16_t>(pres_raw);
    d.turb_st = (turb_st != 0u);
    d.turb_lvl = static_cast<uint8_t>(turb_raw);
    d.hum_st = (hum_st != 0u);
    d.hum_pct = static_cast<uint8_t>((hum_raw * 100u + 32u) >> 6);
    return true;
}

void apply_bds50(const Bds50Data& d, EhsAircraft& ac) {
    if (d.roll_st) {
        ac.roll_x10 = d.roll_x10;
        ac.roll_valid = true;
    }
    if (d.trk_st) {
        ac.trk_x10 = d.trk_x10;
        ac.trk_valid = true;
    }
    if (d.gs_st) {
        ac.gs_kt = d.gs_kt;
        ac.gs_valid = true;
    }
    if (d.trk_rate_st) {
        ac.trk_rate_x10 = d.trk_rate_x10;
        ac.trk_rate_valid = true;
    }
    if (d.tas_st) {
        ac.tas_kt = d.tas_kt;
        ac.tas_valid = true;
    }
    ac.bds50_age = 0u;
    ac.bds_mask |= kBdsFlag50;
}

void apply_bds60(const Bds60Data& d, EhsAircraft& ac) {
    if (d.hdg_st) {
        ac.hdg_x10 = d.hdg_x10;
        ac.hdg_valid = true;
    }
    if (d.ias_st) {
        ac.ias_kt = d.ias_kt;
        ac.ias_valid = true;
    }
    if (d.mach_st) {
        ac.mach_x1000 = d.mach_x1000;
        ac.mach_valid = true;
    }
    if (d.bvr_st) {
        ac.baro_vr_fpm = d.bvr_fpm;
        ac.baro_vr_valid = true;
    }
    if (d.ivr_st) {
        ac.inert_vr_fpm = d.ivr_fpm;
        ac.inert_vr_valid = true;
    }
    ac.bds60_age = 0u;
    ac.bds_mask |= kBdsFlag60;
}

bool parse_acas_ra_payload(const uint8_t* mb, EhsAircraft& ac) {
    const uint32_t ara = get_bits(mb, 9u, 22u);
    const uint32_t rac = get_bits(mb, 23u, 26u);
    const uint32_t rat = get_bits(mb, 27u, 27u);
    const uint32_t mte = get_bits(mb, 28u, 28u);
    const uint32_t tti = get_bits(mb, 29u, 30u);
    const uint32_t tid = get_bits(mb, 31u, 56u);

    if (tti == 3u) {
        return false;
    }
    if (tti == 0u && tid != 0u) {
        return false;
    }
    if (tti == 1u) {
        if ((tid & 0x03u) != 0u) {
            return false;
        }
        const uint32_t t_icao = tid >> 2;
        if (t_icao == 0u || t_icao == 0xFFFFFFu) {
            return false;
        }
    }
    if (ara == 0u && rac == 0u && rat == 0u && mte == 0u) {
        return false;
    }

    ac.acas_ara = static_cast<uint16_t>(ara);
    ac.acas_rac = static_cast<uint8_t>(rac);
    ac.acas_rat = (rat != 0u);
    ac.acas_mte = (mte != 0u);
    ac.acas_tti = static_cast<uint8_t>(tti);
    ac.acas_threat_icao = 0u;
    ac.acas_threat_rng_x10 = 0u;
    ac.acas_threat_brg = 0u;
    if (tti == 1u) {
        ac.acas_threat_icao = tid >> 2;
    } else if (tti == 2u) {
        const uint32_t rng = get_bits(mb, 44u, 50u);
        const uint32_t brg = get_bits(mb, 51u, 56u);
        if (rng > 0u) {
            ac.acas_threat_rng_x10 = static_cast<uint8_t>(rng - 1u);
        }
        if (brg > 0u) {
            ac.acas_threat_brg = static_cast<uint16_t>(((brg - 1u) * 6u) % 360u);
        }
    }
    ac.acas_ra_seen = true;
    ac.bds_mask |= kBdsFlagAcas;
    if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
    return true;
}

}  // namespace

int32_t sin_deg_q14(int32_t deg_x10) {
    int32_t a = deg_x10 % 3600;
    if (a < 0) a += 3600;
    bool neg = false;
    if (a >= 1800) {
        a -= 1800;
        neg = true;
    }
    if (a > 900) {
        a = 1800 - a;
    }
    const int32_t idx = a / 50;
    const int32_t rem = a - idx * 50;
    int32_t v = kSinLutQ14[idx];
    if (idx < 18 && rem > 0) {
        v += ((kSinLutQ14[idx + 1] - v) * rem) / 50;
    }
    return neg ? -v : v;
}

int32_t cos_deg_q14(int32_t deg_x10) {
    return sin_deg_q14(deg_x10 + 900);
}

uint16_t atan2_deg(int32_t y, int32_t x) {
    if (x == 0 && y == 0) {
        return 0u;
    }
    const int32_t ax = iabs32(x);
    const int32_t ay = iabs32(y);
    int32_t ang = 0;
    if (ax >= ay) {
        const int32_t t = (ay * 1024) / ax;
        ang = (t * (5730 - ((t * 1229) >> 10))) >> 10;
    } else {
        const int32_t t = (ax * 1024) / ay;
        ang = 9000 - ((t * (5730 - ((t * 1229) >> 10))) >> 10);
    }
    if (x < 0) {
        ang = 18000 - ang;
    }
    if (y < 0) {
        ang = -ang;
    }
    if (ang < 0) {
        ang += 36000;
    }
    return static_cast<uint16_t>(((ang + 50) / 100) % 360);
}

uint32_t isqrt32(uint32_t v) {
    uint32_t res = 0u;
    uint32_t bit = 1u << 30;
    while (bit > v) {
        bit >>= 2;
    }
    while (bit != 0u) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

int16_t isa_temp_x10(int32_t alt_ft) {
    if (alt_ft <= 0) {
        return 150;
    }
    if (alt_ft >= 36089) {
        return -565;
    }
    return static_cast<int16_t>(150 - (alt_ft * 198) / 10000);
}

void recompute_derived_weather(EhsAircraft& ac, int8_t mag_var_deg) {
    const bool ehs_fresh = (ac.bds50_age <= 20u && ac.bds60_age <= 20u);

    if (ac.oat_src != kWxSrcBds44 && ehs_fresh && ac.tas_valid && ac.mach_valid &&
        ac.tas_kt >= 140u && ac.mach_x1000 >= 280u) {
        const uint64_t num = static_cast<uint64_t>(ac.tas_kt) * static_cast<uint64_t>(ac.tas_kt) * 10000000000ULL;
        const uint64_t den = 1518494ULL * static_cast<uint64_t>(ac.mach_x1000) * static_cast<uint64_t>(ac.mach_x1000);
        if (den > 0ULL) {
            const int32_t tk_x10 = static_cast<int32_t>(num / den);
            const int32_t oat_x10 = tk_x10 - 2732;
            if (oat_x10 >= -850 && oat_x10 <= 500) {
                ac.oat_x10 = static_cast<int16_t>(oat_x10);
                ac.oat_valid = true;
                ac.oat_src = kWxSrcEhs;
            }
        }
    }

    if (ac.oat_valid && ac.alt_valid) {
        ac.isa_dev_x10 = static_cast<int16_t>(ac.oat_x10 - isa_temp_x10(ac.alt_ft));
    }

    const bool level_wings = (!ac.roll_valid || iabs32(ac.roll_x10) <= 50);
    const bool have_gs = (ac.gs_valid && ac.trk_valid && ac.bds50_age <= 20u) || ac.adsb_vel_valid;
    if (ac.wind_src != kWxSrcBds44 && level_wings && have_gs &&
        ac.tas_valid && ac.hdg_valid && ac.bds50_age <= 20u && ac.bds60_age <= 20u) {
        const uint16_t use_gs = (ac.gs_valid && ac.trk_valid) ? ac.gs_kt : ac.adsb_gs_kt;
        const uint16_t use_trk = (ac.gs_valid && ac.trk_valid) ? ac.trk_x10 : ac.adsb_trk_x10;
        if (use_gs >= 80u && ac.tas_kt >= 80u) {
            int32_t true_hdg_x10 = static_cast<int32_t>(ac.hdg_x10) + static_cast<int32_t>(mag_var_deg) * 10;
            if (true_hdg_x10 < 0) true_hdg_x10 += 3600;
            if (true_hdg_x10 >= 3600) true_hdg_x10 -= 3600;

            const int32_t wn = (static_cast<int32_t>(use_gs) * cos_deg_q14(use_trk) -
                                static_cast<int32_t>(ac.tas_kt) * cos_deg_q14(true_hdg_x10)) >>
                               10;
            const int32_t we = (static_cast<int32_t>(use_gs) * sin_deg_q14(use_trk) -
                                static_cast<int32_t>(ac.tas_kt) * sin_deg_q14(true_hdg_x10)) >>
                               10;
            const uint32_t spd = (isqrt32(static_cast<uint32_t>(wn * wn + we * we)) + 8u) >> 4;
            if (spd <= 250u) {
                ac.wind_spd_kt = static_cast<uint16_t>(spd);
                ac.wind_dir_deg = (spd > 0u) ? atan2_deg(-we, -wn) : 0u;
                ac.wind_valid = true;
                ac.wind_src = kWxSrcEhs;
            }
        }
    }
}

bool decode_adsb_frame(const uint8_t* raw, EhsAircraft& ac, int8_t mag_var_deg) {
    const uint8_t* me = raw + 4u;
    const uint8_t tc = static_cast<uint8_t>(me[0] >> 3);

    if (tc >= 1u && tc <= 4u) {
        char cs[9];
        if (decode_callsign_6bit(me + 1u, cs)) {
            std::memcpy(ac.callsign, cs, 9u);
            return true;
        }
        return false;
    }

    if (tc >= 9u && tc <= 18u) {
        const uint32_t alt12 = get_bits(me, 9u, 20u);
        if ((alt12 & 0x10u) != 0u) {
            const uint32_t n = ((alt12 & 0xFE0u) >> 1) | (alt12 & 0x0Fu);
            const int32_t alt = static_cast<int32_t>(n) * 25 - 1000;
            if (alt >= -1000 && alt <= 65000) {
                ac.alt_ft = alt;
                ac.alt_valid = true;
                if (ac.oat_valid) {
                    ac.isa_dev_x10 = static_cast<int16_t>(ac.oat_x10 - isa_temp_x10(ac.alt_ft));
                }
                return true;
            }
        }
        return false;
    }

    if (tc == 19u) {
        const uint8_t sub = static_cast<uint8_t>(me[0] & 0x07u);
        if (sub == 1u || sub == 2u) {
            const uint32_t ew_dir = get_bits(me, 14u, 14u);
            const uint32_t ew_raw = get_bits(me, 15u, 24u);
            const uint32_t ns_dir = get_bits(me, 25u, 25u);
            const uint32_t ns_raw = get_bits(me, 26u, 35u);
            if (ew_raw > 0u && ns_raw > 0u) {
                const int32_t mult = (sub == 2u) ? 4 : 1;
                int32_t ve = static_cast<int32_t>(ew_raw - 1u) * mult;
                int32_t vn = static_cast<int32_t>(ns_raw - 1u) * mult;
                if (ew_dir != 0u) ve = -ve;
                if (ns_dir != 0u) vn = -vn;
                ac.adsb_gs_kt = static_cast<uint16_t>(isqrt32(static_cast<uint32_t>(ve * ve + vn * vn)));
                ac.adsb_trk_x10 = static_cast<uint16_t>(atan2_deg(ve, vn) * 10u);
                ac.adsb_vel_valid = true;
                ac.bds_mask |= kBdsFlagTc19;
            }
            const uint32_t vr_sgn = get_bits(me, 37u, 37u);
            const uint32_t vr_raw = get_bits(me, 38u, 46u);
            if (vr_raw > 0u) {
                int32_t vr = static_cast<int32_t>(vr_raw - 1u) * 64;
                if (vr_sgn != 0u) vr = -vr;
                ac.adsb_vr_fpm = static_cast<int16_t>(vr);
            }
            recompute_derived_weather(ac, mag_var_deg);
            return true;
        }
        return false;
    }

    if (tc == 28u) {
        const uint8_t sub = static_cast<uint8_t>(me[0] & 0x07u);
        if (sub == 2u) {
            return parse_acas_ra_payload(me, ac);
        }
        return false;
    }

    if (tc == 29u) {
        const uint8_t sub = static_cast<uint8_t>(get_bits(me, 6u, 7u));
        if (sub != 1u) {
            return false;
        }
        const uint32_t alt_type = get_bits(me, 9u, 9u);
        const uint32_t alt_raw = get_bits(me, 10u, 20u);
        const uint32_t baro_raw = get_bits(me, 21u, 29u);
        const uint32_t hdg_st = get_bits(me, 30u, 30u);
        const uint32_t hdg_raw = get_bits(me, 31u, 39u);
        const uint32_t mode_st = get_bits(me, 47u, 47u);

        bool got = false;
        if (alt_raw > 0u) {
            const int32_t sel_alt = static_cast<int32_t>(alt_raw - 1u) * 32;
            if (sel_alt <= 60000) {
                if (alt_type == 0u) {
                    ac.mcp_alt_ft = sel_alt;
                    ac.mcp_valid = true;
                } else {
                    ac.fms_alt_ft = sel_alt;
                    ac.fms_valid = true;
                }
                got = true;
            }
        }
        if (baro_raw > 0u) {
            const uint16_t qnh = static_cast<uint16_t>(8000u + (baro_raw - 1u) * 8u);
            if (qnh >= 9000u && qnh <= 10800u) {
                ac.qnh_x10 = qnh;
                ac.qnh_valid = true;
                got = true;
            }
        }
        if (hdg_st != 0u) {
            ac.sel_hdg_deg = static_cast<uint16_t>(((hdg_raw * 180u + 128u) >> 8) % 360u);
            ac.sel_hdg_valid = true;
            got = true;
        }
        if (mode_st != 0u) {
            uint8_t m = 0u;
            if (get_bits(me, 48u, 48u)) m |= kApModeAp;
            if (get_bits(me, 49u, 49u)) m |= kApModeVnav;
            if (get_bits(me, 50u, 50u)) m |= kApModeAltHold;
            if (get_bits(me, 52u, 52u)) m |= kApModeApp;
            if (get_bits(me, 53u, 53u)) m |= kApModeTcas;
            if (get_bits(me, 54u, 54u)) m |= kApModeLnav;
            ac.ap_modes = m;
            ac.ap_modes_valid = true;
            got = true;
        }
        if (got) {
            ac.bds_mask |= kBdsFlagTc29;
            if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
        }
        return got;
    }

    return false;
}

bool decode_commb_frame(const uint8_t* raw, uint8_t df, EhsAircraft& ac, int8_t mag_var_deg) {
    if (df == 20u) {
        int32_t alt = 0;
        if (decode_ac13_altitude(raw, alt)) {
            ac.alt_ft = alt;
            ac.alt_valid = true;
        }
    } else if (df == 21u) {
        ac.squawk = decode_squawk13(raw + 2u);
    }

    const uint8_t* mb = raw + 4u;

    bool all_zero = true;
    for (uint8_t i = 0u; i < 7u; ++i) {
        if (mb[i] != 0u) {
            all_zero = false;
            break;
        }
    }
    if (all_zero) {
        return false;
    }

    if (mb[0] == 0x20u) {
        char cs[9];
        if (decode_callsign_6bit(mb + 1u, cs)) {
            std::memcpy(ac.callsign, cs, 9u);
            ac.bds_mask |= kBdsFlag20;
            if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
            return true;
        }
    }

    if (mb[0] == 0x30u) {
        if (parse_acas_ra_payload(mb, ac)) {
            return true;
        }
    }

    Bds40Data d40{};
    if (try_parse_bds40(mb, d40)) {
        if (d40.mcp_st) {
            ac.mcp_alt_ft = d40.mcp_alt;
            ac.mcp_valid = true;
        }
        if (d40.fms_st) {
            ac.fms_alt_ft = d40.fms_alt;
            ac.fms_valid = true;
        }
        if (d40.baro_st) {
            ac.qnh_x10 = d40.qnh_x10;
            ac.qnh_valid = true;
        }
        if (d40.mode_st && (ac.bds_mask & kBdsFlagTc29) == 0u) {
            ac.ap_modes = static_cast<uint8_t>((ac.ap_modes & ~(kApModeVnav | kApModeAltHold | kApModeApp)) | d40.modes);
            ac.ap_modes_valid = true;
        }
        if (d40.src_st) {
            ac.target_src = d40.src;
        }
        ac.bds_mask |= kBdsFlag40;
        if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
        return true;
    }

    Bds50Data d50{};
    Bds60Data d60{};
    const bool ok50 = try_parse_bds50(mb, d50);
    const bool ok60 = try_parse_bds60(mb, d60);

    if (ok50 && !ok60) {
        apply_bds50(d50, ac);
        if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
        recompute_derived_weather(ac, mag_var_deg);
        return true;
    }

    if (ok60 && !ok50) {
        apply_bds60(d60, ac);
        if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
        recompute_derived_weather(ac, mag_var_deg);
        return true;
    }

    if (ok50 && ok60) {
        int32_t s50 = 0;
        int32_t s60 = 0;
        if (ac.adsb_vel_valid) {
            if (d50.gs_st && iabs32(static_cast<int32_t>(d50.gs_kt) - static_cast<int32_t>(ac.adsb_gs_kt)) <= 20) {
                s50 += 3;
            }
            if (d50.trk_st && angle_diff_x10(d50.trk_x10, ac.adsb_trk_x10) <= 150u) {
                s50 += 3;
            }
            if (d60.bvr_st && iabs32(d60.bvr_fpm - ac.adsb_vr_fpm) <= 400) {
                s60 += 2;
            }
            if (d60.ivr_st && iabs32(d60.ivr_fpm - ac.adsb_vr_fpm) <= 400) {
                s60 += 2;
            }
        }
        if (ac.alt_valid && ac.alt_ft >= 20000 && d60.ias_st && d60.mach_st &&
            d60.ias_kt >= 180u && d60.ias_kt <= 360u && d60.mach_x1000 >= 550u && d60.mach_x1000 <= 920u) {
            s60 += 2;
        }
        if (s50 > s60 && s50 >= 3) {
            apply_bds50(d50, ac);
            if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
            recompute_derived_weather(ac, mag_var_deg);
            return true;
        }
        if (s60 > s50 && s60 >= 3) {
            apply_bds60(d60, ac);
            if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
            recompute_derived_weather(ac, mag_var_deg);
            return true;
        }
        return false;
    }

    Bds44Data d44{};
    if (try_parse_bds44(mb, d44)) {
        ac.oat_x10 = d44.oat_x10;
        ac.oat_valid = true;
        ac.oat_src = kWxSrcBds44;
        if (ac.alt_valid) {
            ac.isa_dev_x10 = static_cast<int16_t>(ac.oat_x10 - isa_temp_x10(ac.alt_ft));
        }
        if (d44.wind_st) {
            ac.wind_spd_kt = d44.wind_spd;
            ac.wind_dir_deg = d44.wind_dir;
            ac.wind_valid = true;
            ac.wind_src = kWxSrcBds44;
        }
        if (d44.pres_st) {
            ac.static_p_hpa = d44.pres_hpa;
            ac.static_p_valid = true;
        }
        if (d44.turb_st) {
            ac.turb_lvl = d44.turb_lvl;
            ac.turb_valid = true;
        }
        if (d44.hum_st) {
            ac.hum_pct = d44.hum_pct;
            ac.hum_valid = true;
        }
        ac.bds_mask |= kBdsFlag44;
        if (ac.ehs_hits < 65535u) ++ac.ehs_hits;
        return true;
    }

    return false;
}

bool decode_acas_frame(const uint8_t* raw, uint8_t df, EhsAircraft& ac) {
    if ((raw[1] & 0x18u) != 0u || (raw[2] & 0x60u) != 0u) {
        return false;
    }
    if (df == 16u && (raw[0] & 0x03u) != 0u) {
        return false;
    }

    int32_t alt = 0;
    if (decode_ac13_altitude(raw, alt)) {
        ac.alt_ft = alt;
        ac.alt_valid = true;
    }

    ac.acas_sl = static_cast<uint8_t>((raw[1] >> 5) & 0x07u);
    ac.acas_ri = static_cast<uint8_t>(((raw[1] & 0x07u) << 1) | ((raw[2] >> 7) & 0x01u));
    ac.acas_sl_valid = true;
    ac.bds_mask |= kBdsFlagAcas;

    if (df == 16u && raw[4] == 0x30u) {
        return parse_acas_ra_payload(raw + 4u, ac);
    }
    return false;
}

}  // namespace ui::external_app::ehs_rx
