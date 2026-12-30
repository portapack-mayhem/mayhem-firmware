#include "iridium_dsp.hpp"

#include <cstring>

namespace iridium {

namespace {

constexpr uint16_t kBchPoly = 1207u;

constexpr int8_t kUwSign[12] = {
    1, -1, -1, -1, -1, 1, 1, 1, -1, 1, 1, -1};

constexpr uint8_t kDqpskMap[2][4] = {
    {0u, 2u, 3u, 1u},
    {0u, 1u, 3u, 2u},
};

constexpr int16_t kCosQuarter[65] = {
    16384, 16379, 16364, 16340, 16305, 16261, 16207, 16143,
    16069, 15986, 15893, 15791, 15679, 15557, 15426, 15286,
    15137, 14978, 14811, 14635, 14449, 14256, 14053, 13842,
    13623, 13395, 13160, 12916, 12665, 12406, 12140, 11866,
    11585, 11297, 11003, 10702, 10394, 10080, 9760, 9434,
    9102, 8765, 8423, 8076, 7723, 7366, 7005, 6639,
    6270, 5897, 5520, 5139, 4756, 4370, 3981, 3590,
    3196, 2801, 2404, 2006, 1606, 1205, 804, 402,
    0};

inline int32_t iabs32(int32_t v) {
    return (v < 0) ? -v : v;
}

inline int16_t clamp_s16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    return static_cast<int16_t>(v);
}

inline int16_t log10_approx_x10(uint32_t val) {
    if (val == 0u) {
        return 0;
    }
    const uint32_t msb = 31u - static_cast<uint32_t>(__builtin_clz(val));
    const uint32_t norm = (msb >= 8u) ? (val >> (msb - 8u)) : (val << (8u - msb));
    const uint32_t frac = norm & 0xFFu;
    const int32_t log2_q8 = static_cast<int32_t>((msb << 8) + frac + ((frac * (256u - frac)) >> 10));
    return static_cast<int16_t>((log2_q8 * 77) >> 8);
}

uint16_t bch_rem31(uint32_t val31) {
    uint32_t r = val31 & 0x7FFFFFFFu;
    for (int32_t i = 30; i >= 10; --i) {
        if ((r >> i) & 1u) {
            r ^= static_cast<uint32_t>(kBchPoly) << (i - 10);
        }
    }
    return static_cast<uint16_t>(r & 0x3FFu);
}

uint8_t parity31(uint32_t x) {
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return static_cast<uint8_t>(x & 1u);
}

bool bch_repair_32(uint32_t word32, const uint16_t* syn1, uint32_t& out_data21, uint8_t& out_errs) {
    uint32_t w31 = (word32 >> 1) & 0x7FFFFFFFu;
    const uint8_t p_rx = static_cast<uint8_t>(word32 & 1u);
    const uint16_t s = bch_rem31(w31);
    uint8_t errs = 0u;

    if (s == 0u) {
        if (parity31(w31) != p_rx) {
            errs = 1u;
        }
    } else {
        bool fixed = false;
        for (uint32_t i = 0u; i < 31u; ++i) {
            if (syn1[i] == s) {
                w31 ^= (1u << i);
                errs = 1u;
                fixed = true;
                break;
            }
        }
        if (!fixed) {
            for (uint32_t i = 0u; i < 31u && !fixed; ++i) {
                const uint16_t si = syn1[i];
                for (uint32_t j = i + 1u; j < 31u; ++j) {
                    if (static_cast<uint16_t>(si ^ syn1[j]) == s) {
                        w31 ^= (1u << i) | (1u << j);
                        errs = 2u;
                        fixed = true;
                        break;
                    }
                }
            }
        }
        if (!fixed || parity31(w31) != p_rx) {
            return false;
        }
    }

    out_data21 = (w31 >> 10) & 0x1FFFFFu;
    out_errs = errs;
    return true;
}

int16_t unpack_signed12(uint32_t raw) {
    raw &= 0xFFFu;
    return (raw >= 2048u) ? static_cast<int16_t>(static_cast<int32_t>(raw) - 4096) : static_cast<int16_t>(raw);
}

void derotate_block(const complex16_t* in,
                    complex16_t* out,
                    size_t count,
                    int32_t cfo_hz) {
    const uint32_t dphase_q16 = static_cast<uint32_t>(cfo_hz * 21475);
    uint32_t ph_acc = 0u;
    for (size_t i = 0u; i < count; ++i) {
        const uint16_t ph = static_cast<uint16_t>(ph_acc >> 16);
        const int32_t cs = cos_q14(ph);
        const int32_t sn = sin_q14(ph);
        const int32_t ri = in[i].real();
        const int32_t rq = in[i].imag();
        const int32_t oi = (ri * cs + rq * sn) >> 14;
        const int32_t oq = (rq * cs - ri * sn) >> 14;
        out[i] = {clamp_s16(oi), clamp_s16(oq)};
        ph_acc += dphase_q16;
    }
}

int32_t estimate_cfo_lag(const complex16_t* buf, size_t start, size_t len, size_t lag) {
    int32_t cre = 0;
    int32_t cim = 0;
    for (size_t i = start; i + lag < start + len; ++i) {
        const int32_t a_i = buf[i].real() >> 3;
        const int32_t a_q = buf[i].imag() >> 3;
        const int32_t b_i = buf[i + lag].real() >> 3;
        const int32_t b_q = buf[i + lag].imag() >> 3;
        cre += (a_i * b_i + a_q * b_q) >> 4;
        cim += (a_i * b_q - a_q * b_i) >> 4;
    }
    const int32_t ang16 = fast_atan2_deg16(cim, cre);
    const int32_t max_hz = static_cast<int32_t>(kDecimFs / (2u * lag));
    return static_cast<int32_t>((static_cast<int64_t>(ang16) * max_hz) >> 15);
}

bool try_parse_ira_96(const uint8_t* bits96,
                      const uint16_t* syn1,
                      uint8_t max_total_errs,
                      IraPacket& pkt) {
    uint32_t d[3];
    uint8_t total_errs = 0u;
    for (uint8_t b = 0u; b < 3u; ++b) {
        uint32_t w32 = 0u;
        for (uint8_t k = 0u; k < 16u; ++k) {
            const uint8_t base = static_cast<uint8_t>(94u - 2u * b - 6u * k);
            w32 = (w32 << 2) | (static_cast<uint32_t>(bits96[base] & 1u) << 1) | (bits96[base + 1u] & 1u);
        }
        uint8_t e = 0u;
        if (!bch_repair_32(w32, syn1, d[b], e)) {
            return false;
        }
        total_errs = static_cast<uint8_t>(total_errs + e);
        if (total_errs > max_total_errs) {
            return false;
        }
    }

    const uint64_t b63 = (static_cast<uint64_t>(d[0]) << 42) |
                         (static_cast<uint64_t>(d[1]) << 21) |
                         static_cast<uint64_t>(d[2]);

    const uint8_t sat_id = static_cast<uint8_t>((b63 >> 56) & 0x7Fu);
    const uint8_t beam_id = static_cast<uint8_t>((b63 >> 50) & 0x3Fu);
    const int16_t rx = unpack_signed12(static_cast<uint32_t>((b63 >> 38) & 0xFFFu));
    const int16_t ry = unpack_signed12(static_cast<uint32_t>((b63 >> 26) & 0xFFFu));
    const int16_t rz = unpack_signed12(static_cast<uint32_t>((b63 >> 14) & 0xFFFu));
    const uint8_t ra_int = static_cast<uint8_t>((b63 >> 7) & 0x7Fu);
    const uint8_t slot = static_cast<uint8_t>((b63 >> 6) & 1u);

    if (beam_id == 0u || beam_id > 48u || sat_id == 0u || sat_id > 120u) {
        return false;
    }

    const int32_t x_km = static_cast<int32_t>(rx) * 4;
    const int32_t y_km = static_cast<int32_t>(ry) * 4;
    const int32_t z_km = static_cast<int32_t>(rz) * 4;

    const uint32_t r2 = static_cast<uint32_t>(x_km * x_km + y_km * y_km + z_km * z_km);
    const uint32_t r_km = isqrt32(r2);
    if (r_km < 7000u || r_km > 7360u) {
        return false;
    }

    const uint32_t xy_km = isqrt32(static_cast<uint32_t>(x_km * x_km + y_km * y_km));
    const int32_t lat16 = fast_atan2_deg16(z_km, static_cast<int32_t>(xy_km));
    const int32_t lon16 = fast_atan2_deg16(y_km, x_km);
    const int32_t lat_x100 = (lat16 * 18000) >> 15;
    const int32_t lon_x100 = (lon16 * 18000) >> 15;

    pkt.sat_id = sat_id;
    pkt.beam_id = beam_id;
    pkt.pos_x_km = static_cast<int16_t>(x_km);
    pkt.pos_y_km = static_cast<int16_t>(y_km);
    pkt.pos_z_km = static_cast<int16_t>(z_km);
    pkt.radius_km = static_cast<uint16_t>(r_km);
    pkt.alt_km = static_cast<int16_t>(static_cast<int32_t>(r_km) - 6371);
    pkt.lat_deg_x100 = static_cast<int16_t>(lat_x100);
    pkt.lon_deg_x100 = static_cast<int16_t>(lon_x100);
    pkt.ra_interval = ra_int;
    pkt.slot = slot;
    pkt.bch_errors = total_errs;
    return true;
}

bool try_parse_page_64(const uint8_t* bits64,
                       const uint16_t* syn1,
                       uint32_t& out_tmsi,
                       uint8_t& out_msc_id,
                       bool& out_is_end) {
    uint32_t d[2];
    uint8_t total_errs = 0u;
    for (uint8_t b = 0u; b < 2u; ++b) {
        uint32_t w32 = 0u;
        for (uint8_t k = 0u; k < 16u; ++k) {
            const uint8_t base = static_cast<uint8_t>(62u - 2u * b - 4u * k);
            w32 = (w32 << 2) | (static_cast<uint32_t>(bits64[base] & 1u) << 1) | (bits64[base + 1u] & 1u);
        }
        uint8_t e = 0u;
        if (!bch_repair_32(w32, syn1, d[b], e)) {
            return false;
        }
        total_errs = static_cast<uint8_t>(total_errs + e);
        if (total_errs > 1u) {
            return false;
        }
    }

    const uint64_t p42 = (static_cast<uint64_t>(d[0]) << 21) | static_cast<uint64_t>(d[1]);
    const uint32_t tmsi = static_cast<uint32_t>((p42 >> 10) & 0xFFFFFFFFu);
    const uint8_t msc_id = static_cast<uint8_t>((p42 >> 2) & 0x3Fu);

    if (tmsi == 0xFFFFFFFFu || tmsi == 0u) {
        out_is_end = true;
        out_tmsi = 0u;
        out_msc_id = 0u;
        return true;
    }

    out_is_end = false;
    out_tmsi = tmsi;
    out_msc_id = msc_id;
    return true;
}

inline uint8_t demod_dqpsk_dibit(const complex16_t& prev,
                                 const complex16_t& cur,
                                 uint8_t mode) {
    const int32_t dre = static_cast<int32_t>(prev.real()) * cur.real() +
                        static_cast<int32_t>(prev.imag()) * cur.imag();
    const int32_t dim = static_cast<int32_t>(prev.real()) * cur.imag() -
                        static_cast<int32_t>(prev.imag()) * cur.real();
    uint8_t q = 0u;
    if (iabs32(dre) >= iabs32(dim)) {
        q = (dre >= 0) ? 0u : 2u;
    } else {
        q = (dim >= 0) ? 1u : 3u;
    }
    return kDqpskMap[mode][q];
}

}  // namespace

int16_t cos_q14(uint16_t phase) {
    const uint8_t idx = static_cast<uint8_t>(phase >> 8);
    if (idx <= 64u) {
        return kCosQuarter[idx];
    }
    if (idx <= 128u) {
        return static_cast<int16_t>(-kCosQuarter[128u - idx]);
    }
    if (idx <= 192u) {
        return static_cast<int16_t>(-kCosQuarter[idx - 128u]);
    }
    return kCosQuarter[256u - idx];
}

int16_t sin_q14(uint16_t phase) {
    return cos_q14(static_cast<uint16_t>(phase - 16384u));
}

int32_t fast_atan2_deg16(int32_t y, int32_t x) {
    if (x == 0 && y == 0) {
        return 0;
    }
    uint32_t ax = (x < 0) ? (0u - static_cast<uint32_t>(x)) : static_cast<uint32_t>(x);
    uint32_t ay = (y < 0) ? (0u - static_cast<uint32_t>(y)) : static_cast<uint32_t>(y);
    while (ax >= (1u << 19) || ay >= (1u << 19) || (ax + ay) >= (1u << 19)) {
        ax >>= 1;
        ay >>= 1;
    }
    const int32_t sx = (x < 0) ? -static_cast<int32_t>(ax) : static_cast<int32_t>(ax);
    const int32_t sy = static_cast<int32_t>(ay);
    int32_t angle = 0;
    if (x >= 0) {
        const int32_t num = (sx - sy) * 4096;
        const int32_t den = sx + sy;
        const int32_t r = (den != 0) ? (num / den) : 0;
        angle = 8192 - ((8192 * r) >> 12);
    } else {
        const int32_t num = (sx + sy) * 4096;
        const int32_t den = sy - sx;
        const int32_t r = (den != 0) ? (num / den) : 0;
        angle = 24576 - ((8192 * r) >> 12);
    }
    return (y < 0) ? -angle : angle;
}

uint32_t isqrt32(uint32_t n) {
    uint32_t x = n;
    uint32_t r = 0u;
    uint32_t bit = 1u << 30;
    while (bit > x) {
        bit >>= 2;
    }
    while (bit != 0u) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

int8_t rssi_dbm_from_power(uint32_t mean_pwr) {
    if (mean_pwr == 0u) {
        return -120;
    }
    const int32_t db_x10 = log10_approx_x10(mean_pwr);
    int32_t dbm = (db_x10 / 10) - 135;
    if (dbm < -120) dbm = -120;
    if (dbm > -20) dbm = -20;
    return static_cast<int8_t>(dbm);
}

void init_bch_table(WorkScratch& scratch) {
    if (scratch.syn_ready) {
        return;
    }
    for (uint32_t i = 0u; i < 31u; ++i) {
        scratch.syn1[i] = bch_rem31(1u << i);
    }
    scratch.syn_ready = true;
}

bool decode_ira_burst(const complex16_t* samples,
                      size_t count,
                      int8_t burst_rssi_dbm,
                      WorkScratch& scratch,
                      IraPacket& out_pkt) {
    if (count < 1200u) {
        return false;
    }
    init_bch_table(scratch);

    uint32_t best_cw_score = 0u;
    uint32_t best_cw_pwr = 1u;
    size_t best_cw_start = 64u;
    for (size_t pos = 0u; pos + 256u < 960u; pos += 32u) {
        int32_t cre = 0;
        int32_t cim = 0;
        uint32_t pwr = 0u;
        for (size_t i = pos; i + 1u < pos + 256u; ++i) {
            const int32_t ai = samples[i].real() >> 3;
            const int32_t aq = samples[i].imag() >> 3;
            const int32_t bi = samples[i + 1u].real() >> 3;
            const int32_t bq = samples[i + 1u].imag() >> 3;
            cre += (ai * bi + aq * bq) >> 4;
            cim += (ai * bq - aq * bi) >> 4;
            pwr += static_cast<uint32_t>((ai * ai + aq * aq) >> 4);
        }
        const uint32_t mag = static_cast<uint32_t>(iabs32(cre) + iabs32(cim));
        if (mag > best_cw_score) {
            best_cw_score = mag;
            best_cw_pwr = pwr + 1u;
            best_cw_start = pos;
        }
    }

    if (best_cw_score < 128u || best_cw_score * 3u < best_cw_pwr) {
        return false;
    }

    int32_t cfo_hz = estimate_cfo_lag(samples, best_cw_start, 256u, 1u);
    if (cfo_hz > 65000 || cfo_hz < -65000) {
        return false;
    }

    derotate_block(samples, scratch.work, count, cfo_hz);
    const int32_t err8 = estimate_cfo_lag(scratch.work, best_cw_start, 256u, 8u);
    cfo_hz += err8;
    derotate_block(samples, scratch.work, count, cfo_hz);
    const int32_t err32 = estimate_cfo_lag(scratch.work, best_cw_start, 256u, 32u);
    cfo_hz += err32;
    derotate_block(samples, scratch.work, count, cfo_hz);

    const size_t mf_len = count - kSps;
    int32_t run_i = 0;
    int32_t run_q = 0;
    for (size_t i = 0u; i < kSps; ++i) {
        run_i += scratch.work[i].real();
        run_q += scratch.work[i].imag();
    }
    for (size_t i = 0u; i < mf_len; ++i) {
        const complex16_t old = scratch.work[i];
        scratch.work[i] = {clamp_s16(run_i >> 3), clamp_s16(run_q >> 3)};
        run_i += scratch.work[i + kSps].real() - old.real();
        run_q += scratch.work[i + kSps].imag() - old.imag();
    }

    const size_t search_lo = (best_cw_start + 128u < mf_len) ? (best_cw_start + 128u) : 0u;
    const size_t max_uw_pos = (mf_len > 62u * kSps) ? (mf_len - 62u * kSps) : 0u;
    const size_t search_hi = (best_cw_start + 640u < max_uw_pos) ? (best_cw_start + 640u) : max_uw_pos;
    if (search_lo >= search_hi) {
        return false;
    }

    uint32_t best_uw_mag = 0u;
    uint32_t avg_uw_mag = 0u;
    size_t best_uw_pos = search_lo;
    uint32_t tested = 0u;

    for (size_t pos = search_lo; pos < search_hi; ++pos) {
        int32_t si = 0;
        int32_t sq = 0;
        for (uint32_t k = 0u; k < 12u; ++k) {
            const auto& sym = scratch.work[pos + k * kSps];
            if (kUwSign[k] > 0) {
                si += sym.real();
                sq += sym.imag();
            } else {
                si -= sym.real();
                sq -= sym.imag();
            }
        }
        const uint32_t mag = static_cast<uint32_t>(iabs32(si) + iabs32(sq));
        avg_uw_mag += mag >> 4;
        ++tested;
        if (mag > best_uw_mag) {
            best_uw_mag = mag;
            best_uw_pos = pos;
        }
    }

    const uint32_t mean_mag = (tested > 0u) ? ((avg_uw_mag / tested) << 4) + 1u : 1u;
    if (best_uw_mag < mean_mag * 3u) {
        return false;
    }

    if (best_uw_pos < 16u * kSps) {
        return false;
    }

    int32_t pre_i = 0;
    int32_t pre_q = 0;
    for (uint32_t k = 1u; k <= 16u; ++k) {
        pre_i += scratch.work[best_uw_pos - k * kSps].real();
        pre_q += scratch.work[best_uw_pos - k * kSps].imag();
    }
    pre_i >>= 4;
    pre_q >>= 4;
    if (iabs32(pre_i) + iabs32(pre_q) < 16) {
        return false;
    }

    uint8_t pre_match = 0u;
    for (uint32_t k = 1u; k <= 16u; ++k) {
        const auto& sym = scratch.work[best_uw_pos - k * kSps];
        const int32_t dot = static_cast<int32_t>(sym.real()) * pre_i + static_cast<int32_t>(sym.imag()) * pre_q;
        if (dot > 0) {
            ++pre_match;
        }
    }
    if (pre_match < 14u) {
        return false;
    }

    uint8_t uw_match = 0u;
    for (uint32_t k = 0u; k < 12u; ++k) {
        const auto& sym = scratch.work[best_uw_pos + k * kSps];
        const int32_t dot = static_cast<int32_t>(sym.real()) * pre_i + static_cast<int32_t>(sym.imag()) * pre_q;
        const bool expect_pos = (kUwSign[k] > 0);
        if ((expect_pos && dot > 0) || (!expect_pos && dot < 0)) {
            ++uw_match;
        }
    }
    if (uw_match < 11u) {
        return false;
    }

    int32_t snr = (log10_approx_x10(best_uw_mag) - log10_approx_x10(mean_mag)) * 2 / 10;
    if (snr < 0) snr = 0;
    if (snr > 40) snr = 40;

    uint8_t bits96[96];
    for (int32_t off = 0; off < 3; ++off) {
        const int32_t adj = (off == 0) ? 0 : ((off == 1) ? -1 : 1);
        const int32_t p_i = static_cast<int32_t>(best_uw_pos) + adj;
        if (p_i < 0 || static_cast<size_t>(p_i) + 60u * kSps >= mf_len) {
            continue;
        }
        const size_t upos = static_cast<size_t>(p_i);

        for (uint8_t mode = 0u; mode < 2u; ++mode) {
            complex16_t prev = scratch.work[upos + 11u * kSps];
            for (uint32_t k = 0u; k < 48u; ++k) {
                const complex16_t cur = scratch.work[upos + (12u + k) * kSps];
                const uint8_t dibit = demod_dqpsk_dibit(prev, cur, mode);
                bits96[k << 1] = static_cast<uint8_t>((dibit >> 1) & 1u);
                bits96[(k << 1) + 1u] = static_cast<uint8_t>(dibit & 1u);
                prev = cur;
            }

            IraPacket pkt{};
            const uint8_t max_errs = (mode == 0u) ? 2u : 1u;
            if (try_parse_ira_96(bits96, scratch.syn1, max_errs, pkt)) {
                pkt.doppler_hz = cfo_hz;
                pkt.rssi_dbm = burst_rssi_dbm;
                pkt.snr_db = static_cast<int8_t>(snr);
                pkt.flags = (mode != 0u) ? kFlagModeAlt : 0u;

                uint8_t active_pages = 0u;
                uint32_t first_tmsi = 0u;
                uint8_t first_msc = 0u;
                bool pages_valid = false;
                bool saw_end = false;

                for (uint32_t blk = 0u; blk < 8u; ++blk) {
                    const size_t sym_base = 60u + blk * 32u;
                    if (upos + (sym_base + 32u) * kSps > mf_len) {
                        break;
                    }
                    for (uint32_t k = 0u; k < 32u; ++k) {
                        const complex16_t cur = scratch.work[upos + (sym_base + k) * kSps];
                        const uint8_t dibit = demod_dqpsk_dibit(prev, cur, mode);
                        bits96[k << 1] = static_cast<uint8_t>((dibit >> 1) & 1u);
                        bits96[(k << 1) + 1u] = static_cast<uint8_t>(dibit & 1u);
                        prev = cur;
                    }
                    uint32_t tmsi = 0u;
                    uint8_t msc_id = 0u;
                    bool is_end = false;
                    if (!try_parse_page_64(bits96, scratch.syn1, tmsi, msc_id, is_end)) {
                        pages_valid = false;
                        saw_end = false;
                        break;
                    }
                    if (is_end) {
                        pages_valid = true;
                        saw_end = true;
                        break;
                    }
                    if (active_pages == 0u) {
                        first_tmsi = tmsi;
                        first_msc = msc_id;
                    }
                    ++active_pages;
                    pages_valid = true;
                }

                if (pages_valid && (saw_end || active_pages == 8u)) {
                    pkt.flags = static_cast<uint8_t>(pkt.flags | kFlagPagesValid);
                    pkt.page_count = active_pages;
                    pkt.last_tmsi = first_tmsi;
                    pkt.last_msc_id = first_msc;
                } else {
                    pkt.page_count = 0u;
                    pkt.last_tmsi = 0u;
                    pkt.last_msc_id = 0u;
                }

                out_pkt = pkt;
                return true;
            }
        }
    }

    return false;
}

}  // namespace iridium
