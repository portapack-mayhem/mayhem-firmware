#include "lte_dsp.hpp"

#include "fxpt_atan2.hpp"
#include "sine_table_int8.hpp"

#include <cstring>

namespace lte {

namespace {

static constexpr int16_t kCos128[64] = {
    32767, 32728, 32609, 32412, 32137, 31785, 31356, 30852,
    30273, 29621, 28898, 28105, 27245, 26319, 25329, 24279,
    23170, 22005, 20787, 19519, 18204, 16846, 15446, 14010,
    12539, 11039, 9512, 7962, 6393, 4808, 3212, 1608,
    0, -1608, -3212, -4808, -6393, -7962, -9512, -11039,
    -12539, -14010, -15446, -16846, -18204, -19519, -20787, -22005,
    -23170, -24279, -25329, -26319, -27245, -28105, -28898, -29621,
    -30273, -30852, -31356, -31785, -32137, -32412, -32609, -32728};

static constexpr int16_t kSin128[64] = {
    0, 1608, 3212, 4808, 6393, 7962, 9512, 11039,
    12539, 14010, 15446, 16846, 18204, 19519, 20787, 22005,
    23170, 24279, 25329, 26319, 27245, 28105, 28898, 29621,
    30273, 30852, 31356, 31785, 32137, 32412, 32609, 32728,
    32767, 32728, 32609, 32412, 32137, 31785, 31356, 30852,
    30273, 29621, 28898, 28105, 27245, 26319, 25329, 24279,
    23170, 22005, 20787, 19519, 18204, 16846, 15446, 14010,
    12539, 11039, 9512, 7962, 6393, 4808, 3212, 1608};

static constexpr int16_t kZcCos63[63] = {
    16384, 16303, 16059, 15656, 15097, 14389, 13537, 12551,
    11440, 10215, 8889, 7475, 5986, 4437, 2845, 1224,
    -408, -2037, -3646, -5218, -6739, -8192, -9564, -10841,
    -12010, -13060, -13980, -14761, -15396, -15877, -16201, -16364,
    -16364, -16201, -15877, -15396, -14761, -13980, -13060, -12010,
    -10841, -9564, -8192, -6739, -5218, -3646, -2037, -408,
    1224, 2845, 4437, 5986, 7475, 8889, 10215, 11440,
    12551, 13537, 14389, 15097, 15656, 16059, 16303};

static constexpr int16_t kZcSin63[63] = {
    0, -1631, -3246, -4829, -6364, -7836, -9229, -10531,
    -11729, -12810, -13763, -14580, -15251, -15772, -16135, -16338,
    -16379, -16257, -15973, -15531, -14934, -14189, -13303, -12284,
    -11144, -9893, -8543, -7109, -5604, -4043, -2442, -817,
    817, 2442, 4043, 5604, 7109, 8543, 9893, 11144,
    12284, 13303, 14189, 14934, 15531, 15973, 16257, 16379,
    16338, 16135, 15772, 15251, 14580, 13763, 12810, 11729,
    10531, 9229, 7836, 6364, 4829, 3246, 1631};

static constexpr uint8_t kPssRoots[3] = {25u, 29u, 34u};

static constexpr int8_t kSTilde[31] = {
    1, 1, 1, 1, -1, 1, 1, -1, 1, -1, -1, 1, 1, -1, -1, -1,
    -1, -1, 1, 1, 1, -1, -1, 1, -1, -1, -1, 1, -1, 1, -1};

static constexpr int8_t kCTilde[31] = {
    1, 1, 1, 1, -1, 1, -1, 1, -1, -1, -1, 1, -1, -1, 1, 1,
    1, -1, -1, -1, -1, -1, 1, 1, -1, -1, 1, -1, 1, 1, -1};

static constexpr int8_t kZTilde[31] = {
    1, 1, 1, 1, -1, -1, -1, 1, 1, -1, -1, 1, -1, -1, -1, -1,
    -1, 1, -1, 1, 1, 1, -1, 1, 1, -1, 1, -1, 1, -1, -1};

static constexpr uint8_t kPbchInterleave40[40] = {
    9, 25, 17, 1, 33, 13, 29, 21, 5, 37, 11, 27, 19, 3, 35, 15,
    31, 23, 7, 39, 8, 24, 16, 0, 32, 12, 28, 20, 4, 36, 10, 26,
    18, 2, 34, 14, 30, 22, 6, 38};

static constexpr uint8_t kTbccG0 = 0x6Du;
static constexpr uint8_t kTbccG1 = 0x4Fu;
static constexpr uint8_t kTbccG2 = 0x57u;

inline size_t pss_bin_for_idx(size_t n) {
    return (n < 31u) ? (97u + n) : (n - 30u);
}

inline size_t rb6_bin_for_idx(size_t k) {
    return (k < 36u) ? (92u + k) : (k - 35u);
}

inline int8_t clamp_s8(int32_t v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return static_cast<int8_t>(v);
}

int8_t ratio_to_db(uint32_t num, uint32_t den, int8_t min_db, int8_t max_db) {
    if (den == 0u) return max_db;
    if (num == 0u) return min_db;
    int32_t shift = 0;
    uint32_t n = num;
    uint32_t d = den;
    while (n >= (d << 1) && shift < 24) {
        d <<= 1;
        ++shift;
    }
    while (n < d && shift > -24) {
        n <<= 1;
        --shift;
    }
    const int32_t frac = (d > 0u) ? static_cast<int32_t>(((n - d) * 3u) / d) : 0;
    int32_t db = shift * 3 + frac;
    if (db > max_db) db = max_db;
    if (db < min_db) db = min_db;
    return static_cast<int8_t>(db);
}

int16_t power_to_dbm_lte(uint32_t mean_p) {
    if (mean_p == 0u) return -140;
    uint32_t v = mean_p;
    int32_t msb = 0;
    while (v > 1u) {
        v >>= 1;
        ++msb;
    }
    const int32_t frac = (msb >= 2) ? static_cast<int32_t>(((mean_p >> (msb - 2)) & 3u) * 3u / 4u) : 0;
    int32_t dbm = -136 + msb * 3 + frac;
    if (dbm > -30) dbm = -30;
    if (dbm < -140) dbm = -140;
    return static_cast<int16_t>(dbm);
}

void extract_ofdm_symbol_fft(
    const complex8_t* cap,
    int32_t sym_start,
    int32_t ref_pos,
    int32_t cfo_step_32,
    complex16_t out[128]) {
    uint32_t phase = static_cast<uint32_t>(static_cast<int64_t>(sym_start - ref_pos) * static_cast<int64_t>(cfo_step_32));
    const uint32_t step = static_cast<uint32_t>(cfo_step_32);
    for (size_t i = 0u; i < 128u; ++i) {
        const int32_t xi = static_cast<int32_t>(cap[sym_start + static_cast<int32_t>(i)].real()) << 7;
        const int32_t xq = static_cast<int32_t>(cap[sym_start + static_cast<int32_t>(i)].imag()) << 7;
        const uint8_t sin_idx = static_cast<uint8_t>((phase >> 24) & 0xFFu);
        const uint8_t cos_idx = static_cast<uint8_t>((sin_idx + 64u) & 0xFFu);
        const int32_t cs = sine_table_i8[cos_idx];
        const int32_t sn = sine_table_i8[sin_idx];
        const int32_t ri = (xi * cs + xq * sn) >> 7;
        const int32_t rq = (xq * cs - xi * sn) >> 7;
        out[i] = {static_cast<int16_t>(ri), static_cast<int16_t>(rq)};
        phase += step;
    }
    fft_128(out, false);
}

struct GoldPrbs {
    uint32_t x1{1u};
    uint32_t x2{0u};

    void init(uint32_t c_init) {
        x1 = 1u;
        x2 = c_init & 0x7FFFFFFFu;
        for (uint32_t i = 0u; i < 1600u; ++i) {
            next_bit();
        }
    }

    uint8_t next_bit() {
        const uint32_t out = (x1 ^ x2) & 1u;
        const uint32_t nb1 = ((x1 >> 3) ^ x1) & 1u;
        const uint32_t nb2 = ((x2 >> 3) ^ (x2 >> 2) ^ (x2 >> 1) ^ x2) & 1u;
        x1 = (x1 >> 1) | (nb1 << 30);
        x2 = (x2 >> 1) | (nb2 << 30);
        return static_cast<uint8_t>(out);
    }
};

bool lookup_nid1(uint8_t m0, uint8_t m1, uint8_t& out_nid1) {
    if (m0 >= m1 || m1 >= 31u) {
        return false;
    }
    for (uint8_t nid1 = 0u; nid1 < 168u; ++nid1) {
        const uint32_t qp = nid1 / 30u;
        const uint32_t q = (nid1 + qp * (qp + 1u) / 2u) / 30u;
        const uint32_t mp = nid1 + q * (q + 1u) / 2u;
        const uint8_t tm0 = static_cast<uint8_t>(mp % 31u);
        const uint8_t tm1 = static_cast<uint8_t>((tm0 + (mp / 31u) + 1u) % 31u);
        if (tm0 == m0 && tm1 == m1) {
            out_nid1 = nid1;
            return true;
        }
    }
    return false;
}

uint16_t crc16_lte(const uint8_t bits[24]) {
    uint16_t crc = 0u;
    for (size_t i = 0u; i < 24u; ++i) {
        const uint16_t fb = ((crc >> 15) & 1u) ^ (bits[i] & 1u);
        crc = static_cast<uint16_t>(crc << 1);
        if (fb) {
            crc ^= 0x1021u;
        }
    }
    return crc;
}

static_assert(((kTbccG0 & 0x40u) != 0u) &&
                  ((kTbccG1 & 0x40u) != 0u) &&
                  ((kTbccG2 & 0x40u) != 0u),
              "TBCC generators must all include bit 6 for opposite-sign branch metric shortcut");

constexpr uint8_t tbcc_parity7(uint8_t x) {
    x = static_cast<uint8_t>(x ^ (x >> 4));
    x = static_cast<uint8_t>(x ^ (x >> 2));
    x = static_cast<uint8_t>(x ^ (x >> 1));
    return static_cast<uint8_t>(x & 1u);
}

constexpr uint8_t tbcc_out_byte(uint8_t reg) {
    const uint8_t b0 = tbcc_parity7(static_cast<uint8_t>(reg & kTbccG0));
    const uint8_t b1 = tbcc_parity7(static_cast<uint8_t>(reg & kTbccG1));
    const uint8_t b2 = tbcc_parity7(static_cast<uint8_t>(reg & kTbccG2));
    return static_cast<uint8_t>((b0 << 2) | (b1 << 1) | b2);
}

struct TbccOutTable {
    uint8_t v[64];
};

constexpr TbccOutTable make_tbcc_out_table() {
    TbccOutTable t{};
    for (uint32_t ns = 0u; ns < 64u; ++ns) {
        t.v[ns] = tbcc_out_byte(static_cast<uint8_t>(ns));
    }
    return t;
}

constexpr TbccOutTable kTbccOut = make_tbcc_out_table();

bool decode_pbch_tbcc(
    const int32_t* soft_flat,
    int32_t* metric,
    int32_t* next_metric,
    uint64_t trace[120],
    uint8_t out_bits[40]) {
    static constexpr size_t kN = 40u;
    static constexpr size_t kSteps = kN * 3u;

    std::memset(metric, 0, 64u * sizeof(int32_t));
    std::memset(next_metric, 0, 64u * sizeof(int32_t));

    for (size_t step = 0u; step < kSteps; ++step) {
        const size_t t = step % kN;
        const int32_t s0 = soft_flat[t];
        const int32_t s1 = soft_flat[kN + t];
        const int32_t s2 = soft_flat[kN * 2u + t];
        const int32_t bm_lut[8] = {
            s0 + s1 + s2,
            s0 + s1 - s2,
            s0 - s1 + s2,
            s0 - s1 - s2,
            -s0 + s1 + s2,
            -s0 + s1 - s2,
            -s0 - s1 + s2,
            -s0 - s1 - s2,
        };

        uint32_t mask_lo = 0u;
        for (uint32_t ns = 0u; ns < 32u; ++ns) {
            const uint32_t ps0 = ns >> 1;
            const int32_t bm = bm_lut[kTbccOut.v[ns]];
            const int32_t m0 = metric[ps0] + bm;
            const int32_t m1 = metric[ps0 | 32u] - bm;
            if (m1 > m0) {
                next_metric[ns] = m1;
                mask_lo |= (1u << ns);
            } else {
                next_metric[ns] = m0;
            }
        }

        uint32_t mask_hi = 0u;
        for (uint32_t ns = 32u; ns < 64u; ++ns) {
            const uint32_t ps0 = ns >> 1;
            const int32_t bm = bm_lut[kTbccOut.v[ns]];
            const int32_t m0 = metric[ps0] + bm;
            const int32_t m1 = metric[ps0 | 32u] - bm;
            if (m1 > m0) {
                next_metric[ns] = m1;
                mask_hi |= (1u << (ns - 32u));
            } else {
                next_metric[ns] = m0;
            }
        }

        trace[step] = static_cast<uint64_t>(mask_lo) | (static_cast<uint64_t>(mask_hi) << 32);
        int32_t max_m = next_metric[0];
        for (size_t s = 1u; s < 64u; ++s) {
            if (next_metric[s] > max_m) max_m = next_metric[s];
        }
        for (size_t s = 0u; s < 64u; ++s) {
            metric[s] = next_metric[s] - max_m;
        }
    }

    uint32_t best_state = 0u;
    int32_t best_m = metric[0];
    for (uint32_t s = 1u; s < 64u; ++s) {
        if (metric[s] > best_m) {
            best_m = metric[s];
            best_state = s;
        }
    }

    uint32_t state = best_state;
    for (size_t step = kSteps; step > kN; --step) {
        const size_t idx = step - 1u;
        const uint32_t bit = state & 1u;
        if (idx < kN * 2u) {
            out_bits[idx - kN] = static_cast<uint8_t>(bit);
        }
        const uint32_t prev_hi = static_cast<uint32_t>((trace[idx] >> state) & 1ULL);
        state = (state >> 1) | (prev_hi << 5);
    }

    uint32_t end_state = 0u;
    for (size_t i = 0u; i < 6u; ++i) {
        end_state = (end_state << 1) | (out_bits[kN - 6u + i] & 1u);
    }
    return end_state == state;
}

bool try_pbch_soft_bits(
    const int8_t* eq_soft,
    size_t num_bits,
    uint16_t pci,
    uint8_t expected_tx,
    WorkScratch& scratch,
    PbchResult& out_pbch) {
    uint16_t crc_mask = 0x0000u;
    if (expected_tx == 2u) crc_mask = 0xFFFFu;
    if (expected_tx == 4u) crc_mask = 0x5555u;

    GoldPrbs prbs{};
    prbs.init(pci);

    int32_t* const acc = scratch.tmp_i;
    int32_t* const metric = &scratch.tmp_i[120];
    int32_t* const next_metric = scratch.tmp_q;

    for (uint8_t rv = 0u; rv < 4u; ++rv) {
        std::memset(acc, 0, 120u * sizeof(int32_t));
        for (size_t k = 0u; k < num_bits; ++k) {
            const uint8_t scram = prbs.next_bit();
            const int32_t sb = scram ? -static_cast<int32_t>(eq_soft[k]) : static_cast<int32_t>(eq_soft[k]);
            const size_t pos = (static_cast<size_t>(rv) * num_bits + k) % 120u;
            const size_t stream = pos / 40u;
            const size_t idx = kPbchInterleave40[pos % 40u];
            acc[stream * 40u + idx] += sb;
        }

        uint8_t dec[40]{};
        decode_pbch_tbcc(acc, metric, next_metric, scratch.trace, dec);

        uint16_t rx_crc = 0u;
        for (size_t i = 0u; i < 16u; ++i) {
            rx_crc = static_cast<uint16_t>((rx_crc << 1) | (dec[24u + i] & 1u));
        }
        const uint16_t calc_crc = static_cast<uint16_t>(crc16_lte(dec) ^ crc_mask);
        if (rx_crc == calc_crc) {
            const uint8_t bw_idx = static_cast<uint8_t>((dec[0] << 2) | (dec[1] << 1) | dec[2]);
            if (bw_idx > 5u) {
                continue;
            }
            const uint8_t phich_dur = dec[3] & 1u;
            const uint8_t phich_ng = static_cast<uint8_t>((dec[4] << 1) | dec[5]);
            uint16_t sfn_msb = 0u;
            for (size_t i = 0u; i < 8u; ++i) {
                sfn_msb = static_cast<uint16_t>((sfn_msb << 1) | (dec[6u + i] & 1u));
            }
            out_pbch.valid = true;
            out_pbch.bw_idx = bw_idx;
            out_pbch.tx_antennas = expected_tx;
            out_pbch.phich_dur = phich_dur;
            out_pbch.phich_ng = phich_ng;
            out_pbch.sfn = static_cast<uint16_t>((sfn_msb << 2) | rv);
            return true;
        }
    }
    return false;
}

void estimate_crs_port(
    const complex16_t sym_fft[128],
    uint32_t c_init,
    uint8_t v_shift,
    complex16_t h_out[72],
    uint64_t& pwr_sum,
    uint64_t& err_sum,
    uint32_t& pilot_count) {
    GoldPrbs prbs{};
    prbs.init(c_init);
    for (size_t skip = 0u; skip < 208u; ++skip) {
        prbs.next_bit();
    }

    complex16_t pilots[12]{};
    for (size_t m = 0u; m < 12u; ++m) {
        const int32_t pr = prbs.next_bit() ? -1 : 1;
        const int32_t pi = prbs.next_bit() ? -1 : 1;
        const size_t k = m * 6u + v_shift;
        const complex16_t y = sym_fft[rb6_bin_for_idx(k)];
        const int32_t hi = (static_cast<int32_t>(y.real()) * pr + static_cast<int32_t>(y.imag()) * pi) >> 1;
        const int32_t hq = (static_cast<int32_t>(y.imag()) * pr - static_cast<int32_t>(y.real()) * pi) >> 1;
        pilots[m] = {static_cast<int16_t>(hi), static_cast<int16_t>(hq)};
        pwr_sum += static_cast<uint64_t>(hi * hi + hq * hq);
        ++pilot_count;
    }

    for (size_t m = 0u; m < 11u; ++m) {
        const int32_t di = static_cast<int32_t>(pilots[m + 1u].real()) - pilots[m].real();
        const int32_t dq = static_cast<int32_t>(pilots[m + 1u].imag()) - pilots[m].imag();
        err_sum += static_cast<uint64_t>(di * di + dq * dq) >> 1;
    }

    for (size_t k = 0u; k < 72u; ++k) {
        if (k <= v_shift) {
            h_out[k] = pilots[0];
        } else {
            const size_t rel = k - v_shift;
            const size_t m = rel / 6u;
            const size_t rem = rel % 6u;
            if (m >= 11u) {
                h_out[k] = pilots[11];
            } else {
                const int32_t hi = (static_cast<int32_t>(pilots[m].real()) * static_cast<int32_t>(6u - rem) +
                                    static_cast<int32_t>(pilots[m + 1u].real()) * static_cast<int32_t>(rem)) /
                                   6;
                const int32_t hq = (static_cast<int32_t>(pilots[m].imag()) * static_cast<int32_t>(6u - rem) +
                                    static_cast<int32_t>(pilots[m + 1u].imag()) * static_cast<int32_t>(rem)) /
                                   6;
                h_out[k] = {static_cast<int16_t>(hi), static_cast<int16_t>(hq)};
            }
        }
    }
}

}  // namespace

void fft_128(complex16_t* data, bool inverse) {
    for (size_t i = 1u, j = 0u; i < 128u; ++i) {
        size_t bit = 64u;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            const complex16_t tmp = data[i];
            data[i] = data[j];
            data[j] = tmp;
        }
    }

    for (size_t len = 2u; len <= 128u; len <<= 1) {
        const size_t half = len >> 1;
        const size_t step = 128u / len;
        for (size_t i = 0u; i < 128u; i += len) {
            for (size_t j = 0u; j < half; ++j) {
                const size_t tw_idx = j * step;
                const int32_t wr = kCos128[tw_idx];
                const int32_t wi = inverse ? kSin128[tw_idx] : -kSin128[tw_idx];

                const int32_t ur = data[i + j].real();
                const int32_t ui = data[i + j].imag();
                const int32_t vr = data[i + j + half].real();
                const int32_t vi = data[i + j + half].imag();

                const int32_t tr = (vr * wr - vi * wi) >> 15;
                const int32_t ti = (vr * wi + vi * wr) >> 15;

                data[i + j] = {
                    static_cast<int16_t>((ur + tr) >> 1),
                    static_cast<int16_t>((ui + ti) >> 1)};
                data[i + j + half] = {
                    static_cast<int16_t>((ur - tr) >> 1),
                    static_cast<int16_t>((ui - ti) >> 1)};
            }
        }
    }
}

void init_pss_templates(PssTemplates& tpl, WorkScratch& scratch) {
    complex16_t* const fd_full = scratch.pbch_fft[0];
    complex16_t* const dec2_pad = scratch.pbch_fft[1];
    for (size_t r = 0u; r < 3u; ++r) {
        const uint32_t u = kPssRoots[r];
        for (size_t i = 0u; i < 128u; ++i) {
            fd_full[i] = {0, 0};
        }

        for (size_t n = 0u; n < 62u; ++n) {
            const uint32_t m = (n < 31u) ? static_cast<uint32_t>(n) : static_cast<uint32_t>(n + 1u);
            const uint32_t idx = ((u * m * (m + 1u)) >> 1) % 63u;
            const complex16_t val{kZcCos63[idx], kZcSin63[idx]};
            tpl.pss_fd[r][n] = val;
            fd_full[pss_bin_for_idx(n)] = val;
        }

        fft_128(fd_full, true);

        int32_t max_abs = 1;
        for (size_t i = 0u; i < 128u; ++i) {
            const int32_t ai = fd_full[i].real() < 0 ? -fd_full[i].real() : fd_full[i].real();
            const int32_t aq = fd_full[i].imag() < 0 ? -fd_full[i].imag() : fd_full[i].imag();
            if (ai > max_abs) max_abs = ai;
            if (aq > max_abs) max_abs = aq;
        }
        for (size_t i = 0u; i < 128u; ++i) {
            tpl.pss_td[r][i] = {
                static_cast<int16_t>((static_cast<int32_t>(fd_full[i].real()) * 8192) / max_abs),
                static_cast<int16_t>((static_cast<int32_t>(fd_full[i].imag()) * 8192) / max_abs)};
        }

        for (size_t i = 0u; i < 128u; ++i) {
            dec2_pad[i] = {0, 0};
        }
        for (size_t i = 0u; i < 64u; ++i) {
            const int32_t ri = (static_cast<int32_t>(tpl.pss_td[r][i * 2u].real()) + tpl.pss_td[r][i * 2u + 1u].real()) >> 1;
            const int32_t rq = (static_cast<int32_t>(tpl.pss_td[r][i * 2u].imag()) + tpl.pss_td[r][i * 2u + 1u].imag()) >> 1;
            dec2_pad[i] = {static_cast<int16_t>(ri), static_cast<int16_t>(rq)};
        }
        fft_128(dec2_pad, false);
        int32_t fmax = 1;
        for (size_t i = 0u; i < 128u; ++i) {
            const int32_t ai = dec2_pad[i].real() < 0 ? -dec2_pad[i].real() : dec2_pad[i].real();
            const int32_t aq = dec2_pad[i].imag() < 0 ? -dec2_pad[i].imag() : dec2_pad[i].imag();
            if (ai > fmax) fmax = ai;
            if (aq > fmax) fmax = aq;
        }
        for (size_t i = 0u; i < 128u; ++i) {
            tpl.pss_fft_dec2[r][i] = {
                static_cast<int16_t>((static_cast<int32_t>(dec2_pad[i].real()) * 16384) / fmax),
                static_cast<int16_t>(-(static_cast<int32_t>(dec2_pad[i].imag()) * 16384) / fmax)};
        }
    }
}

PssResult track_pss_fine(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t nid2,
    int32_t expected_pos,
    int32_t radius) {
    PssResult res{};
    int32_t s_start = expected_pos - radius;
    int32_t s_end = expected_pos + radius;
    if (s_start < 0) s_start = 0;
    const int32_t max_pos = static_cast<int32_t>(cap_len) - 128;
    if (s_end > max_pos) s_end = max_pos;
    if (s_start > s_end) {
        return res;
    }

    const complex16_t* const td = tpl.pss_td[nid2 % 3u];
    int64_t best_mag2 = 0;
    int32_t best_pos = s_start;
    int32_t best_h1_i = 0;
    int32_t best_h1_q = 0;
    int32_t best_h2_i = 0;
    int32_t best_h2_q = 0;
    int64_t best_sig_e = 1;

    for (int32_t pos = s_start; pos <= s_end; ++pos) {
        int32_t h1_i = 0, h1_q = 0;
        int32_t h2_i = 0, h2_q = 0;
        int64_t sig_e = 0;

        for (size_t i = 0u; i < 64u; ++i) {
            const int32_t xr = cap[pos + static_cast<int32_t>(i)].real();
            const int32_t xi = cap[pos + static_cast<int32_t>(i)].imag();
            const int32_t tr = td[i].real();
            const int32_t ti = td[i].imag();
            h1_i += (xr * tr + xi * ti) >> 6;
            h1_q += (xi * tr - xr * ti) >> 6;
            sig_e += static_cast<int64_t>(xr * xr + xi * xi);
        }
        for (size_t i = 64u; i < 128u; ++i) {
            const int32_t xr = cap[pos + static_cast<int32_t>(i)].real();
            const int32_t xi = cap[pos + static_cast<int32_t>(i)].imag();
            const int32_t tr = td[i].real();
            const int32_t ti = td[i].imag();
            h2_i += (xr * tr + xi * ti) >> 6;
            h2_q += (xi * tr - xr * ti) >> 6;
            sig_e += static_cast<int64_t>(xr * xr + xi * xi);
        }

        const int64_t hi = static_cast<int64_t>(h1_i) + h2_i;
        const int64_t hq = static_cast<int64_t>(h1_q) + h2_q;
        const int64_t mag2 = hi * hi + hq * hq;
        if (mag2 > best_mag2) {
            best_mag2 = mag2;
            best_pos = pos;
            best_h1_i = h1_i;
            best_h1_q = h1_q;
            best_h2_i = h2_i;
            best_h2_q = h2_q;
            best_sig_e = (sig_e > 0) ? sig_e : 1;
        }
    }

    const int64_t cross_re = static_cast<int64_t>(best_h2_i) * best_h1_i + static_cast<int64_t>(best_h2_q) * best_h1_q;
    const int64_t cross_im = static_cast<int64_t>(best_h2_q) * best_h1_i - static_cast<int64_t>(best_h2_i) * best_h1_q;
    int32_t sh = 0;
    int64_t max_c = (cross_re < 0 ? -cross_re : cross_re) | (cross_im < 0 ? -cross_im : cross_im);
    while ((max_c >> sh) > 16383) {
        ++sh;
    }
    const int16_t dphase_64 = fxpt_atan2(
        static_cast<int16_t>(cross_im >> sh),
        static_cast<int16_t>(cross_re >> sh));

    res.found = best_mag2 > 0;
    res.peak_pos = best_pos;
    res.nid2 = nid2;
    res.cfo_step_32 = static_cast<int32_t>(dphase_64) << 10;
    res.cfo_hz = static_cast<int16_t>((static_cast<int64_t>(dphase_64) * 15000LL) >> 15);
    const uint64_t norm_q = (static_cast<uint64_t>(best_mag2) >> 12) / static_cast<uint64_t>(best_sig_e);
    res.quality = (norm_q > 1000ULL) ? 1000u : static_cast<uint16_t>(norm_q);
    return res;
}

PssResult detect_pss(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    int32_t search_start,
    int32_t search_end,
    WorkScratch& scratch) {
    PssResult res{};
    if (search_start < 0) search_start = 0;
    const int32_t max_pos = static_cast<int32_t>(cap_len) - 256;
    if (search_end > max_pos) search_end = max_pos;
    if (search_start >= search_end) {
        return res;
    }

    complex16_t* const blk_fft = scratch.pbch_fft[0];
    complex16_t* const prod = scratch.pbch_fft[1];

    uint32_t best_mag2 = 0u;
    int32_t best_pos_full = search_start;
    uint8_t best_nid2 = 0u;
    uint64_t sum_mag2 = 0ULL;
    uint32_t count_mag2 = 0u;

    for (int32_t base = search_start; base < search_end; base += 128) {
        for (size_t i = 0u; i < 128u; ++i) {
            const int32_t idx = base + static_cast<int32_t>(i * 2u);
            if (idx + 1 < static_cast<int32_t>(cap_len)) {
                const int32_t ri = (static_cast<int32_t>(cap[idx].real()) + cap[idx + 1].real()) << 6;
                const int32_t rq = (static_cast<int32_t>(cap[idx].imag()) + cap[idx + 1].imag()) << 6;
                blk_fft[i] = {static_cast<int16_t>(ri), static_cast<int16_t>(rq)};
            } else {
                blk_fft[i] = {0, 0};
            }
        }

        fft_128(blk_fft, false);

        for (uint8_t r = 0u; r < 3u; ++r) {
            const complex16_t* const ref = tpl.pss_fft_dec2[r];
            for (size_t k = 0u; k < 128u; ++k) {
                const int32_t xr = blk_fft[k].real();
                const int32_t xi = blk_fft[k].imag();
                const int32_t yr = ref[k].real();
                const int32_t yi = ref[k].imag();
                prod[k] = {
                    static_cast<int16_t>((xr * yr - xi * yi) >> 14),
                    static_cast<int16_t>((xr * yi + xi * yr) >> 14)};
            }
            fft_128(prod, true);

            for (size_t i = 0u; i < 64u; ++i) {
                const int32_t full_pos = base + static_cast<int32_t>(i * 2u);
                if (full_pos >= search_end) break;
                const uint32_t m2 = static_cast<uint32_t>(
                    static_cast<int32_t>(prod[i].real()) * prod[i].real() +
                    static_cast<int32_t>(prod[i].imag()) * prod[i].imag());
                sum_mag2 += m2;
                ++count_mag2;
                if (m2 > best_mag2) {
                    best_mag2 = m2;
                    best_pos_full = full_pos;
                    best_nid2 = r;
                }
            }
        }
    }

    const uint32_t mean_mag2 = (count_mag2 > 0u) ? static_cast<uint32_t>(sum_mag2 / count_mag2) : 1u;
    if (mean_mag2 == 0u || best_mag2 < mean_mag2 * 14u) {
        return res;
    }

    PssResult fine = track_pss_fine(cap, cap_len, tpl, best_nid2, best_pos_full, 6);
    const uint32_t par = best_mag2 / (mean_mag2 ? mean_mag2 : 1u);
    fine.quality = (par > 1000u) ? 1000u : static_cast<uint16_t>(par);
    fine.found = true;
    return fine;
}

SssResult decode_sss(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    const PssResult& pss,
    WorkScratch& scratch) {
    SssResult best_res{};
    if (!pss.found) {
        return best_res;
    }

    complex16_t* const pss_fft = scratch.pbch_fft[0];
    extract_ofdm_symbol_fft(cap, pss.peak_pos, pss.peak_pos, pss.cfo_step_32, pss_fft);

    complex16_t* const h_pss = scratch.h[0];
    const complex16_t* const pss_ref = tpl.pss_fd[pss.nid2 % 3u];
    for (size_t n = 0u; n < 62u; ++n) {
        const complex16_t y = pss_fft[pss_bin_for_idx(n)];
        const int32_t hr = (static_cast<int32_t>(y.real()) * pss_ref[n].real() +
                            static_cast<int32_t>(y.imag()) * pss_ref[n].imag()) >>
                           14;
        const int32_t hq = (static_cast<int32_t>(y.imag()) * pss_ref[n].real() -
                            static_cast<int32_t>(y.real()) * pss_ref[n].imag()) >>
                           14;
        h_pss[n] = {static_cast<int16_t>(hr), static_cast<int16_t>(hq)};
    }

    struct Cand {
        int32_t offset;
        bool is_tdd;
        bool ext_cp;
    };
    static constexpr Cand kCands[4] = {
        {-137, false, false},
        {-160, false, true},
        {-412, true, false},
        {-480, true, true},
    };

    int64_t best_score = 0;
    complex16_t* const sss_fft = scratch.pbch_fft[1];
    int32_t* const eq_even = scratch.tmp_i;
    int32_t* const eq_odd = scratch.tmp_q;

    for (size_t ci = 0u; ci < 4u; ++ci) {
        const int32_t sss_pos = pss.peak_pos + kCands[ci].offset;
        if (sss_pos < 0 || sss_pos + 128 > static_cast<int32_t>(cap_len)) {
            continue;
        }

        extract_ofdm_symbol_fft(cap, sss_pos, pss.peak_pos, pss.cfo_step_32, sss_fft);

        for (size_t n = 0u; n < 31u; ++n) {
            const size_t e_idx = n * 2u;
            const size_t o_idx = n * 2u + 1u;
            const complex16_t ye = sss_fft[pss_bin_for_idx(e_idx)];
            const complex16_t yo = sss_fft[pss_bin_for_idx(o_idx)];
            const int32_t re_e = (static_cast<int32_t>(ye.real()) * h_pss[e_idx].real() +
                                  static_cast<int32_t>(ye.imag()) * h_pss[e_idx].imag()) >>
                                 8;
            const int32_t re_o = (static_cast<int32_t>(yo.real()) * h_pss[o_idx].real() +
                                  static_cast<int32_t>(yo.imag()) * h_pss[o_idx].imag()) >>
                                 8;
            const int8_t c0 = kCTilde[(n + pss.nid2) % 31u];
            const int8_t c1 = kCTilde[(n + pss.nid2 + 3u) % 31u];
            eq_even[n] = re_e * c0;
            eq_odd[n] = re_o * c1;
        }

        int32_t best_me = 0;
        int64_t best_ce = -1000000000LL;
        int64_t sec_ce = -1000000000LL;
        for (uint8_t m = 0u; m < 31u; ++m) {
            int64_t acc = 0;
            for (size_t n = 0u; n < 31u; ++n) {
                acc += static_cast<int64_t>(eq_even[n]) * kSTilde[(n + m) % 31u];
            }
            if (acc > best_ce) {
                sec_ce = best_ce;
                best_ce = acc;
                best_me = m;
            } else if (acc > sec_ce) {
                sec_ce = acc;
            }
        }

        int32_t best_mo = 0;
        int64_t best_co = -1000000000LL;
        int64_t sec_co = -1000000000LL;
        const uint8_t z_shift = static_cast<uint8_t>(best_me & 7u);
        for (uint8_t m = 0u; m < 31u; ++m) {
            int64_t acc = 0;
            for (size_t n = 0u; n < 31u; ++n) {
                const int8_t z1 = kZTilde[(n + z_shift) % 31u];
                acc += static_cast<int64_t>(eq_odd[n]) * z1 * kSTilde[(n + m) % 31u];
            }
            if (acc > best_co) {
                sec_co = best_co;
                best_co = acc;
                best_mo = m;
            } else if (acc > sec_co) {
                sec_co = acc;
            }
        }

        if (best_ce <= 0 || best_co <= 0) {
            continue;
        }

        const bool is_sf5 = (best_me > best_mo);
        const uint8_t m0 = static_cast<uint8_t>(is_sf5 ? best_mo : best_me);
        const uint8_t m1 = static_cast<uint8_t>(is_sf5 ? best_me : best_mo);
        uint8_t nid1 = 0u;
        if (!lookup_nid1(m0, m1, nid1)) {
            continue;
        }

        const int64_t score = best_ce + best_co;
        const int64_t noise = ((sec_ce > 0 ? sec_ce : 1) + (sec_co > 0 ? sec_co : 1));
        if (score > best_score && score > noise * 2) {
            best_score = score;
            best_res.found = true;
            best_res.nid1 = nid1;
            best_res.nid2 = pss.nid2;
            best_res.pci = static_cast<uint16_t>(nid1 * 3u + pss.nid2);
            best_res.is_tdd = kCands[ci].is_tdd;
            best_res.ext_cp = kCands[ci].ext_cp;
            best_res.subframe = is_sf5 ? 5u : 0u;
            best_res.snr_db = ratio_to_db(
                static_cast<uint32_t>(score >> 8),
                static_cast<uint32_t>((noise >> 8) + 1),
                -5,
                30);
        }
    }

    return best_res;
}

void process_crs_and_pbch(
    const complex8_t* cap,
    size_t cap_len,
    int32_t pss_pos,
    int32_t cfo_step_32,
    const SssResult& sss,
    WorkScratch& scratch,
    CrsMetrics& out_crs,
    PbchResult& out_pbch) {
    out_crs = CrsMetrics{};
    out_pbch = PbchResult{};

    int32_t slot1_sym0 = 0;
    if (!sss.is_tdd) {
        slot1_sym0 = pss_pos + (sss.ext_cp ? 160 : 138);
    } else {
        slot1_sym0 = pss_pos - (sss.ext_cp ? 1280 : 1234);
    }

    const int32_t sym_stride = sss.ext_cp ? 160 : 137;
    const int32_t sym_pos[5] = {
        slot1_sym0,
        slot1_sym0 + sym_stride,
        slot1_sym0 + sym_stride * 2,
        slot1_sym0 + sym_stride * 3,
        slot1_sym0 + sym_stride * 4};

    const size_t need_syms = sss.ext_cp ? 4u : 5u;
    if (sym_pos[0] < 0 || sym_pos[need_syms - 1u] + 128 > static_cast<int32_t>(cap_len)) {
        return;
    }

    for (size_t s = 0u; s < 4u; ++s) {
        extract_ofdm_symbol_fft(cap, sym_pos[s], pss_pos, cfo_step_32, scratch.pbch_fft[s]);
    }

    const uint32_t ns = (sss.subframe == 0u) ? 1u : 11u;
    const uint32_t ncp = sss.ext_cp ? 0u : 1u;
    const uint32_t c_init_0 = ((7u * (ns + 1u) + 1u) * (2u * sss.pci + 1u) << 10) + 2u * sss.pci + ncp;
    const uint32_t c_init_1 = ((7u * (ns + 1u) + 2u) * (2u * sss.pci + 1u) << 10) + 2u * sss.pci + ncp;
    const uint8_t v0 = static_cast<uint8_t>(sss.pci % 6u);
    const uint8_t v1 = static_cast<uint8_t>((sss.pci + 3u) % 6u);

    complex16_t* const h0 = scratch.h[0];
    complex16_t* const h1 = scratch.h[1];
    complex16_t* const h2 = scratch.h[2];
    complex16_t* const h3 = scratch.h[3];

    uint64_t crs_pwr = 0ULL;
    uint64_t crs_err = 0ULL;
    uint32_t crs_cnt = 0u;

    estimate_crs_port(scratch.pbch_fft[0], c_init_0, v0, h0, crs_pwr, crs_err, crs_cnt);
    uint64_t p1_pwr = 0ULL, p1_err = 0ULL;
    uint32_t p1_cnt = 0u;
    estimate_crs_port(scratch.pbch_fft[0], c_init_0, v1, h1, p1_pwr, p1_err, p1_cnt);

    uint64_t total_sym_pwr = 0ULL;
    for (size_t k = 0u; k < 72u; ++k) {
        const complex16_t y = scratch.pbch_fft[0][rb6_bin_for_idx(k)];
        total_sym_pwr += static_cast<uint64_t>(static_cast<int32_t>(y.real()) * y.real() +
                                               static_cast<int32_t>(y.imag()) * y.imag());
    }

    if (crs_cnt > 0u) {
        const uint32_t mean_rsrp = static_cast<uint32_t>(crs_pwr / crs_cnt);
        const uint32_t mean_rssi = static_cast<uint32_t>(total_sym_pwr / 6u);
        out_crs.valid = true;
        out_crs.rsrp_dbm = power_to_dbm_lte(mean_rsrp);
        int16_t rssi_16 = power_to_dbm_lte(mean_rssi);
        if (rssi_16 < -120) rssi_16 = -120;
        out_crs.rssi_dbm = static_cast<int8_t>(rssi_16);
        out_crs.rsrq_db = ratio_to_db(mean_rsrp * 6u, (mean_rssi > 0u) ? mean_rssi : 1u, -20, -3);
        out_crs.snr_db = ratio_to_db(
            static_cast<uint32_t>(crs_pwr >> 4),
            static_cast<uint32_t>((crs_err >> 4) + 1ULL),
            -10,
            35);
    }

    if (sss.subframe != 0u) {
        return;
    }

    uint64_t p2_pwr = 0ULL, p2_err = 0ULL, p3_pwr = 0ULL, p3_err = 0ULL;
    uint32_t p2_cnt = 0u, p3_cnt = 0u;
    estimate_crs_port(scratch.pbch_fft[1], c_init_1, v1, h2, p2_pwr, p2_err, p2_cnt);
    estimate_crs_port(scratch.pbch_fft[1], c_init_1, v0, h3, p3_pwr, p3_err, p3_cnt);

    size_t re_count = 0u;
    const uint8_t v3 = static_cast<uint8_t>(sss.pci % 3u);

    for (size_t s = 0u; s < 4u; ++s) {
        const bool skip_crs = (s == 0u || s == 1u || (sss.ext_cp && s == 3u));
        for (size_t k = 0u; k < 72u; ++k) {
            if (skip_crs && (k % 3u) == v3) {
                continue;
            }
            if (re_count < 240u) {
                scratch.re_y[re_count] = scratch.pbch_fft[s][rb6_bin_for_idx(k)];
                scratch.re_k[re_count] = static_cast<uint8_t>(k);
                ++re_count;
            }
        }
    }

    const size_t num_bits = re_count * 2u;

    auto run_2tx_alamouti = [&]() -> bool {
        int32_t max_v = 1;
        for (size_t i = 0u; i + 1u < re_count; i += 2u) {
            const size_t k0 = scratch.re_k[i];
            const size_t k1 = scratch.re_k[i + 1u];
            const int32_t h0r = (static_cast<int32_t>(h0[k0].real()) + h0[k1].real()) >> 1;
            const int32_t h0i = (static_cast<int32_t>(h0[k0].imag()) + h0[k1].imag()) >> 1;
            const int32_t h1r = (static_cast<int32_t>(h1[k0].real()) + h1[k1].real()) >> 1;
            const int32_t h1i = (static_cast<int32_t>(h1[k0].imag()) + h1[k1].imag()) >> 1;

            const int32_t r0r = scratch.re_y[i].real(), r0i = scratch.re_y[i].imag();
            const int32_t r1r = scratch.re_y[i + 1u].real(), r1i = scratch.re_y[i + 1u].imag();

            const int32_t x0r = (h0r * r0r + h0i * r0i + h1r * r1r + h1i * r1i) >> 8;
            const int32_t x0i = (h0r * r0i - h0i * r0r + h1i * r1r - h1r * r1i) >> 8;
            const int32_t x1r = (h0r * r1r + h0i * r1i - h1r * r0r - h1i * r0i) >> 8;
            const int32_t x1i = (h0r * r1i - h0i * r1r - h1i * r0r + h1r * r0i) >> 8;

            scratch.tmp_i[i] = x0r;
            scratch.tmp_q[i] = x0i;
            scratch.tmp_i[i + 1u] = x1r;
            scratch.tmp_q[i + 1u] = x1i;

            const int32_t a = (x0r < 0 ? -x0r : x0r) | (x0i < 0 ? -x0i : x0i) | (x1r < 0 ? -x1r : x1r) | (x1i < 0 ? -x1i : x1i);
            if (a > max_v) max_v = a;
        }
        for (size_t i = 0u; i < re_count; ++i) {
            scratch.soft_bits[i * 2u] = clamp_s8((scratch.tmp_i[i] * 96) / max_v);
            scratch.soft_bits[i * 2u + 1u] = clamp_s8((scratch.tmp_q[i] * 96) / max_v);
        }
        return try_pbch_soft_bits(scratch.soft_bits, num_bits, sss.pci, 2u, scratch, out_pbch);
    };

    auto run_1tx = [&]() -> bool {
        int32_t max_v = 1;
        for (size_t i = 0u; i < re_count; ++i) {
            const size_t k = scratch.re_k[i];
            const int32_t xr = (static_cast<int32_t>(scratch.re_y[i].real()) * h0[k].real() +
                                static_cast<int32_t>(scratch.re_y[i].imag()) * h0[k].imag()) >>
                               8;
            const int32_t xq = (static_cast<int32_t>(scratch.re_y[i].imag()) * h0[k].real() -
                                static_cast<int32_t>(scratch.re_y[i].real()) * h0[k].imag()) >>
                               8;
            scratch.tmp_i[i] = xr;
            scratch.tmp_q[i] = xq;
            const int32_t a = (xr < 0 ? -xr : xr) | (xq < 0 ? -xq : xq);
            if (a > max_v) max_v = a;
        }
        for (size_t i = 0u; i < re_count; ++i) {
            scratch.soft_bits[i * 2u] = clamp_s8((scratch.tmp_i[i] * 96) / max_v);
            scratch.soft_bits[i * 2u + 1u] = clamp_s8((scratch.tmp_q[i] * 96) / max_v);
        }
        return try_pbch_soft_bits(scratch.soft_bits, num_bits, sss.pci, 1u, scratch, out_pbch);
    };

    auto run_4tx_sfbc = [&]() -> bool {
        int32_t max_v = 1;
        for (size_t i = 0u; i + 1u < re_count; i += 2u) {
            const bool odd_pair = ((i >> 1) & 1u) != 0u;
            const complex16_t* const ha = odd_pair ? h1 : h0;
            const complex16_t* const hb = odd_pair ? h3 : h2;
            const size_t k0 = scratch.re_k[i];
            const size_t k1 = scratch.re_k[i + 1u];
            const int32_t har = (static_cast<int32_t>(ha[k0].real()) + ha[k1].real()) >> 1;
            const int32_t hai = (static_cast<int32_t>(ha[k0].imag()) + ha[k1].imag()) >> 1;
            const int32_t hbr = (static_cast<int32_t>(hb[k0].real()) + hb[k1].real()) >> 1;
            const int32_t hbi = (static_cast<int32_t>(hb[k0].imag()) + hb[k1].imag()) >> 1;

            const int32_t r0r = scratch.re_y[i].real(), r0i = scratch.re_y[i].imag();
            const int32_t r1r = scratch.re_y[i + 1u].real(), r1i = scratch.re_y[i + 1u].imag();

            const int32_t x0r = (har * r0r + hai * r0i + hbr * r1r + hbi * r1i) >> 8;
            const int32_t x0i = (har * r0i - hai * r0r + hbi * r1r - hbr * r1i) >> 8;
            const int32_t x1r = (har * r1r + hai * r1i - hbr * r0r - hbi * r0i) >> 8;
            const int32_t x1i = (har * r1i - hai * r1r - hbi * r0r + hbr * r0i) >> 8;

            scratch.tmp_i[i] = x0r;
            scratch.tmp_q[i] = x0i;
            scratch.tmp_i[i + 1u] = x1r;
            scratch.tmp_q[i + 1u] = x1i;

            const int32_t a = (x0r < 0 ? -x0r : x0r) | (x0i < 0 ? -x0i : x0i) | (x1r < 0 ? -x1r : x1r) | (x1i < 0 ? -x1i : x1i);
            if (a > max_v) max_v = a;
        }
        for (size_t i = 0u; i < re_count; ++i) {
            scratch.soft_bits[i * 2u] = clamp_s8((scratch.tmp_i[i] * 96) / max_v);
            scratch.soft_bits[i * 2u + 1u] = clamp_s8((scratch.tmp_q[i] * 96) / max_v);
        }
        return try_pbch_soft_bits(scratch.soft_bits, num_bits, sss.pci, 4u, scratch, out_pbch);
    };

    if (run_2tx_alamouti()) return;
    if (run_1tx()) return;
    run_4tx_sfbc();
}

}  // namespace lte
