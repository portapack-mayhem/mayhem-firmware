#include "gsm_l1_l2_l3.hpp"
#include "fxpt_atan2.hpp"
#include "sine_table_int8.hpp"

#include <cstring>

namespace gsm {

namespace {

static constexpr int8_t kSchTraining[64] = {
    -1, 1, -1, -1, -1, 1, 1, -1, 1, -1, -1, 1, 1, 1, -1, 1,
    1, 1, 1, 1, 1, -1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1,
    1, 1, -1, 1, -1, -1, 1, -1, 1, -1, 1, 1, 1, -1, 1, -1,
    1, -1, -1, -1, 1, -1, -1, 1, 1, 1, 1, -1, -1, 1, -1, -1};

static constexpr int8_t kNormalTsc[8][26] = {
    {1, 1, -1, 1, 1, -1, 1, -1, -1, -1, 1, 1, 1, 1, -1, 1, 1, 1, -1, 1, 1, -1, 1, -1, -1, -1},
    {1, 1, -1, 1, -1, -1, 1, -1, -1, -1, 1, -1, -1, -1, -1, 1, 1, 1, -1, 1, -1, -1, 1, -1, -1, -1},
    {1, -1, 1, 1, 1, 1, -1, -1, -1, 1, -1, -1, -1, 1, -1, 1, 1, -1, 1, 1, 1, 1, -1, -1, -1, 1},
    {1, -1, 1, 1, 1, -1, -1, -1, -1, 1, -1, -1, 1, -1, 1, 1, 1, -1, 1, 1, 1, -1, -1, -1, -1, 1},
    {1, 1, 1, -1, -1, 1, -1, 1, -1, -1, -1, 1, 1, -1, 1, 1, 1, 1, 1, -1, -1, 1, -1, 1, -1, -1},
    {1, -1, 1, 1, -1, -1, -1, 1, -1, 1, -1, -1, 1, 1, 1, 1, 1, -1, 1, 1, -1, -1, -1, 1, -1, 1},
    {-1, 1, -1, 1, 1, -1, -1, -1, -1, -1, 1, -1, -1, 1, 1, 1, -1, 1, -1, 1, 1, -1, -1, -1, -1, -1},
    {-1, -1, -1, 1, -1, -1, -1, -1, 1, 1, 1, -1, 1, 1, -1, 1, -1, -1, -1, 1, -1, -1, -1, -1, 1, 1}};

static constexpr uint8_t kConvOut[32] = {
    0, 3, 1, 2, 0, 3, 1, 2,
    3, 0, 2, 1, 3, 0, 2, 1,
    3, 0, 2, 1, 3, 0, 2, 1,
    0, 3, 1, 2, 0, 3, 1, 2};

static constexpr uint16_t kSchCrcPoly = 0x175u;
static constexpr uint16_t kSchCrcMask = 0x3FFu;
static constexpr uint64_t kFirePoly = 0x0004820009ULL;
static constexpr uint64_t kFireMask = 0xFFFFFFFFFFULL;

inline complex16_t derotate_sym(const complex16_t s, uint32_t sym_idx) {
    switch (sym_idx & 3u) {
        case 0u:
            return s;
        case 1u:
            return {s.imag(), static_cast<int16_t>(-s.real())};
        case 2u:
            return {static_cast<int16_t>(-s.real()), static_cast<int16_t>(-s.imag())};
        default:
            return {static_cast<int16_t>(-s.imag()), s.real()};
    }
}

inline complex16_t rotate_phase_i16(const complex16_t s, int32_t angle_16) {
    const uint8_t sin_idx = static_cast<uint8_t>((angle_16 >> 8) & 0xFF);
    const uint8_t cos_idx = static_cast<uint8_t>((sin_idx + 64u) & 0xFFu);
    const int32_t cs = sine_table_i8[cos_idx];
    const int32_t sn = sine_table_i8[sin_idx];
    const int32_t ri = (static_cast<int32_t>(s.real()) * cs - static_cast<int32_t>(s.imag()) * sn) >> 7;
    const int32_t rq = (static_cast<int32_t>(s.real()) * sn + static_cast<int32_t>(s.imag()) * cs) >> 7;
    return {static_cast<int16_t>(ri), static_cast<int16_t>(rq)};
}

inline int8_t clamp_soft(int32_t v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return static_cast<int8_t>(v);
}

uint16_t sch_crc_rem(const uint8_t* bits, size_t count) {
    uint16_t rem = 0u;
    for (size_t i = 0; i < count; ++i) {
        const uint16_t top = (rem >> 9) & 1u;
        rem = static_cast<uint16_t>(((rem << 1) & kSchCrcMask) | (bits[i] & 1u));
        if (top) {
            rem ^= kSchCrcPoly;
        }
    }
    return rem;
}

uint64_t fire_rem(const uint8_t* bits, size_t count) {
    uint64_t rem = 0ULL;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t top = (rem >> 39) & 1ULL;
        rem = ((rem << 1) & kFireMask) | (bits[i] & 1ULL);
        if (top) {
            rem ^= kFirePoly;
        }
    }
    return rem;
}

bool fire_check_and_correct(uint8_t bits[224]) {
    const uint64_t rem = fire_rem(bits, 224u);
    uint64_t syn = rem ^ kFireMask;
    if (syn == 0ULL) {
        return true;
    }
    constexpr uint64_t full_poly = kFirePoly | (1ULL << 40);
    for (int shift = 0; shift < 224; ++shift) {
        if ((syn & 0xFFFFFFF000ULL) == 0ULL && syn != 0ULL) {
            const int end_bit = 223 - shift;
            bool ok = true;
            for (int k = 0; k < 12; ++k) {
                if ((syn >> k) & 1ULL) {
                    const int pos = end_bit - k;
                    if (pos < 0 || pos >= 224) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok) {
                for (int k = 0; k < 12; ++k) {
                    if ((syn >> k) & 1ULL) {
                        bits[end_bit - k] ^= 1u;
                    }
                }
                if (fire_rem(bits, 224u) == kFireMask) {
                    return true;
                }
                for (int k = 0; k < 12; ++k) {
                    if ((syn >> k) & 1ULL) {
                        bits[end_bit - k] ^= 1u;
                    }
                }
            }
        }
        if (syn & 1ULL) {
            syn = (syn ^ full_poly) >> 1;
        } else {
            syn >>= 1;
        }
    }
    return false;
}

struct BitReader {
    const uint8_t* data;
    size_t bit_len;
    size_t pos;

    uint16_t read(size_t n) {
        uint16_t v = 0u;
        for (size_t i = 0; i < n; ++i) {
            v <<= 1;
            if (pos < bit_len) {
                const uint8_t b = (data[pos >> 3] >> (7u - (pos & 7u))) & 1u;
                v |= b;
            }
            ++pos;
        }
        return v;
    }

    bool read_csn_h() {
        if (pos >= bit_len) {
            return false;
        }
        const uint8_t bit = (data[pos >> 3] >> (7u - (pos & 7u))) & 1u;
        const uint8_t pad = (0x2Bu >> (7u - (pos & 7u))) & 1u;
        ++pos;
        return bit != pad;
    }
};

void add_neighbor_unique(NeighborList& list, uint16_t arfcn) {
    if (arfcn >= 1024u) {
        return;
    }
    for (uint8_t i = 0; i < list.count; ++i) {
        if (list.arfcns[i] == arfcn) {
            return;
        }
    }
    if (list.count < kMaxNeighbors) {
        list.arfcns[list.count++] = arfcn;
    }
}

uint16_t greatest_power_of_2_less_or_equal(uint16_t x) {
    uint16_t p = 1u;
    while ((static_cast<uint32_t>(p) << 1) <= x) {
        p <<= 1;
    }
    return p;
}

uint16_t smod(int32_t a, uint16_t m) {
    int32_t r = a % static_cast<int32_t>(m);
    if (r < 0) {
        r += static_cast<int32_t>(m);
    }
    return static_cast<uint16_t>(r);
}

void decode_range_w_list(const uint16_t* w, size_t w_count, uint16_t orig_range, uint16_t f0, bool has_f0, NeighborList& out) {
    if (has_f0) {
        add_neighbor_unique(out, f0);
    }
    for (size_t k = 1; k <= w_count; ++k) {
        if (w[k - 1] == 0u) {
            continue;
        }
        size_t idx = k;
        uint16_t n = w[idx - 1];
        while (idx > 1u) {
            const uint16_t g = greatest_power_of_2_less_or_equal(static_cast<uint16_t>(idx));
            const uint16_t range = static_cast<uint16_t>(orig_range / g);
            if (idx & 1u) {
                const uint16_t parent = static_cast<uint16_t>(idx >> 1);
                const uint16_t base = w[parent - 1];
                const int32_t half = static_cast<int32_t>((range - 1u) >> 1);
                n = static_cast<uint16_t>(smod(static_cast<int32_t>(base) + static_cast<int32_t>(n) - 1 - half, range) + 1u);
                idx = parent;
            } else {
                const uint16_t parent = static_cast<uint16_t>(idx >> 1);
                const uint16_t base = w[parent - 1];
                n = static_cast<uint16_t>(smod(static_cast<int32_t>(base) + static_cast<int32_t>(n) - 1, range) + 1u);
                idx = parent;
            }
        }
        if (has_f0) {
            add_neighbor_unique(out, static_cast<uint16_t>((f0 + n) & 1023u));
        } else {
            add_neighbor_unique(out, static_cast<uint16_t>(n & 1023u));
        }
    }
}

void parse_ba_list(const uint8_t bytes[16], uint8_t si_type, NeighborList& out) {
    out.si_type = si_type;
    out.count = 0u;
    const uint8_t b0 = bytes[0];
    if ((b0 & 0xC0u) == 0x00u) {
        for (uint16_t arfcn = 1u; arfcn <= 124u; ++arfcn) {
            const uint16_t bit_from_end = static_cast<uint16_t>(124u - arfcn);
            const size_t byte_idx = static_cast<size_t>((bit_from_end + 4u) >> 3);
            const uint8_t bit_in_byte = static_cast<uint8_t>(7u - ((bit_from_end + 4u) & 7u));
            if ((bytes[byte_idx] >> bit_in_byte) & 1u) {
                add_neighbor_unique(out, arfcn);
            }
        }
        return;
    }

    if ((b0 & 0xC0u) != 0x80u) {
        return;
    }

    if ((b0 & 0x0Eu) == 0x0Eu) {
        BitReader br{bytes, 128u, 7u};
        const uint16_t orig = br.read(10u);
        add_neighbor_unique(out, orig);
        for (uint16_t k = 1u; k <= 111u; ++k) {
            if (br.read(1u) != 0u) {
                add_neighbor_unique(out, static_cast<uint16_t>((orig + k) & 1023u));
            }
        }
        return;
    }

    uint16_t w[28]{};
    size_t w_count = 0u;

    if ((b0 & 0x0Cu) == 0x00u) {
        BitReader br{bytes, 128u, 6u};
        const uint16_t f0_flag = br.read(1u);
        if (f0_flag) {
            add_neighbor_unique(out, 0u);
        }
        static constexpr uint8_t bits_1024[16] = {10, 9, 9, 8, 8, 8, 8, 7, 7, 7, 7, 7, 7, 7, 7, 6};
        for (size_t i = 0; i < 16u; ++i) {
            const uint16_t val = br.read(bits_1024[i]);
            if (val == 0u) break;
            w[w_count++] = val;
        }
        decode_range_w_list(w, w_count, 1023u, 0u, false, out);
        return;
    }

    if ((b0 & 0x0Eu) == 0x08u) {
        BitReader br{bytes, 128u, 7u};
        const uint16_t orig = br.read(10u);
        static constexpr uint8_t bits_512[17] = {9, 8, 8, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 5, 5};
        for (size_t i = 0; i < 17u; ++i) {
            const uint16_t val = br.read(bits_512[i]);
            if (val == 0u) break;
            w[w_count++] = val;
        }
        decode_range_w_list(w, w_count, 511u, orig, true, out);
        return;
    }

    if ((b0 & 0x0Eu) == 0x0Au) {
        BitReader br{bytes, 128u, 7u};
        const uint16_t orig = br.read(10u);
        static constexpr uint8_t bits_256[21] = {8, 7, 7, 6, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4};
        for (size_t i = 0; i < 21u; ++i) {
            const uint16_t val = br.read(bits_256[i]);
            if (val == 0u) break;
            w[w_count++] = val;
        }
        decode_range_w_list(w, w_count, 255u, orig, true, out);
        return;
    }

    if ((b0 & 0x0Eu) == 0x0Cu) {
        BitReader br{bytes, 128u, 7u};
        const uint16_t orig = br.read(10u);
        static constexpr uint8_t bits_128[28] = {
            7, 6, 6, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4,
            3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3};
        for (size_t i = 0; i < 28u; ++i) {
            const uint16_t val = br.read(bits_128[i]);
            if (val == 0u) break;
            w[w_count++] = val;
        }
        decode_range_w_list(w, w_count, 127u, orig, true, out);
    }
}

void parse_lai(const uint8_t* p, CellInfo& cell) {
    const uint8_t mcc_d1 = p[0] & 0x0Fu;
    const uint8_t mcc_d2 = p[0] >> 4;
    const uint8_t mcc_d3 = p[1] & 0x0Fu;
    const uint8_t mnc_d3 = p[1] >> 4;
    const uint8_t mnc_d1 = p[2] & 0x0Fu;
    const uint8_t mnc_d2 = p[2] >> 4;

    if (mcc_d1 <= 9u && mcc_d2 <= 9u && mcc_d3 <= 9u && mnc_d1 <= 9u && mnc_d2 <= 9u) {
        cell.mcc = static_cast<uint16_t>(mcc_d1 * 100u + mcc_d2 * 10u + mcc_d3);
        if (mnc_d3 == 0x0Fu) {
            cell.mnc = static_cast<uint16_t>(mnc_d1 * 10u + mnc_d2);
            cell.flags &= static_cast<uint8_t>(~CellInfo::kFlagMnc3Digit);
        } else if (mnc_d3 <= 9u) {
            cell.mnc = static_cast<uint16_t>(mnc_d1 * 100u + mnc_d2 * 10u + mnc_d3);
            cell.flags |= CellInfo::kFlagMnc3Digit;
        }
    }
    cell.lac = static_cast<uint16_t>((static_cast<uint16_t>(p[3]) << 8) | p[4]);
}

void parse_cell_selection(const uint8_t* p, CellInfo& cell) {
    cell.ms_txpwr_max_cch = p[0] & 0x1Fu;
    cell.rxlev_access_min = p[1] & 0x3Fu;
}

}  // namespace

int8_t sine_i8(uint8_t idx) {
    return sine_table_i8[idx];
}

int8_t log2_db_from_ratio(uint32_t num, uint32_t den) {
    if (den == 0u) {
        return 40;
    }
    if (num == 0u) {
        return -20;
    }
    int32_t shift = 0;
    uint32_t n = num;
    uint32_t d = den;
    while (n >= (d << 1) && shift < 20) {
        d <<= 1;
        ++shift;
    }
    while (n < d && shift > -20) {
        n <<= 1;
        --shift;
    }
    const int32_t frac = (d > 0u) ? static_cast<int32_t>(((n - d) * 3u) / d) : 0;
    const int32_t db = shift * 3 + frac;
    if (db > 45) return 45;
    if (db < -20) return -20;
    return static_cast<int8_t>(db);
}

SchSyncResult correlate_and_demod_sch(
    const complex16_t* samples,
    size_t sample_count,
    int32_t search_start,
    int32_t search_end,
    int8_t soft_bits_out[78]) {
    SchSyncResult res{};
    if (search_start < 0) search_start = 0;
    const int32_t max_start = static_cast<int32_t>(sample_count) - static_cast<int32_t>(148u * kSamplesPerSymbol);
    if (search_end > max_start) search_end = max_start;
    if (search_start > search_end) {
        return res;
    }

    int32_t coarse_best_off = search_start;
    int64_t coarse_best_mag2 = 0;
    const int32_t step = (search_end - search_start > 48) ? 2 : 1;

    for (int32_t off = search_start; off <= search_end; off += step) {
        int32_t hi = 0;
        int32_t hq = 0;
        for (uint32_t m = 16u; m < 48u; ++m) {
            const uint32_t sym = 42u + m;
            const complex16_t r = derotate_sym(samples[off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
            const int32_t t = kSchTraining[m];
            hi += r.real() * t;
            hq += r.imag() * t;
        }
        const int64_t mag2 = static_cast<int64_t>(hi) * hi + static_cast<int64_t>(hq) * hq;
        if (mag2 > coarse_best_mag2) {
            coarse_best_mag2 = mag2;
            coarse_best_off = off;
        }
    }

    int32_t fine_start = (step == 1) ? search_start : (coarse_best_off - 4);
    int32_t fine_end = (step == 1) ? search_end : (coarse_best_off + 4);
    if (fine_start < search_start) fine_start = search_start;
    if (fine_end > search_end) fine_end = search_end;

    int64_t best_mag2 = 0;
    int32_t best_off = fine_start;
    int32_t best_h1_i = 0;
    int32_t best_h1_q = 0;
    int32_t best_h2_i = 0;
    int32_t best_h2_q = 0;
    int64_t best_energy = 1;

    for (int32_t off = fine_start; off <= fine_end; ++off) {
        int32_t h1_i = 0;
        int32_t h1_q = 0;
        int32_t h2_i = 0;
        int32_t h2_q = 0;
        int64_t energy = 0;

        for (uint32_t m = 0; m < 32u; ++m) {
            const uint32_t sym = 42u + m;
            const complex16_t r = derotate_sym(samples[off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
            const int32_t t = kSchTraining[m];
            h1_i += r.real() * t;
            h1_q += r.imag() * t;
            energy += static_cast<int64_t>(r.real()) * r.real() + static_cast<int64_t>(r.imag()) * r.imag();
        }
        for (uint32_t m = 32u; m < 64u; ++m) {
            const uint32_t sym = 42u + m;
            const complex16_t r = derotate_sym(samples[off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
            const int32_t t = kSchTraining[m];
            h2_i += r.real() * t;
            h2_q += r.imag() * t;
            energy += static_cast<int64_t>(r.real()) * r.real() + static_cast<int64_t>(r.imag()) * r.imag();
        }

        const int64_t hi = static_cast<int64_t>(h1_i) + h2_i;
        const int64_t hq = static_cast<int64_t>(h1_q) + h2_q;
        const int64_t mag2 = hi * hi + hq * hq;
        if (mag2 > best_mag2) {
            best_mag2 = mag2;
            best_off = off;
            best_h1_i = h1_i;
            best_h1_q = h1_q;
            best_h2_i = h2_i;
            best_h2_q = h2_q;
            best_energy = (energy > 0) ? energy : 1;
        }
    }

    uint64_t qn = static_cast<uint64_t>(best_mag2 >> 6);
    uint64_t qd = static_cast<uint64_t>(best_energy);
    while (qn > 0x3FFFFFULL || qd > 0xFFFFFFFFULL) {
        qn >>= 1;
        qd >>= 1;
    }
    const uint32_t quality = (qd > 0ULL) ? ((static_cast<uint32_t>(qn) * 1000u) / static_cast<uint32_t>(qd)) : 0u;
    res.corr_quality = (quality > 1000u) ? 1000u : static_cast<uint16_t>(quality);
    res.best_offset = best_off;

    if (quality < 140u) {
        return res;
    }

    const int64_t cross_re = static_cast<int64_t>(best_h2_i) * best_h1_i + static_cast<int64_t>(best_h2_q) * best_h1_q;
    const int64_t cross_im = static_cast<int64_t>(best_h2_q) * best_h1_i - static_cast<int64_t>(best_h2_i) * best_h1_q;
    int32_t shift_bits = 0;
    int64_t max_c = (cross_re < 0 ? -cross_re : cross_re) | (cross_im < 0 ? -cross_im : cross_im);
    while ((max_c >> shift_bits) > 16383) {
        ++shift_bits;
    }
    const int16_t dphase_32sym = fxpt_atan2(
        static_cast<int16_t>(cross_im >> shift_bits),
        static_cast<int16_t>(cross_re >> shift_bits));
    const int32_t dphase_per_sym = static_cast<int32_t>(dphase_32sym) / 32;
    res.residual_dphi = static_cast<int32_t>(dphase_32sym) / static_cast<int32_t>(32u * kSamplesPerSymbol);

    const int32_t h_i = (best_h1_i + best_h2_i) >> 6;
    const int32_t h_q = (best_h1_q + best_h2_q) >> 6;

    int64_t err_energy = 0;
    int64_t sig_energy = 0;
    for (uint32_t m = 0; m < 64u; ++m) {
        const uint32_t sym = 42u + m;
        complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t ang = -dphase_per_sym * (static_cast<int32_t>(m) - 32);
        r = rotate_phase_i16(r, ang);
        const int32_t t = kSchTraining[m];
        const int32_t ei = static_cast<int32_t>(r.real()) - h_i * t;
        const int32_t eq = static_cast<int32_t>(r.imag()) - h_q * t;
        err_energy += static_cast<int64_t>(ei) * ei + static_cast<int64_t>(eq) * eq;
        sig_energy += static_cast<int64_t>(h_i) * h_i + static_cast<int64_t>(h_q) * h_q;
    }
    res.snr_db = log2_db_from_ratio(
        static_cast<uint32_t>(sig_energy >> 8),
        static_cast<uint32_t>((err_energy >> 8) + 1));

    const uint32_t h_mag2 = static_cast<uint32_t>(h_i * h_i + h_q * h_q);
    const int32_t norm = static_cast<int32_t>(h_mag2 > 64u ? (h_mag2 / 64u) : 1u);

    for (uint32_t i = 0; i < 39u; ++i) {
        const uint32_t sym = 3u + i;
        complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t ang = -dphase_per_sym * (static_cast<int32_t>(sym) - 74);
        r = rotate_phase_i16(r, ang);
        const int32_t dot = static_cast<int32_t>(r.real()) * h_i + static_cast<int32_t>(r.imag()) * h_q;
        soft_bits_out[i] = clamp_soft(dot / norm);
    }
    for (uint32_t i = 0; i < 39u; ++i) {
        const uint32_t sym = 106u + i;
        complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t ang = -dphase_per_sym * (static_cast<int32_t>(sym) - 74);
        r = rotate_phase_i16(r, ang);
        const int32_t dot = static_cast<int32_t>(r.real()) * h_i + static_cast<int32_t>(r.imag()) * h_q;
        soft_bits_out[39u + i] = clamp_soft(dot / norm);
    }

    res.found = true;
    return res;
}

NormalBurstResult correlate_and_demod_normal(
    const complex16_t* samples,
    size_t sample_count,
    int32_t expected_start,
    int32_t search_radius,
    uint8_t bcc,
    int8_t soft_bits_out[114]) {
    NormalBurstResult res{};
    const int8_t* tsc = kNormalTsc[bcc & 7u];

    int32_t s_start = expected_start - search_radius;
    int32_t s_end = expected_start + search_radius;
    if (s_start < 0) s_start = 0;
    const int32_t max_start = static_cast<int32_t>(sample_count) - static_cast<int32_t>(148u * kSamplesPerSymbol);
    if (s_end > max_start) s_end = max_start;
    if (s_start > s_end) {
        return res;
    }

    int64_t best_mag2 = 0;
    int32_t best_off = expected_start;

    for (int32_t off = s_start; off <= s_end; ++off) {
        int32_t hi = 0;
        int32_t hq = 0;
        for (uint32_t m = 5u; m < 21u; ++m) {
            const uint32_t sym = 61u + m;
            const complex16_t r = derotate_sym(samples[off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
            const int32_t t = tsc[m];
            hi += r.real() * t;
            hq += r.imag() * t;
        }
        const int64_t mag2 = static_cast<int64_t>(hi) * hi + static_cast<int64_t>(hq) * hq;
        if (mag2 > best_mag2) {
            best_mag2 = mag2;
            best_off = off;
        }
    }

    int32_t h1_i = 0;
    int32_t h1_q = 0;
    int32_t h2_i = 0;
    int32_t h2_q = 0;
    for (uint32_t m = 0; m < 13u; ++m) {
        const uint32_t sym = 61u + m;
        const complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t t = tsc[m];
        h1_i += r.real() * t;
        h1_q += r.imag() * t;
    }
    for (uint32_t m = 13u; m < 26u; ++m) {
        const uint32_t sym = 61u + m;
        const complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t t = tsc[m];
        h2_i += r.real() * t;
        h2_q += r.imag() * t;
    }

    const int32_t h_i = (h1_i + h2_i) / 26;
    const int32_t h_q = (h1_q + h2_q) / 26;
    const uint32_t h_mag2 = static_cast<uint32_t>(h_i * h_i + h_q * h_q);
    if (h_mag2 < 4u) {
        return res;
    }

    int64_t err_energy = 0;
    int64_t sig_energy = 0;
    for (uint32_t m = 0; m < 26u; ++m) {
        const uint32_t sym = 61u + m;
        const complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t t = tsc[m];
        const int32_t ei = static_cast<int32_t>(r.real()) - h_i * t;
        const int32_t eq = static_cast<int32_t>(r.imag()) - h_q * t;
        err_energy += static_cast<int64_t>(ei) * ei + static_cast<int64_t>(eq) * eq;
        sig_energy += static_cast<int64_t>(h_i) * h_i + static_cast<int64_t>(h_q) * h_q;
    }

    const int64_t cross_re = static_cast<int64_t>(h2_i) * h1_i + static_cast<int64_t>(h2_q) * h1_q;
    const int64_t cross_im = static_cast<int64_t>(h2_q) * h1_i - static_cast<int64_t>(h2_i) * h1_q;
    int32_t shift_bits = 0;
    int64_t max_c = (cross_re < 0 ? -cross_re : cross_re) | (cross_im < 0 ? -cross_im : cross_im);
    while ((max_c >> shift_bits) > 16383) {
        ++shift_bits;
    }
    res.phase_err = fxpt_atan2(
        static_cast<int16_t>(cross_im >> shift_bits),
        static_cast<int16_t>(cross_re >> shift_bits));
    res.timing_offset = best_off - expected_start;
    res.snr_db = log2_db_from_ratio(
        static_cast<uint32_t>(sig_energy >> 6),
        static_cast<uint32_t>((err_energy >> 6) + 1));

    const int32_t norm = static_cast<int32_t>(h_mag2 > 64u ? (h_mag2 / 64u) : 1u);
    for (uint32_t i = 0; i < 57u; ++i) {
        const uint32_t sym = 3u + i;
        const complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t dot = static_cast<int32_t>(r.real()) * h_i + static_cast<int32_t>(r.imag()) * h_q;
        soft_bits_out[i] = clamp_soft(dot / norm);
    }
    for (uint32_t i = 0; i < 57u; ++i) {
        const uint32_t sym = 88u + i;
        const complex16_t r = derotate_sym(samples[best_off + static_cast<int32_t>(sym * kSamplesPerSymbol)], sym);
        const int32_t dot = static_cast<int32_t>(r.real()) * h_i + static_cast<int32_t>(r.imag()) * h_q;
        soft_bits_out[57u + i] = clamp_soft(dot / norm);
    }

    res.found = true;
    return res;
}

void viterbi_decode(
    const int8_t* soft_bits,
    size_t num_out_bits,
    uint8_t* out_bits) {
    static constexpr size_t kMaxBits = 228u;
    if (num_out_bits > kMaxBits) {
        num_out_bits = kMaxBits;
    }

    int32_t metric[16];
    int32_t next_metric[16];
    uint16_t trace[kMaxBits];

    metric[0] = 0;
    for (size_t s = 1; s < 16u; ++s) {
        metric[s] = -1000000;
    }

    for (size_t t = 0; t < num_out_bits; ++t) {
        const int32_t s0 = soft_bits[t * 2u];
        const int32_t s1 = soft_bits[t * 2u + 1u];
        uint16_t mask = 0u;

        for (uint32_t ns = 0; ns < 16u; ++ns) {
            const uint32_t in_bit = ns & 1u;
            const uint32_t ps0 = (ns >> 1);
            const uint32_t ps1 = ps0 | 8u;

            const uint8_t out0 = kConvOut[(ps0 << 1) | in_bit];
            const uint8_t out1 = kConvOut[(ps1 << 1) | in_bit];

            const int32_t bm0 = ((out0 & 2u) ? -s0 : s0) + ((out0 & 1u) ? -s1 : s1);
            const int32_t bm1 = ((out1 & 2u) ? -s0 : s0) + ((out1 & 1u) ? -s1 : s1);

            const int32_t m0 = metric[ps0] + bm0;
            const int32_t m1 = metric[ps1] + bm1;

            if (m1 > m0) {
                next_metric[ns] = m1;
                mask |= static_cast<uint16_t>(1u << ns);
            } else {
                next_metric[ns] = m0;
            }
        }

        trace[t] = mask;
        for (size_t s = 0; s < 16u; ++s) {
            metric[s] = next_metric[s];
        }
    }

    uint32_t state = 0u;
    for (size_t t = num_out_bits; t > 0u; --t) {
        const size_t idx = t - 1u;
        out_bits[idx] = static_cast<uint8_t>(state & 1u);
        const uint32_t prev_hi = (trace[idx] >> state) & 1u;
        state = (state >> 1) | (prev_hi << 3);
    }
}

SchDecodeResult decode_sch(const int8_t soft_bits[78]) {
    SchDecodeResult res{};
    uint8_t bits[39]{};
    viterbi_decode(soft_bits, 39u, bits);

    if (sch_crc_rem(bits, 35u) != kSchCrcMask) {
        return res;
    }

    const uint8_t ncc = static_cast<uint8_t>((bits[7] << 2) | (bits[6] << 1) | bits[5]);
    const uint8_t bcc = static_cast<uint8_t>((bits[4] << 2) | (bits[3] << 1) | bits[2]);
    const uint16_t t1 = static_cast<uint16_t>(
        (bits[1] << 10) | (bits[0] << 9) |
        (bits[15] << 8) | (bits[14] << 7) | (bits[13] << 6) | (bits[12] << 5) |
        (bits[11] << 4) | (bits[10] << 3) | (bits[9] << 2) | (bits[8] << 1) |
        bits[23]);
    const uint8_t t2 = static_cast<uint8_t>(
        (bits[22] << 4) | (bits[21] << 3) | (bits[20] << 2) | (bits[19] << 1) | bits[18]);
    const uint8_t t3_prime = static_cast<uint8_t>(
        (bits[17] << 2) | (bits[16] << 1) | bits[24]);

    if (t2 >= 26u || t3_prime >= 5u) {
        return res;
    }

    const uint32_t t3 = static_cast<uint32_t>(t3_prime) * 10u + 1u;
    const uint32_t fn = 51u * ((t3 + 26u - t2) % 26u) + t3 + 51u * 26u * static_cast<uint32_t>(t1);

    res.valid = true;
    res.ncc = ncc;
    res.bcc = bcc;
    res.bsic = static_cast<uint8_t>((ncc << 3) | bcc);
    res.frame_number = fn;
    return res;
}

bool decode_bcch_block(
    const int8_t burst_soft[4][114],
    uint8_t l2_out[23]) {
    int8_t coded[456];
    for (uint32_t k = 0; k < 456u; ++k) {
        const uint32_t b = k & 3u;
        const uint32_t j = 2u * ((49u * k) % 57u) + ((k >> 2) & 1u);
        coded[k] = burst_soft[b][j];
    }

    uint8_t bits[228]{};
    viterbi_decode(coded, 228u, bits);

    if (!fire_check_and_correct(bits)) {
        return false;
    }

    for (size_t byte_i = 0; byte_i < 23u; ++byte_i) {
        uint8_t val = 0u;
        for (size_t bit_i = 0; bit_i < 8u; ++bit_i) {
            val |= static_cast<uint8_t>((bits[byte_i * 8u + bit_i] & 1u) << bit_i);
        }
        l2_out[byte_i] = val;
    }
    return true;
}

L3ParseResult parse_bcch_l3(
    const uint8_t l2[23],
    CellInfo& cell) {
    L3ParseResult res{};
    if ((l2[0] & 0x03u) != 0x01u) {
        return res;
    }
    const uint8_t l2_len = l2[0] >> 2;
    if (l2_len < 3u || l2_len > 22u) {
        return res;
    }
    if (l2[1] != 0x06u) {
        return res;
    }

    const uint8_t msg_type = l2[2];
    switch (msg_type) {
        case 0x1Bu: {
            if (l2_len < 18u) break;
            cell.cid = static_cast<uint16_t>((static_cast<uint16_t>(l2[3]) << 8) | l2[4]);
            parse_lai(&l2[5], cell);
            if ((l2[10] >> 6) & 1u) {
                cell.flags |= CellInfo::kFlagAtt;
            } else {
                cell.flags &= static_cast<uint8_t>(~CellInfo::kFlagAtt);
            }
            cell.bs_ag_blks_res = (l2[10] >> 3) & 0x07u;
            cell.ccch_conf = l2[10] & 0x07u;
            cell.bs_pa_mfrms = static_cast<uint8_t>((l2[11] & 0x07u) + 2u);
            cell.t3212 = l2[12];
            if ((l2[13] >> 6) & 1u) {
                cell.flags |= CellInfo::kFlagPwrc;
            } else {
                cell.flags &= static_cast<uint8_t>(~CellInfo::kFlagPwrc);
            }
            parse_cell_selection(&l2[14], cell);

            BitReader br{&l2[19], 32u, 0u};
            if (br.read_csn_h()) {
                br.read(15u);
            }
            if (br.read_csn_h()) {
                br.read(2u);
            }
            br.read_csn_h();
            br.read_csn_h();
            if (br.read_csn_h()) {
                br.read(3u);
            }
            if (br.read_csn_h()) {
                cell.flags |= CellInfo::kFlagGprs;
            }
            cell.flags |= CellInfo::kFlagValidSi3;
            cell.si_mask |= 0x01u;
            res.updated_cell = true;
            break;
        }
        case 0x1Cu: {
            if (l2_len < 12u) break;
            parse_lai(&l2[3], cell);
            parse_cell_selection(&l2[8], cell);

            size_t idx = 13u;
            const size_t l2_end = static_cast<size_t>(l2_len) + 1u;
            if (idx + 4u <= l2_end && l2[idx] == 0x64u) {
                cell.flags |= CellInfo::kFlagCbch;
                idx += 4u;
            }
            if (idx + 2u <= l2_end && l2[idx] == 0x72u) {
                const size_t ma_len = l2[idx + 1u];
                idx += 2u + ma_len;
            }
            if (idx < 23u) {
                BitReader br{&l2[idx], (23u - idx) * 8u, 0u};
                if (br.read_csn_h()) {
                    br.read(15u);
                }
                if (br.read_csn_h()) {
                    br.read(2u);
                }
                if (br.read_csn_h()) {
                    cell.flags |= CellInfo::kFlagGprs;
                }
            }
            cell.flags |= CellInfo::kFlagValidSi4;
            cell.si_mask |= 0x02u;
            res.updated_cell = true;
            break;
        }
        case 0x1Au:
        case 0x02u:
        case 0x03u: {
            if (l2_len < 18u) break;
            parse_ba_list(&l2[3], msg_type, res.neighbors);
            if (msg_type == 0x1Au) cell.si_mask |= 0x04u;
            if (msg_type == 0x02u) cell.si_mask |= 0x08u;
            if (msg_type == 0x03u) cell.si_mask |= 0x10u;
            res.has_neighbors = res.neighbors.count > 0u;
            res.updated_cell = true;
            break;
        }
        default:
            break;
    }
    return res;
}

}  // namespace gsm
