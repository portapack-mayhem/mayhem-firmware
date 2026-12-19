#include "nr_dsp.hpp"

#include "fxpt_atan2.hpp"
#include "sine_table_int8.hpp"

#include <cstring>

namespace nr {

namespace {

static constexpr int16_t kCosQuarter[65] = {
    32767,
    32757,
    32728,
    32678,
    32609,
    32521,
    32412,
    32285,
    32137,
    31971,
    31785,
    31580,
    31356,
    31113,
    30852,
    30571,
    30273,
    29956,
    29621,
    29268,
    28898,
    28510,
    28105,
    27683,
    27245,
    26790,
    26319,
    25832,
    25329,
    24811,
    24279,
    23731,
    23170,
    22594,
    22005,
    21403,
    20787,
    20159,
    19519,
    18868,
    18204,
    17530,
    16846,
    16151,
    15446,
    14732,
    14010,
    13279,
    12539,
    11793,
    11039,
    10278,
    9512,
    8739,
    7962,
    7179,
    6393,
    5602,
    4808,
    4011,
    3212,
    2410,
    1608,
    804,
    0,
};

inline int32_t tw_cos(size_t idx) {
    return (idx <= 64u) ? kCosQuarter[idx] : -static_cast<int32_t>(kCosQuarter[128u - idx]);
}

inline int32_t tw_sin(size_t idx) {
    return (idx <= 64u) ? kCosQuarter[64u - idx] : kCosQuarter[idx - 64u];
}

static constexpr uint8_t kPbchInfoMask[64] = {
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x80u,
    0xE0u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x00u,
    0x80u,
    0x80u,
    0xE8u,
    0x00u,
    0x00u,
    0x00u,
    0x80u,
    0x00u,
    0x80u,
    0x80u,
    0xFAu,
    0x00u,
    0x80u,
    0xE0u,
    0xFEu,
    0xE8u,
    0xFEu,
    0xFEu,
    0xFFu,
};

static constexpr uint8_t kPbchPolarInterleave[56] = {
    0u,
    2u,
    3u,
    5u,
    7u,
    10u,
    11u,
    12u,
    14u,
    15u,
    18u,
    19u,
    21u,
    24u,
    26u,
    30u,
    31u,
    32u,
    1u,
    4u,
    6u,
    8u,
    13u,
    16u,
    20u,
    22u,
    25u,
    27u,
    33u,
    9u,
    17u,
    23u,
    28u,
    34u,
    29u,
    35u,
    36u,
    37u,
    38u,
    39u,
    40u,
    41u,
    42u,
    43u,
    44u,
    45u,
    46u,
    47u,
    48u,
    49u,
    50u,
    51u,
    52u,
    53u,
    54u,
    55u,
};

static constexpr uint8_t kSubblockInterleave[32] = {
    0u,
    1u,
    2u,
    4u,
    3u,
    5u,
    6u,
    7u,
    8u,
    16u,
    9u,
    17u,
    10u,
    18u,
    11u,
    19u,
    12u,
    20u,
    13u,
    21u,
    14u,
    22u,
    15u,
    23u,
    24u,
    25u,
    26u,
    28u,
    27u,
    29u,
    30u,
    31u,
};

static constexpr uint8_t kPbchBarToA[32] = {
    1u,
    16u,
    23u,
    18u,
    17u,
    8u,
    30u,
    4u,
    9u,
    11u,
    12u,
    13u,
    14u,
    15u,
    19u,
    20u,
    21u,
    22u,
    25u,
    26u,
    27u,
    28u,
    29u,
    31u,
    10u,
    6u,
    24u,
    7u,
    0u,
    5u,
    3u,
    2u,
};

inline size_t ssb_bin_for_k(size_t k) {
    return (k < 120u) ? (136u + k) : (k - 120u);
}

inline bool is_polar_info_bit(size_t idx) {
    return ((kPbchInfoMask[idx >> 3] >> (idx & 7u)) & 1u) != 0u;
}

inline int8_t clamp_s8(int32_t v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return static_cast<int8_t>(v);
}

inline int16_t clamp_s16(int32_t v) {
    if (v > 16000) return 16000;
    if (v < -16000) return -16000;
    return static_cast<int16_t>(v);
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

int16_t power_to_dbm_nr(uint32_t mean_p, uint8_t in_shift) {
    if (mean_p == 0u) return -140;
    uint32_t v = mean_p;
    int32_t msb = 0;
    while (v > 1u) {
        v >>= 1;
        ++msb;
    }
    const int32_t frac = (msb >= 2) ? static_cast<int32_t>(((mean_p >> (msb - 2)) & 3u) * 3u / 4u) : 0;
    const int32_t gain_adj = static_cast<int32_t>(in_shift - 7u) * 6;
    int32_t dbm = -136 + msb * 3 + frac - gain_adj;
    if (dbm > -30) dbm = -30;
    if (dbm < -140) dbm = -140;
    return static_cast<int16_t>(dbm);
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

    void skip(uint32_t n) {
        for (uint32_t i = 0u; i < n; ++i) {
            next_bit();
        }
    }
};

uint32_t crc24c_nr(const uint8_t bits[32]) {
    uint32_t crc = 0u;
    for (size_t i = 0u; i < 32u; ++i) {
        const uint32_t fb = ((crc >> 23) & 1u) ^ (bits[i] & 1u);
        crc = (crc << 1) & 0xFFFFFFu;
        if (fb) {
            crc ^= 0xB2B117u;
        }
    }
    return crc;
}

void extract_ofdm_symbol_fft(
    const complex8_t* cap,
    int32_t sym_start,
    int32_t ref_pos,
    int32_t cfo_step_32,
    int32_t dc_i_q4,
    int32_t dc_q_q4,
    uint8_t in_shift,
    complex16_t out[256]) {
    uint32_t phase = static_cast<uint32_t>(sym_start - ref_pos) * static_cast<uint32_t>(cfo_step_32);
    const uint32_t step = static_cast<uint32_t>(cfo_step_32);
    const uint8_t sh = static_cast<uint8_t>(in_shift - 4u);
    for (size_t i = 0u; i < 256u; ++i) {
        const int32_t xi = ((static_cast<int32_t>(cap[sym_start + static_cast<int32_t>(i)].real()) << 4) - dc_i_q4) << sh;
        const int32_t xq = ((static_cast<int32_t>(cap[sym_start + static_cast<int32_t>(i)].imag()) << 4) - dc_q_q4) << sh;
        const uint8_t sin_idx = static_cast<uint8_t>((phase >> 24) & 0xFFu);
        const uint8_t cos_idx = static_cast<uint8_t>((sin_idx + 64u) & 0xFFu);
        const int32_t cs = sine_table_i8[cos_idx];
        const int32_t sn = sine_table_i8[sin_idx];
        const int32_t ri = (xi * cs + xq * sn) >> 7;
        const int32_t rq = (xq * cs - xi * sn) >> 7;
        out[i] = {static_cast<int16_t>(ri), static_cast<int16_t>(rq)};
        phase += step;
    }
    fft_256(out, false);
}

struct ScContext {
    int16_t* llr_tree;
    uint8_t* u_tree;
    int16_t* info_abs;
    uint16_t* info_pos;
    uint8_t* c_prime;
    size_t info_idx;
    int32_t flip_pos;
    int32_t flip_pos2;
    bool record_abs;
};

void sc_recurse(ScContext& ctx, uint8_t stage, uint16_t offset) {
    const uint16_t n = static_cast<uint16_t>(1u << stage);
    int16_t* const cur_llr = ctx.llr_tree + n;
    uint8_t* const cur_u = ctx.u_tree + n;

    if (stage == 0u) {
        uint8_t bit = 0u;
        if (is_polar_info_bit(offset)) {
            const int16_t lv = cur_llr[0];
            bit = (lv < 0) ? 1u : 0u;
            if (static_cast<int32_t>(offset) == ctx.flip_pos ||
                static_cast<int32_t>(offset) == ctx.flip_pos2) {
                bit ^= 1u;
            }
            if (ctx.info_idx < 56u) {
                ctx.c_prime[ctx.info_idx] = bit;
                if (ctx.record_abs) {
                    ctx.info_abs[ctx.info_idx] = (lv < 0) ? static_cast<int16_t>(-lv) : lv;
                    ctx.info_pos[ctx.info_idx] = offset;
                }
                ++ctx.info_idx;
            }
        }
        cur_u[0] = bit;
        return;
    }

    const uint16_t half = n >> 1;
    int16_t* const child_llr = ctx.llr_tree + half;
    uint8_t* const child_u = ctx.u_tree + half;

    for (uint16_t i = 0u; i < half; ++i) {
        const int32_t a = cur_llr[i];
        const int32_t b = cur_llr[i + half];
        const int32_t aa = (a < 0) ? -a : a;
        const int32_t ab = (b < 0) ? -b : b;
        const int32_t mn = (aa < ab) ? aa : ab;
        const bool neg = ((a < 0) != (b < 0));
        child_llr[i] = static_cast<int16_t>(neg ? -mn : mn);
    }

    sc_recurse(ctx, static_cast<uint8_t>(stage - 1u), offset);

    for (uint16_t i = 0u; i < half; ++i) {
        cur_u[i] = child_u[i];
        const int32_t a = cur_llr[i];
        const int32_t b = cur_llr[i + half];
        child_llr[i] = clamp_s16((child_u[i] ? -a : a) + b);
    }

    sc_recurse(ctx, static_cast<uint8_t>(stage - 1u), static_cast<uint16_t>(offset + half));

    for (uint16_t i = 0u; i < half; ++i) {
        cur_u[i] = static_cast<uint8_t>(cur_u[i] ^ child_u[i]);
        cur_u[i + half] = child_u[i];
    }
}

bool check_polar_crc_and_parse(
    const uint8_t c_prime[56],
    uint16_t pci,
    uint8_t ssb_index,
    bool lmax4_mode,
    PbchResult& out_pbch) {
    uint8_t b[56];
    for (size_t k = 0u; k < 56u; ++k) {
        b[kPbchPolarInterleave[k]] = c_prime[k] & 1u;
    }

    uint32_t rx_crc = 0u;
    for (size_t i = 0u; i < 24u; ++i) {
        rx_crc = (rx_crc << 1) | (b[32u + i] & 1u);
    }
    if (rx_crc != crc24c_nr(b)) {
        return false;
    }

    const uint8_t v = static_cast<uint8_t>(((b[6] & 1u) << 1) | (b[24] & 1u));
    GoldPrbs prbs{};
    prbs.init(pci);
    prbs.skip(static_cast<uint32_t>(v) * 29u);

    uint8_t a[32];
    for (size_t i = 0u; i < 32u; ++i) {
        if (i == 0u || i == 6u || i == 24u) {
            a[i] = b[i] & 1u;
        } else {
            a[i] = static_cast<uint8_t>((b[i] ^ prbs.next_bit()) & 1u);
        }
    }

    uint8_t a_bar[32];
    for (size_t i = 0u; i < 32u; ++i) {
        a_bar[i] = a[kPbchBarToA[i]];
    }

    if (a_bar[0] != 0u) {
        return false;
    }

    uint16_t sfn = 0u;
    for (size_t i = 1u; i <= 6u; ++i) {
        sfn = static_cast<uint16_t>((sfn << 1) | a_bar[i]);
    }
    for (size_t i = 24u; i <= 27u; ++i) {
        sfn = static_cast<uint16_t>((sfn << 1) | a_bar[i]);
    }

    const uint8_t common_scs = a_bar[7] ? 30u : 15u;
    const uint8_t k_ssb = static_cast<uint8_t>(
        (a_bar[29] << 4) | (a_bar[8] << 3) | (a_bar[9] << 2) | (a_bar[10] << 1) | a_bar[11]);
    const uint8_t dmrs_pos = a_bar[12] ? 3u : 2u;
    const uint8_t coreset0 = static_cast<uint8_t>((a_bar[13] << 3) | (a_bar[14] << 2) | (a_bar[15] << 1) | a_bar[16]);
    const uint8_t ss0 = static_cast<uint8_t>((a_bar[17] << 3) | (a_bar[18] << 2) | (a_bar[19] << 1) | a_bar[20]);
    const bool barred = (a_bar[21] == 0u);
    const bool intra_not_allowed = (a_bar[22] != 0u);
    const bool half_frame = (a_bar[28] != 0u);

    out_pbch.dmrs_valid = true;
    out_pbch.mib_valid = true;
    out_pbch.ssb_index = lmax4_mode ? static_cast<uint8_t>(ssb_index & 3u) : ssb_index;
    out_pbch.common_scs_khz = common_scs;
    out_pbch.k_ssb = k_ssb;
    out_pbch.dmrs_type_a_pos = dmrs_pos;
    out_pbch.coreset0 = coreset0;
    out_pbch.search_space0 = ss0;
    out_pbch.sfn = sfn;
    out_pbch.flags |= nr::CellInfo::kFlagValidDmrs | nr::CellInfo::kFlagValidMib;
    if (half_frame) {
        out_pbch.flags |= nr::CellInfo::kFlagHalfFrame;
    }
    if (barred) {
        out_pbch.flags |= nr::CellInfo::kFlagCellBarred;
    }
    if (intra_not_allowed) {
        out_pbch.flags |= nr::CellInfo::kFlagIntraNotAllowed;
    }
    if (lmax4_mode) {
        out_pbch.flags |= nr::CellInfo::kFlagLmax4;
    }
    if (k_ssb <= 23u) {
        out_pbch.flags |= nr::CellInfo::kFlagSib1Present;
    }
    return true;
}

bool try_pbch_polar_v(
    uint16_t pci,
    uint8_t v_outer,
    uint8_t ssb_index,
    bool lmax4_mode,
    WorkScratch& scratch,
    PbchResult& out_pbch) {
    GoldPrbs prbs{};
    prbs.init(pci);
    prbs.skip(static_cast<uint32_t>(v_outer) * 864u);

    int16_t* const y_llr = scratch.polar_llr;
    int16_t* const root_llr = scratch.polar_llr + 512;
    std::memset(y_llr, 0, 512u * sizeof(int16_t));

    for (size_t k = 0u; k < 864u; ++k) {
        const uint8_t sc = prbs.next_bit();
        const int32_t sb = sc ? -static_cast<int32_t>(scratch.pbch_llr[k]) : static_cast<int32_t>(scratch.pbch_llr[k]);
        const size_t idx = k & 511u;
        y_llr[idx] = clamp_s16(static_cast<int32_t>(y_llr[idx]) + sb);
    }

    for (size_t i = 0u; i < 512u; ++i) {
        const size_t j = static_cast<size_t>(kSubblockInterleave[i >> 4]) * 16u + (i & 15u);
        root_llr[j] = y_llr[i];
    }

    uint8_t c_prime[56]{};
    ScContext ctx{
        scratch.polar_llr,
        scratch.polar_u,
        scratch.info_abs,
        scratch.info_pos,
        c_prime,
        0u,
        -1,
        -1,
        true};

    sc_recurse(ctx, 9u, 0u);
    if (check_polar_crc_and_parse(c_prime, pci, ssb_index, lmax4_mode, out_pbch)) {
        return true;
    }

    static constexpr size_t kMaxFlips = 16u;
    uint16_t flip_list[kMaxFlips]{};
    bool used[56]{};
    for (size_t f = 0u; f < kMaxFlips; ++f) {
        size_t best_k = 0u;
        int16_t best_abs = 32767;
        for (size_t k = 0u; k < 56u; ++k) {
            if (!used[k] && scratch.info_abs[k] < best_abs) {
                best_abs = scratch.info_abs[k];
                best_k = k;
            }
        }
        used[best_k] = true;
        flip_list[f] = scratch.info_pos[best_k];
    }

    ctx.record_abs = false;
    for (size_t f = 0u; f < kMaxFlips; ++f) {
        ctx.info_idx = 0u;
        ctx.flip_pos = static_cast<int32_t>(flip_list[f]);
        ctx.flip_pos2 = -1;
        sc_recurse(ctx, 9u, 0u);
        if (check_polar_crc_and_parse(c_prime, pci, ssb_index, lmax4_mode, out_pbch)) {
            return true;
        }
    }

    static constexpr size_t kMaxPairFlips = 6u;
    for (size_t f1 = 0u; f1 < kMaxPairFlips; ++f1) {
        for (size_t f2 = f1 + 1u; f2 < kMaxPairFlips; ++f2) {
            ctx.info_idx = 0u;
            ctx.flip_pos = static_cast<int32_t>(flip_list[f1]);
            ctx.flip_pos2 = static_cast<int32_t>(flip_list[f2]);
            sc_recurse(ctx, 9u, 0u);
            if (check_polar_crc_and_parse(c_prime, pci, ssb_index, lmax4_mode, out_pbch)) {
                return true;
            }
        }
    }

    return false;
}

void interpolate_pilots(
    const complex16_t* pilots,
    size_t num_pilots,
    uint8_t v,
    complex16_t* h_out,
    size_t num_sc) {
    const size_t last_p = num_pilots - 1u;
    for (size_t k = 0u; k < num_sc; ++k) {
        if (k <= v) {
            h_out[k] = pilots[0];
        } else {
            const size_t rel = k - v;
            const size_t p = rel >> 2;
            const size_t rem = rel & 3u;
            if (p >= last_p) {
                h_out[k] = pilots[last_p];
            } else {
                const int32_t hi = (static_cast<int32_t>(pilots[p].real()) * static_cast<int32_t>(4u - rem) +
                                    static_cast<int32_t>(pilots[p + 1u].real()) * static_cast<int32_t>(rem)) >>
                                   2;
                const int32_t hq = (static_cast<int32_t>(pilots[p].imag()) * static_cast<int32_t>(4u - rem) +
                                    static_cast<int32_t>(pilots[p + 1u].imag()) * static_cast<int32_t>(rem)) >>
                                   2;
                h_out[k] = {static_cast<int16_t>(hi), static_cast<int16_t>(hq)};
            }
        }
    }
}

void equalize_pbch_for_ibar(
    uint16_t pci,
    uint8_t ibar,
    WorkScratch& scratch,
    int16_t& out_rsrp_dbm,
    int8_t& out_snr_db) {
    const uint8_t v = static_cast<uint8_t>(pci & 3u);
    const uint32_t c_init =
        ((static_cast<uint32_t>(ibar) + 1u) * (static_cast<uint32_t>(pci >> 2) + 1u) << 11) +
        ((static_cast<uint32_t>(ibar) + 1u) << 6) + v;
    GoldPrbs prbs{};
    prbs.init(c_init);

    uint32_t max_re = 1u;
    for (size_t sym = 1u; sym <= 3u; ++sym) {
        for (size_t k = 0u; k < 240u; ++k) {
            if (sym == 2u && k >= 48u && k < 192u) {
                continue;
            }
            const complex16_t y = scratch.ofdm_fft[sym][ssb_bin_for_k(k)];
            const uint32_t ar = static_cast<uint32_t>(y.real() < 0 ? -y.real() : y.real());
            const uint32_t ai = static_cast<uint32_t>(y.imag() < 0 ? -y.imag() : y.imag());
            if (ar > max_re) max_re = ar;
            if (ai > max_re) max_re = ai;
        }
    }
    const uint32_t max_prod = max_re * max_re;
    uint8_t eq_shift = 0u;
    while ((max_prod >> eq_shift) > 8192u && eq_shift < 16u) {
        ++eq_shift;
    }

    complex16_t* const pilots = scratch.dmrs_pilots;
    complex16_t* const h_seg = scratch.dmrs_h;
    int16_t* const eq_i = scratch.polar_llr;
    int16_t* const eq_q = scratch.polar_llr + 432;
    size_t re_idx = 0u;
    uint32_t sum_abs_eq = 0u;
    uint32_t dmrs_pwr_s = 0u;
    uint32_t dmrs_err_s = 0u;

    auto process_segment = [&](size_t sym, size_t k_base, size_t num_sc, size_t num_pilots) {
        for (size_t p = 0u; p < num_pilots; ++p) {
            const int32_t pr = prbs.next_bit() ? -1 : 1;
            const int32_t pi = prbs.next_bit() ? -1 : 1;
            const complex16_t y = scratch.ofdm_fft[sym][ssb_bin_for_k(k_base + p * 4u + v)];
            const int32_t hi = (static_cast<int32_t>(y.real()) * pr + static_cast<int32_t>(y.imag()) * pi) >> 1;
            const int32_t hq = (static_cast<int32_t>(y.imag()) * pr - static_cast<int32_t>(y.real()) * pi) >> 1;
            pilots[p] = {static_cast<int16_t>(hi), static_cast<int16_t>(hq)};
            dmrs_pwr_s += static_cast<uint32_t>(hi * hi + hq * hq) >> 4;
            if (p > 0u) {
                const int32_t di = hi - static_cast<int32_t>(pilots[p - 1u].real());
                const int32_t dq = hq - static_cast<int32_t>(pilots[p - 1u].imag());
                dmrs_err_s += static_cast<uint32_t>(di * di + dq * dq) >> 5;
            }
        }
        complex16_t prev_p = pilots[0];
        for (size_t p = 0u; p < num_pilots; ++p) {
            const complex16_t cur_p = pilots[p];
            const complex16_t next_p = (p + 1u < num_pilots) ? pilots[p + 1u] : cur_p;
            pilots[p] = {
                static_cast<int16_t>((static_cast<int32_t>(prev_p.real()) + 2 * cur_p.real() + next_p.real()) >> 2),
                static_cast<int16_t>((static_cast<int32_t>(prev_p.imag()) + 2 * cur_p.imag() + next_p.imag()) >> 2)};
            prev_p = cur_p;
        }
        interpolate_pilots(pilots, num_pilots, v, h_seg, num_sc);
        for (size_t k = 0u; k < num_sc; ++k) {
            if ((k & 3u) == v) {
                continue;
            }
            const complex16_t y = scratch.ofdm_fft[sym][ssb_bin_for_k(k_base + k)];
            const complex16_t h = h_seg[k];
            const int32_t xr = (static_cast<int32_t>(y.real()) * h.real() + static_cast<int32_t>(y.imag()) * h.imag()) >> eq_shift;
            const int32_t xq = (static_cast<int32_t>(y.imag()) * h.real() - static_cast<int32_t>(y.real()) * h.imag()) >> eq_shift;
            const int16_t cr = clamp_s16(xr);
            const int16_t cq = clamp_s16(xq);
            eq_i[re_idx] = cr;
            eq_q[re_idx] = cq;
            sum_abs_eq += static_cast<uint32_t>(cr < 0 ? -cr : cr) + static_cast<uint32_t>(cq < 0 ? -cq : cq);
            ++re_idx;
        }
    };

    process_segment(1u, 0u, 240u, 60u);
    process_segment(2u, 0u, 48u, 12u);
    process_segment(2u, 192u, 48u, 12u);
    process_segment(3u, 0u, 240u, 60u);

    const int32_t mean_eq = (sum_abs_eq >= 864u) ? static_cast<int32_t>(sum_abs_eq / 864u) : 1;
    for (size_t i = 0u; i < 432u; ++i) {
        scratch.pbch_llr[i * 2u] = clamp_s8((static_cast<int32_t>(eq_i[i]) * 32) / mean_eq);
        scratch.pbch_llr[i * 2u + 1u] = clamp_s8((static_cast<int32_t>(eq_q[i]) * 32) / mean_eq);
    }

    const uint32_t mean_dmrs_p = (dmrs_pwr_s / 144u) << 5;
    out_rsrp_dbm = power_to_dbm_nr(mean_dmrs_p, scratch.fft_in_shift);
    out_snr_db = ratio_to_db(dmrs_pwr_s, (dmrs_err_s > 0u) ? dmrs_err_s : 1u, -10, 35);
}

bool try_ibar_polar(
    uint16_t pci,
    uint8_t ibar,
    WorkScratch& scratch,
    PbchResult& res) {
    if (try_pbch_polar_v(pci, ibar, ibar, false, scratch, res)) {
        return true;
    }
    if (ibar >= 4u) {
        if (try_pbch_polar_v(pci, static_cast<uint8_t>(ibar & 3u), ibar, true, scratch, res)) {
            return true;
        }
    }
    return false;
}

}  // namespace

void fft_256(complex16_t* data, bool inverse) {
    for (size_t i = 1u, j = 0u; i < 256u; ++i) {
        size_t bit = 128u;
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

    for (size_t len = 2u; len <= 256u; len <<= 1) {
        const size_t half = len >> 1;
        const size_t step = 256u / len;
        for (size_t i = 0u; i < 256u; i += len) {
            for (size_t j = 0u; j < half; ++j) {
                const size_t tw_idx = j * step;
                const int32_t wr = tw_cos(tw_idx);
                const int32_t wi = inverse ? tw_sin(tw_idx) : -tw_sin(tw_idx);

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

void init_templates(PssTemplates& tpl, WorkScratch& scratch) {
    uint8_t xp[127]{0u, 1u, 1u, 0u, 1u, 1u, 1u};
    uint8_t x0[127]{1u, 0u, 0u, 0u, 0u, 0u, 0u};
    uint8_t x1[127]{1u, 0u, 0u, 0u, 0u, 0u, 0u};
    for (size_t i = 0u; i < 120u; ++i) {
        xp[i + 7u] = static_cast<uint8_t>((xp[i + 4u] ^ xp[i]) & 1u);
        x0[i + 7u] = static_cast<uint8_t>((x0[i + 4u] ^ x0[i]) & 1u);
        x1[i + 7u] = static_cast<uint8_t>((x1[i + 1u] ^ x1[i]) & 1u);
    }
    for (size_t i = 0u; i < 127u; ++i) {
        tpl.sss_x0[i] = x0[i] ? -1 : 1;
        tpl.sss_x1[i] = x1[i] ? -1 : 1;
    }

    complex16_t* const fd_full = scratch.ofdm_fft[0];
    complex16_t* const dec2_a = scratch.ofdm_fft[1];
    complex16_t* const dec2_b = scratch.ofdm_fft[2];

    for (size_t r = 0u; r < 3u; ++r) {
        for (size_t i = 0u; i < 256u; ++i) {
            fd_full[i] = {0, 0};
        }
        const size_t shift = r * 43u;
        for (size_t n = 0u; n < 127u; ++n) {
            const int8_t b = xp[(n + shift) % 127u] ? -1 : 1;
            tpl.pss_fd[r][n] = b;
            fd_full[ssb_bin_for_k(56u + n)] = {static_cast<int16_t>(b * 16384), 0};
        }

        fft_256(fd_full, true);

        int32_t max_abs = 1;
        for (size_t i = 0u; i < 256u; ++i) {
            const int32_t ai = fd_full[i].real() < 0 ? -fd_full[i].real() : fd_full[i].real();
            const int32_t aq = fd_full[i].imag() < 0 ? -fd_full[i].imag() : fd_full[i].imag();
            if (ai > max_abs) max_abs = ai;
            if (aq > max_abs) max_abs = aq;
        }
        for (size_t i = 0u; i < 256u; ++i) {
            tpl.pss_td[r][i] = {
                static_cast<int16_t>((static_cast<int32_t>(fd_full[i].real()) * 8192) / max_abs),
                static_cast<int16_t>((static_cast<int32_t>(fd_full[i].imag()) * 8192) / max_abs)};
        }

        for (size_t i = 0u; i < 256u; ++i) {
            dec2_a[i] = {0, 0};
            dec2_b[i] = {0, 0};
        }
        for (size_t i = 0u; i < 64u; ++i) {
            const int32_t ria = (static_cast<int32_t>(tpl.pss_td[r][i * 2u].real()) + tpl.pss_td[r][i * 2u + 1u].real()) >> 1;
            const int32_t rqa = (static_cast<int32_t>(tpl.pss_td[r][i * 2u].imag()) + tpl.pss_td[r][i * 2u + 1u].imag()) >> 1;
            dec2_a[i] = {static_cast<int16_t>(ria), static_cast<int16_t>(rqa)};
            const size_t ib = i + 64u;
            const int32_t rib = (static_cast<int32_t>(tpl.pss_td[r][ib * 2u].real()) + tpl.pss_td[r][ib * 2u + 1u].real()) >> 1;
            const int32_t rqb = (static_cast<int32_t>(tpl.pss_td[r][ib * 2u].imag()) + tpl.pss_td[r][ib * 2u + 1u].imag()) >> 1;
            dec2_b[ib] = {static_cast<int16_t>(rib), static_cast<int16_t>(rqb)};
        }
        fft_256(dec2_a, false);
        fft_256(dec2_b, false);
        int32_t fmax = 1;
        for (size_t i = 0u; i < 256u; ++i) {
            const int32_t a1 = dec2_a[i].real() < 0 ? -dec2_a[i].real() : dec2_a[i].real();
            const int32_t a2 = dec2_a[i].imag() < 0 ? -dec2_a[i].imag() : dec2_a[i].imag();
            const int32_t b1 = dec2_b[i].real() < 0 ? -dec2_b[i].real() : dec2_b[i].real();
            const int32_t b2 = dec2_b[i].imag() < 0 ? -dec2_b[i].imag() : dec2_b[i].imag();
            if (a1 > fmax) fmax = a1;
            if (a2 > fmax) fmax = a2;
            if (b1 > fmax) fmax = b1;
            if (b2 > fmax) fmax = b2;
        }
        for (size_t i = 0u; i < 256u; ++i) {
            tpl.pss_fft_dec2_a[r][i] = {
                static_cast<int16_t>((static_cast<int32_t>(dec2_a[i].real()) * 16384) / fmax),
                static_cast<int16_t>(-(static_cast<int32_t>(dec2_a[i].imag()) * 16384) / fmax)};
            tpl.pss_fft_dec2_b[r][i] = {
                static_cast<int16_t>((static_cast<int32_t>(dec2_b[i].real()) * 16384) / fmax),
                static_cast<int16_t>(-(static_cast<int32_t>(dec2_b[i].imag()) * 16384) / fmax)};
        }
    }
}

PssResult track_pss_fine(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t scs_khz,
    uint8_t nid2,
    int32_t expected_pos,
    int32_t radius) {
    PssResult res{};
    int32_t s_start = expected_pos - radius;
    int32_t s_end = expected_pos + radius;
    if (s_start < 0) s_start = 0;
    const int32_t max_pos = static_cast<int32_t>(cap_len) - 256;
    if (s_end > max_pos) s_end = max_pos;
    if (s_start > s_end) {
        return res;
    }

    int32_t dc_sum_i = 0;
    int32_t dc_sum_q = 0;
    const int32_t dc_base = (expected_pos >= 0 && expected_pos + 256 <= static_cast<int32_t>(cap_len)) ? expected_pos : s_start;
    for (int32_t i = 0; i < 256; ++i) {
        dc_sum_i += cap[dc_base + i].real();
        dc_sum_q += cap[dc_base + i].imag();
    }
    const int32_t dc_i = (dc_sum_i + 128) >> 8;
    const int32_t dc_q = (dc_sum_q + 128) >> 8;

    const complex16_t* const td = tpl.pss_td[nid2 % 3u];
    int64_t best_mag2 = 0;
    int32_t best_pos = s_start;
    int32_t best_h1_i = 0;
    int32_t best_h1_q = 0;
    int32_t best_h2_i = 0;
    int32_t best_h2_q = 0;
    uint32_t best_sig_e = 1u;

    for (int32_t pos = s_start; pos <= s_end; ++pos) {
        int32_t h1_i = 0, h1_q = 0;
        int32_t h2_i = 0, h2_q = 0;
        uint32_t sig_e = 0u;

        for (size_t i = 0u; i < 128u; ++i) {
            const int32_t xr = static_cast<int32_t>(cap[pos + static_cast<int32_t>(i)].real()) - dc_i;
            const int32_t xi = static_cast<int32_t>(cap[pos + static_cast<int32_t>(i)].imag()) - dc_q;
            const int32_t tr = td[i].real();
            const int32_t ti = td[i].imag();
            h1_i += (xr * tr + xi * ti) >> 7;
            h1_q += (xi * tr - xr * ti) >> 7;
            sig_e += static_cast<uint32_t>(xr * xr + xi * xi);
        }
        for (size_t i = 128u; i < 256u; ++i) {
            const int32_t xr = static_cast<int32_t>(cap[pos + static_cast<int32_t>(i)].real()) - dc_i;
            const int32_t xi = static_cast<int32_t>(cap[pos + static_cast<int32_t>(i)].imag()) - dc_q;
            const int32_t tr = td[i].real();
            const int32_t ti = td[i].imag();
            h2_i += (xr * tr + xi * ti) >> 7;
            h2_q += (xi * tr - xr * ti) >> 7;
            sig_e += static_cast<uint32_t>(xr * xr + xi * xi);
        }

        const int64_t e1 = static_cast<int64_t>(h1_i) * h1_i + static_cast<int64_t>(h1_q) * h1_q;
        const int64_t e2 = static_cast<int64_t>(h2_i) * h2_i + static_cast<int64_t>(h2_q) * h2_q;
        const int64_t cr = static_cast<int64_t>(h2_i) * h1_i + static_cast<int64_t>(h2_q) * h1_q;
        const int64_t ci = static_cast<int64_t>(h2_q) * h1_i - static_cast<int64_t>(h2_i) * h1_q;
        const int64_t acr = (cr < 0) ? -cr : cr;
        const int64_t aci = (ci < 0) ? -ci : ci;
        const int64_t mag2 = e1 + e2 + 2 * ((acr >= aci) ? acr : aci);
        if (mag2 > best_mag2) {
            best_mag2 = mag2;
            best_pos = pos;
            best_h1_i = h1_i;
            best_h1_q = h1_q;
            best_h2_i = h2_i;
            best_h2_q = h2_q;
            best_sig_e = (sig_e > 0u) ? sig_e : 1u;
        }
    }

    const int64_t cross_re = static_cast<int64_t>(best_h2_i) * best_h1_i + static_cast<int64_t>(best_h2_q) * best_h1_q;
    const int64_t cross_im = static_cast<int64_t>(best_h2_q) * best_h1_i - static_cast<int64_t>(best_h2_i) * best_h1_q;
    int32_t sh = 0;
    const int64_t max_c = (cross_re < 0 ? -cross_re : cross_re) | (cross_im < 0 ? -cross_im : cross_im);
    while ((max_c >> sh) > 16383) {
        ++sh;
    }
    const int16_t dphase_128 = fxpt_atan2(
        static_cast<int16_t>(cross_im >> sh),
        static_cast<int16_t>(cross_re >> sh));

    const int32_t scs_hz = (scs_khz == 30u) ? 30000 : 15000;
    res.found = best_mag2 > 0;
    res.peak_pos = best_pos;
    res.nid2 = nid2;
    res.cfo_step_32 = static_cast<int32_t>(dphase_128) << 9;
    res.cfo_hz = static_cast<int16_t>((static_cast<int32_t>(dphase_128) * scs_hz) >> 15);
    const uint32_t mag_s = static_cast<uint32_t>(best_mag2 >> 11);
    const uint32_t norm_q = mag_s / best_sig_e;
    res.quality = (norm_q > 1000u) ? 1000u : static_cast<uint16_t>(norm_q);
    return res;
}

PssCandidates detect_pss(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t scs_khz,
    int32_t search_start,
    int32_t search_end,
    WorkScratch& scratch) {
    PssCandidates res{};
    if (search_start < 0) search_start = 0;
    const int32_t max_pos = static_cast<int32_t>(cap_len) - 512;
    if (search_end > max_pos) search_end = max_pos;
    if (search_start >= search_end) {
        return res;
    }

    int32_t dc_sum_i = 0;
    int32_t dc_sum_q = 0;
    for (int32_t i = 0; i < 1024 && search_start + i < static_cast<int32_t>(cap_len); ++i) {
        dc_sum_i += cap[search_start + i].real();
        dc_sum_q += cap[search_start + i].imag();
    }
    const int32_t g_dc_i = dc_sum_i >> 10;
    const int32_t g_dc_q = dc_sum_q >> 10;

    int32_t peak_abs = 1;
    const int32_t scan_end = (search_end + 512 <= static_cast<int32_t>(cap_len)) ? (search_end + 512) : static_cast<int32_t>(cap_len);
    for (int32_t i = search_start; i < scan_end; i += 4) {
        const int32_t dr = static_cast<int32_t>(cap[i].real()) - g_dc_i;
        const int32_t di = static_cast<int32_t>(cap[i].imag()) - g_dc_q;
        const int32_t ar = (dr < 0) ? -dr : dr;
        const int32_t ai = (di < 0) ? -di : di;
        if (ar > peak_abs) peak_abs = ar;
        if (ai > peak_abs) peak_abs = ai;
    }
    uint8_t blk_shift = 11u;
    while (blk_shift > 6u && ((peak_abs * 2) << blk_shift) > 16000) {
        --blk_shift;
    }

    complex16_t* const blk_fft = scratch.ofdm_fft[0];
    complex16_t* const prod_a = scratch.ofdm_fft[1];
    complex16_t* const prod_b = scratch.ofdm_fft[2];

    uint32_t best_mag2 = 0u;
    int32_t best_pos_full = search_start;
    uint8_t best_nid2 = 0u;
    uint32_t alt_mag2 = 0u;
    int32_t alt_pos_full = search_start;
    uint8_t alt_nid2 = 0u;
    uint64_t sum_mag2 = 0ULL;
    uint32_t count_mag2 = 0u;

    for (int32_t base = search_start; base < search_end; base += 256) {
        int32_t sum_i = 0;
        int32_t sum_q = 0;
        for (size_t i = 0u; i < 256u; ++i) {
            const int32_t idx = base + static_cast<int32_t>(i * 2u);
            if (idx + 1 < static_cast<int32_t>(cap_len)) {
                sum_i += static_cast<int32_t>(cap[idx].real()) + cap[idx + 1].real();
                sum_q += static_cast<int32_t>(cap[idx].imag()) + cap[idx + 1].imag();
            }
        }
        const int32_t mean_i = (sum_i + 128) >> 8;
        const int32_t mean_q = (sum_q + 128) >> 8;

        for (size_t i = 0u; i < 256u; ++i) {
            const int32_t idx = base + static_cast<int32_t>(i * 2u);
            if (idx + 1 < static_cast<int32_t>(cap_len)) {
                const int32_t ri = (static_cast<int32_t>(cap[idx].real()) + cap[idx + 1].real() - mean_i) << blk_shift;
                const int32_t rq = (static_cast<int32_t>(cap[idx].imag()) + cap[idx + 1].imag() - mean_q) << blk_shift;
                blk_fft[i] = {clamp_s16(ri), clamp_s16(rq)};
            } else {
                blk_fft[i] = {0, 0};
            }
        }

        fft_256(blk_fft, false);
        blk_fft[0] = {0, 0};

        for (uint8_t r = 0u; r < 3u; ++r) {
            const complex16_t* const ref_a = tpl.pss_fft_dec2_a[r];
            const complex16_t* const ref_b = tpl.pss_fft_dec2_b[r];
            for (size_t k = 0u; k < 256u; ++k) {
                const int32_t xr = blk_fft[k].real();
                const int32_t xi = blk_fft[k].imag();
                const int32_t yar = ref_a[k].real();
                const int32_t yai = ref_a[k].imag();
                prod_a[k] = {
                    static_cast<int16_t>((xr * yar - xi * yai) >> 14),
                    static_cast<int16_t>((xr * yai + xi * yar) >> 14)};
                const int32_t ybr = ref_b[k].real();
                const int32_t ybi = ref_b[k].imag();
                prod_b[k] = {
                    static_cast<int16_t>((xr * ybr - xi * ybi) >> 14),
                    static_cast<int16_t>((xr * ybi + xi * ybr) >> 14)};
            }
            fft_256(prod_a, true);
            fft_256(prod_b, true);

            for (size_t i = 0u; i < 128u; ++i) {
                const int32_t full_pos = base + static_cast<int32_t>(i * 2u);
                if (full_pos >= search_end) break;
                const int32_t ar = prod_a[i].real();
                const int32_t ai = prod_a[i].imag();
                const int32_t br = prod_b[i].real();
                const int32_t bi = prod_b[i].imag();
                const int32_t e0 = ar * ar + ai * ai + br * br + bi * bi;
                const int32_t cr = ar * br + ai * bi;
                const int32_t ci = ai * br - ar * bi;
                const int32_t acr = (cr < 0) ? -cr : cr;
                const int32_t aci = (ci < 0) ? -ci : ci;
                const uint32_t m2 = static_cast<uint32_t>(e0 + 2 * ((acr >= aci) ? acr : aci));
                sum_mag2 += m2;
                ++count_mag2;
                if (m2 > best_mag2) {
                    const int32_t diff = full_pos - best_pos_full;
                    if (diff >= 256 || diff <= -256) {
                        alt_mag2 = best_mag2;
                        alt_pos_full = best_pos_full;
                        alt_nid2 = best_nid2;
                    }
                    best_mag2 = m2;
                    best_pos_full = full_pos;
                    best_nid2 = r;
                } else if (m2 > alt_mag2) {
                    const int32_t diff = full_pos - best_pos_full;
                    if (diff >= 256 || diff <= -256) {
                        alt_mag2 = m2;
                        alt_pos_full = full_pos;
                        alt_nid2 = r;
                    }
                }
            }
        }
    }

    uint32_t mean_mag2 = 1u;
    if (count_mag2 > 0u) {
        if (sum_mag2 <= 0xFFFFFFFFULL) {
            mean_mag2 = static_cast<uint32_t>(sum_mag2) / count_mag2;
        } else {
            mean_mag2 = (static_cast<uint32_t>(sum_mag2 >> 8) / count_mag2) << 8;
        }
    }
    const uint32_t mean_safe = (mean_mag2 > 0u) ? mean_mag2 : 1u;
    if (best_mag2 < mean_safe * 12u) {
        return res;
    }

    PssResult fine0 = track_pss_fine(cap, cap_len, tpl, scs_khz, best_nid2, best_pos_full, 6);
    const uint32_t par0 = best_mag2 / mean_safe;
    fine0.quality = (par0 > 1000u) ? 1000u : static_cast<uint16_t>(par0);
    fine0.found = true;
    res.cand[0] = fine0;
    res.count = 1u;

    if (alt_mag2 >= mean_safe * 12u) {
        PssResult fine1 = track_pss_fine(cap, cap_len, tpl, scs_khz, alt_nid2, alt_pos_full, 6);
        const uint32_t par1 = alt_mag2 / mean_safe;
        fine1.quality = (par1 > 1000u) ? 1000u : static_cast<uint16_t>(par1);
        fine1.found = true;
        res.cand[1] = fine1;
        res.count = 2u;
    }
    return res;
}

SssResult decode_sss_and_ssb_fft(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t scs_khz,
    const PssResult& pss,
    WorkScratch& scratch) {
    SssResult res{};
    if (!pss.found) {
        return res;
    }

    const int32_t sym_pos[4] = {
        pss.peak_pos,
        pss.peak_pos + static_cast<int32_t>(kSymStride),
        pss.peak_pos + static_cast<int32_t>(kSymStride * 2u),
        pss.peak_pos + static_cast<int32_t>(kSymStride * 3u)};

    if (sym_pos[0] < 0 || sym_pos[3] + 256 > static_cast<int32_t>(cap_len)) {
        return res;
    }

    int32_t dc_sum_i = 0;
    int32_t dc_sum_q = 0;
    for (int32_t i = 0; i < 1024; ++i) {
        dc_sum_i += cap[sym_pos[0] + i].real();
        dc_sum_q += cap[sym_pos[0] + i].imag();
    }
    const int32_t dc_i_q4 = dc_sum_i >> 6;
    const int32_t dc_q_q4 = dc_sum_q >> 6;

    int32_t peak_q4 = 16;
    for (int32_t i = 0; i < 1078; ++i) {
        const int32_t di = (static_cast<int32_t>(cap[sym_pos[0] + i].real()) << 4) - dc_i_q4;
        const int32_t dq = (static_cast<int32_t>(cap[sym_pos[0] + i].imag()) << 4) - dc_q_q4;
        const int32_t ai = (di < 0) ? -di : di;
        const int32_t aq = (dq < 0) ? -dq : dq;
        if (ai > peak_q4) peak_q4 = ai;
        if (aq > peak_q4) peak_q4 = aq;
    }
    uint8_t in_shift = 13u;
    while (in_shift > 7u && (peak_q4 << (in_shift - 4u)) > 16000) {
        --in_shift;
    }
    scratch.fft_in_shift = in_shift;

    for (size_t s = 0u; s < 4u; ++s) {
        extract_ofdm_symbol_fft(cap, sym_pos[s], pss.peak_pos, pss.cfo_step_32, dc_i_q4, dc_q_q4, in_shift, scratch.ofdm_fft[s]);
    }

    const int8_t* const pss_ref = tpl.pss_fd[pss.nid2 % 3u];
    complex16_t* const h_raw = scratch.dmrs_h;
    int16_t* const eq_re = scratch.sss_eq_re;
    int16_t* const eq_im = scratch.sss_eq_im;

    for (size_t n = 0u; n < 127u; ++n) {
        const complex16_t yp = scratch.ofdm_fft[0][ssb_bin_for_k(56u + n)];
        const int32_t pr = pss_ref[n];
        h_raw[n] = {
            static_cast<int16_t>(static_cast<int32_t>(yp.real()) * pr),
            static_cast<int16_t>(static_cast<int32_t>(yp.imag()) * pr)};
    }

    for (size_t n = 0u; n < 127u; ++n) {
        const size_t n0 = (n >= 2u) ? (n - 2u) : 0u;
        const size_t n1 = (n >= 1u) ? (n - 1u) : 0u;
        const size_t n3 = (n + 1u < 127u) ? (n + 1u) : 126u;
        const size_t n4 = (n + 2u < 127u) ? (n + 2u) : 126u;
        const int32_t hr = (static_cast<int32_t>(h_raw[n0].real()) +
                            2 * h_raw[n1].real() +
                            2 * h_raw[n].real() +
                            2 * h_raw[n3].real() +
                            h_raw[n4].real()) >>
                           3;
        const int32_t hq = (static_cast<int32_t>(h_raw[n0].imag()) +
                            2 * h_raw[n1].imag() +
                            2 * h_raw[n].imag() +
                            2 * h_raw[n3].imag() +
                            h_raw[n4].imag()) >>
                           3;
        const complex16_t ys = scratch.ofdm_fft[2][ssb_bin_for_k(56u + n)];
        eq_re[n] = clamp_s16((static_cast<int32_t>(ys.real()) * hr + static_cast<int32_t>(ys.imag()) * hq) >> 10);
        eq_im[n] = clamp_s16((static_cast<int32_t>(ys.imag()) * hr - static_cast<int32_t>(ys.real()) * hq) >> 10);
    }

    uint32_t best_mag = 0u;
    uint32_t second_mag = 0u;
    uint32_t sum_mag_s = 0u;
    uint16_t best_nid1 = 0u;
    int32_t best_re = 0;
    int32_t best_im = 0;
    int16_t* const mask_re = scratch.sss_masked_re;
    int16_t* const mask_im = scratch.sss_masked_im;

    for (uint16_t q = 0u; q < 3u; ++q) {
        const size_t m0 = static_cast<size_t>(15u * q + 5u * pss.nid2);
        for (size_t n = 0u; n < 127u; ++n) {
            const int32_t x0v = tpl.sss_x0[(n + m0) % 127u];
            mask_re[n] = static_cast<int16_t>(static_cast<int32_t>(eq_re[n]) * x0v);
            mask_im[n] = static_cast<int16_t>(static_cast<int32_t>(eq_im[n]) * x0v);
        }
        for (uint16_t m1 = 0u; m1 < 112u; ++m1) {
            int32_t acc_re = 0;
            int32_t acc_im = 0;
            size_t idx = m1;
            for (size_t n = 0u; n < 127u; ++n) {
                const int32_t x1v = tpl.sss_x1[idx];
                acc_re += static_cast<int32_t>(mask_re[n]) * x1v;
                acc_im += static_cast<int32_t>(mask_im[n]) * x1v;
                if (++idx == 127u) idx = 0u;
            }
            const uint32_t ar = static_cast<uint32_t>(acc_re < 0 ? -acc_re : acc_re);
            const uint32_t ai = static_cast<uint32_t>(acc_im < 0 ? -acc_im : acc_im);
            const uint32_t mag = (ar >= ai) ? (ar + (ai >> 1)) : (ai + (ar >> 1));
            sum_mag_s += mag >> 4;
            if (mag > best_mag) {
                second_mag = best_mag;
                best_mag = mag;
                best_nid1 = static_cast<uint16_t>(q * 112u + m1);
                best_re = acc_re;
                best_im = acc_im;
            } else if (mag > second_mag) {
                second_mag = mag;
            }
        }
    }

    const uint32_t sec_pos = (second_mag > 0u) ? second_mag : 1u;
    if (best_mag == 0u || best_mag * 3u < sec_pos * 4u || best_mag * 5u < sum_mag_s) {
        return res;
    }

    int32_t sh = 0;
    const int32_t max_sc = (best_re < 0 ? -best_re : best_re) | (best_im < 0 ? -best_im : best_im);
    while ((max_sc >> sh) > 16383) {
        ++sh;
    }
    const int16_t dphase_548 = fxpt_atan2(
        static_cast<int16_t>(best_im >> sh),
        static_cast<int16_t>(best_re >> sh));

    const int32_t scs_hz = (scs_khz == 30u) ? 30000 : 15000;
    const int32_t cfo_err_step_32 = ((static_cast<int32_t>(dphase_548) * 16384) / 548) * 4;
    const int32_t cfo_err_hz = ((static_cast<int32_t>(dphase_548) * scs_hz) >> 8) / 548;
    const int32_t refined_step_32 = pss.cfo_step_32 + cfo_err_step_32;
    const int32_t refined_hz = static_cast<int32_t>(pss.cfo_hz) + cfo_err_hz;

    if (dphase_548 > 180 || dphase_548 < -180) {
        for (size_t s = 1u; s < 4u; ++s) {
            extract_ofdm_symbol_fft(cap, sym_pos[s], pss.peak_pos, refined_step_32, dc_i_q4, dc_q_q4, in_shift, scratch.ofdm_fft[s]);
        }
    }

    uint32_t sss_pwr_s = 0u;
    for (size_t n = 0u; n < 127u; ++n) {
        const complex16_t ys = scratch.ofdm_fft[2][ssb_bin_for_k(56u + n)];
        sss_pwr_s += static_cast<uint32_t>(static_cast<int32_t>(ys.real()) * ys.real() +
                                           static_cast<int32_t>(ys.imag()) * ys.imag()) >>
                     4;
    }

    uint32_t total_ssb_pwr_s = 0u;
    for (size_t s = 0u; s < 4u; ++s) {
        for (size_t k = 0u; k < 240u; ++k) {
            const complex16_t y = scratch.ofdm_fft[s][ssb_bin_for_k(k)];
            total_ssb_pwr_s += static_cast<uint32_t>(static_cast<int32_t>(y.real()) * y.real() +
                                                     static_cast<int32_t>(y.imag()) * y.imag()) >>
                               6;
        }
    }

    const uint32_t mean_rsrp = (sss_pwr_s / 127u) << 4;
    const uint32_t mean_rssi = (total_ssb_pwr_s / 80u) << 6;
    int16_t rssi_16 = power_to_dbm_nr(mean_rssi, in_shift);
    if (rssi_16 < -120) rssi_16 = -120;

    res.found = true;
    res.nid1 = best_nid1;
    res.nid2 = pss.nid2;
    res.pci = static_cast<uint16_t>(best_nid1 * 3u + pss.nid2);
    res.refined_cfo_hz = clamp_s16(refined_hz);
    res.rsrp_dbm = power_to_dbm_nr(mean_rsrp, in_shift);
    res.rssi_dbm = static_cast<int8_t>(rssi_16);
    res.rsrq_db = ratio_to_db(mean_rsrp * 20u, (mean_rssi > 0u) ? mean_rssi : 1u, -20, -3);
    res.snr_db = ratio_to_db(best_mag, sec_pos, -10, 35);
    return res;
}

PbchResult decode_pbch(
    uint16_t pci,
    WorkScratch& scratch) {
    PbchResult res{};
    const uint8_t v = static_cast<uint8_t>(pci & 3u);

    auto dmrs_re = [&](size_t m) -> complex16_t {
        if (m < 60u) {
            return scratch.ofdm_fft[1][ssb_bin_for_k(m * 4u + v)];
        }
        if (m < 72u) {
            return scratch.ofdm_fft[2][ssb_bin_for_k((m - 60u) * 4u + v)];
        }
        if (m < 84u) {
            return scratch.ofdm_fft[2][ssb_bin_for_k(192u + (m - 72u) * 4u + v)];
        }
        return scratch.ofdm_fft[3][ssb_bin_for_k((m - 84u) * 4u + v)];
    };

    int64_t scores[8]{};

    for (uint8_t ibar = 0u; ibar < 8u; ++ibar) {
        const uint32_t c_init =
            ((static_cast<uint32_t>(ibar) + 1u) * (static_cast<uint32_t>(pci >> 2) + 1u) << 11) +
            ((static_cast<uint32_t>(ibar) + 1u) << 6) + v;
        GoldPrbs prbs{};
        prbs.init(c_init);

        int64_t acc_i[3]{0, 0, 0};
        int64_t acc_q[3]{0, 0, 0};
        int64_t metric = 0;
        int32_t prev_i = 0;
        int32_t prev_q = 0;

        for (size_t m = 0u; m < 144u; ++m) {
            const int32_t pr = prbs.next_bit() ? -1 : 1;
            const int32_t pi = prbs.next_bit() ? -1 : 1;
            const complex16_t y = dmrs_re(m);
            const int32_t hi = (static_cast<int32_t>(y.real()) * pr + static_cast<int32_t>(y.imag()) * pi) >> 1;
            const int32_t hq = (static_cast<int32_t>(y.imag()) * pr - static_cast<int32_t>(y.real()) * pi) >> 1;
            const size_t s_idx = (m < 60u) ? 0u : ((m < 84u) ? 1u : 2u);
            acc_i[s_idx] += hi;
            acc_q[s_idx] += hq;
            if (m > 0u && m != 60u && m != 72u && m != 84u) {
                metric += (static_cast<int64_t>(hi) * prev_i + static_cast<int64_t>(hq) * prev_q) >> 6;
            }
            prev_i = hi;
            prev_q = hq;
        }
        int64_t coh = 0;
        for (size_t s = 0u; s < 3u; ++s) {
            coh += (acc_i[s] * acc_i[s] + acc_q[s] * acc_q[s]) >> 10;
        }
        scores[ibar] = metric + coh;
    }

    uint8_t top_ib[3]{0u, 1u, 2u};
    bool picked[8]{};
    for (size_t k = 0u; k < 3u; ++k) {
        int64_t best_s = -1000000000000LL;
        uint8_t best_i = 0u;
        for (uint8_t ib = 0u; ib < 8u; ++ib) {
            if (!picked[ib] && scores[ib] > best_s) {
                best_s = scores[ib];
                best_i = ib;
            }
        }
        picked[best_i] = true;
        top_ib[k] = best_i;
    }

    const int64_t best_metric = scores[top_ib[0]];
    const int64_t second_metric = scores[top_ib[1]];
    if (best_metric <= 0) {
        return res;
    }

    int16_t best_rsrp = -140;
    int8_t best_snr = 0;
    equalize_pbch_for_ibar(pci, top_ib[0], scratch, best_rsrp, best_snr);

    const int64_t sec_pos = (second_metric > 0) ? second_metric : 1;
    if (best_metric * 2 >= sec_pos * 3) {
        res.dmrs_valid = true;
        res.ssb_index = top_ib[0];
        res.dmrs_rsrp_dbm = best_rsrp;
        res.dmrs_snr_db = best_snr;
        res.flags |= nr::CellInfo::kFlagValidDmrs;
    }

    if (try_ibar_polar(pci, top_ib[0], scratch, res)) {
        res.dmrs_rsrp_dbm = best_rsrp;
        res.dmrs_snr_db = best_snr;
        return res;
    }

    for (size_t k = 1u; k < 3u; ++k) {
        const uint8_t alt_ib = top_ib[k];
        if (scores[alt_ib] <= 0) {
            break;
        }
        if (k == 2u && scores[alt_ib] * 2 < best_metric) {
            break;
        }
        int16_t alt_rsrp = -140;
        int8_t alt_snr = 0;
        equalize_pbch_for_ibar(pci, alt_ib, scratch, alt_rsrp, alt_snr);
        if (try_ibar_polar(pci, alt_ib, scratch, res)) {
            res.dmrs_rsrp_dbm = alt_rsrp;
            res.dmrs_snr_db = alt_snr;
            return res;
        }
    }

    return res;
}

}  // namespace nr
