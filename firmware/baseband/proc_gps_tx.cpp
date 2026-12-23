#include "proc_gps_tx.hpp"

#include <cstring>

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t gps_tx_storage[sizeof(GpsTxProcessor)];

constexpr int64_t kAMm = 26559999994LL;
constexpr uint64_t kN0PerMsQ32 = 428219724571ULL;
constexpr uint64_t kOePerMsQ32 = 214088516080ULL;
constexpr int64_t kCarrQ16PerMm = 1479160986130LL;
constexpr int64_t kCodeQ16PerMm = 960494147LL;
constexpr int64_t kSagnacQ50 = 273863LL;
constexpr int64_t kCmmPerMs = 299792458LL;
constexpr int64_t kInv204600Q48 = 1375731712LL;

constexpr uint32_t kParMask25 = 0xEC7CD2u;
constexpr uint32_t kParMask26 = 0x763E69u;
constexpr uint32_t kParMask27 = 0xBB1F34u;
constexpr uint32_t kParMask28 = 0x5D8F9Au;
constexpr uint32_t kParMask29 = 0xAEC7CDu;
constexpr uint32_t kParMask30 = 0x2DEA27u;

constexpr uint8_t kG2Taps[32][2] = {
    {2u, 6u},
    {3u, 7u},
    {4u, 8u},
    {5u, 9u},
    {1u, 9u},
    {2u, 10u},
    {1u, 8u},
    {2u, 9u},
    {3u, 10u},
    {2u, 3u},
    {3u, 4u},
    {5u, 6u},
    {6u, 7u},
    {7u, 8u},
    {8u, 9u},
    {9u, 10u},
    {1u, 4u},
    {2u, 5u},
    {3u, 6u},
    {4u, 7u},
    {5u, 8u},
    {6u, 9u},
    {1u, 3u},
    {4u, 6u},
    {5u, 7u},
    {6u, 8u},
    {7u, 9u},
    {8u, 10u},
    {1u, 6u},
    {2u, 7u},
    {3u, 8u},
    {4u, 9u}};

constexpr int32_t kSinQ30[129] = {
    0, 13176464, 26350943, 39521455,
    52686014, 65842639, 78989349, 92124163,
    105245103, 118350194, 131437462, 144504935,
    157550647, 170572633, 183568930, 196537583,
    209476638, 222384147, 235258165, 248096755,
    260897982, 273659918, 286380643, 299058239,
    311690799, 324276419, 336813204, 349299266,
    361732726, 374111709, 386434353, 398698801,
    410903207, 423045732, 435124548, 447137835,
    459083786, 470960600, 482766489, 494499676,
    506158392, 517740883, 529245404, 540670223,
    552013618, 563273883, 574449320, 585538248,
    596538995, 607449906, 618269338, 628995660,
    639627258, 650162530, 660599890, 670937767,
    681174602, 691308855, 701339000, 711263525,
    721080937, 730789757, 740388522, 749875788,
    759250125, 768510122, 777654384, 786681534,
    795590213, 804379079, 813046808, 821592095,
    830013654, 838310216, 846480531, 854523370,
    862437520, 870221790, 877875009, 885396022,
    892783698, 900036924, 907154608, 914135678,
    920979082, 927683790, 934248793, 940673101,
    946955747, 953095785, 959092290, 964944360,
    970651112, 976211688, 981625251, 986890984,
    992008094, 996975812, 1001793390, 1006460100,
    1010975242, 1015338134, 1019548121, 1023604567,
    1027506862, 1031254418, 1034846671, 1038283080,
    1041563127, 1044686319, 1047652185, 1050460278,
    1053110176, 1055601479, 1057933813, 1060106826,
    1062120190, 1063973603, 1065666786, 1067199483,
    1068571464, 1069782521, 1070832474, 1071721163,
    1072448455, 1073014240, 1073418433, 1073660973,
    1073741824};

inline __attribute__((always_inline)) uint32_t sadd16(uint32_t a, uint32_t b) {
    uint32_t res;
    asm("sadd16 %0, %1, %2" : "=r"(res) : "r"(a), "r"(b));
    return res;
}

inline __attribute__((always_inline)) uint32_t pack_i16(int32_t lo, int32_t hi) {
    uint32_t res;
    asm("pkhbt %0, %1, %2, lsl #16" : "=r"(res) : "r"(lo), "r"(hi));
    return res;
}

inline uint32_t parity24(uint32_t v) {
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1u;
}

inline int32_t div_204600(int64_t x) {
    const int64_t hi = x >> 16;
    const int64_t lo = x & 0xFFFFLL;
    return static_cast<int32_t>(((hi * kInv204600Q48) >> 32) + ((lo * kInv204600Q48) >> 48));
}

void fast_zero_iq(complex8_t* dst, size_t count) {
    uint32_t* p = reinterpret_cast<uint32_t*>(dst);
    size_t words = count >> 1;
    while (words >= 4u) {
        p[0] = 0u;
        p[1] = 0u;
        p[2] = 0u;
        p[3] = 0u;
        p += 4;
        words -= 4u;
    }
    while (words-- > 0u) {
        *p++ = 0u;
    }
}

}  // namespace

void* GpsTxProcessor::operator new(size_t) {
    return gps_tx_storage;
}

void GpsTxProcessor::operator delete(void*) noexcept {
}

GpsTxProcessor::GpsTxProcessor() {
    init_iq_lut();
    baseband_thread.start();
}

int32_t GpsTxProcessor::sin_q30(uint32_t ang) {
    const uint32_t quad = ang >> 30;
    uint32_t rem = ang & 0x3FFFFFFFu;
    if (quad & 1u) {
        rem = 0x40000000u - rem;
    }
    const uint32_t idx = rem >> 23;
    const uint32_t frac = rem & 0x7FFFFFu;
    const int64_t delta = (static_cast<int64_t>(frac) * 1686629713LL) >> 30;
    const int64_t s0 = kSinQ30[idx];
    const int64_t c0 = kSinQ30[128u - idx];
    const int64_t d2 = (delta * delta) >> 31;
    const int64_t d3_raw = (d2 * delta) >> 30;
    const int64_t d3 = (d3_raw * 1431655765LL) >> 32;
    int64_t val = s0 + ((delta * c0) >> 30) - ((d2 * s0) >> 30) - ((d3 * c0) >> 30);
    if (quad >= 2u) {
        val = -val;
    }
    return static_cast<int32_t>(val);
}

int32_t GpsTxProcessor::cos_q30(uint32_t ang) {
    return sin_q30(ang + 0x40000000u);
}

uint64_t GpsTxProcessor::isqrt64(uint64_t x) {
    uint64_t res = 0ULL;
    uint64_t bit = 1ULL << 62;
    while (bit > x) {
        bit >>= 2;
    }
    while (bit != 0ULL) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

void GpsTxProcessor::init_iq_lut() {
    for (size_t i = 0u; i < 256u; ++i) {
        const uint32_t ang = static_cast<uint32_t>(i) << 24;
        const int64_t c = cos_q30(ang);
        const int64_t s = sin_q30(ang);
        const int32_t ci = static_cast<int32_t>((c * 20LL + ((c >= 0) ? (1LL << 29) : -(1LL << 29))) >> 30);
        const int32_t si = static_cast<int32_t>((s * 20LL + ((s >= 0) ? (1LL << 29) : -(1LL << 29))) >> 30);
        iq_lut_[i] = pack_i16(ci, si);
    }
}

void GpsTxProcessor::generate_ca_code(uint8_t prn, uint32_t out_words[32]) {
    std::memset(out_words, 0, 32u * sizeof(uint32_t));
    if (prn < 1u || prn > 32u) {
        prn = 1u;
    }
    const uint8_t t1 = static_cast<uint8_t>(kG2Taps[prn - 1u][0] - 1u);
    const uint8_t t2 = static_cast<uint8_t>(kG2Taps[prn - 1u][1] - 1u);
    uint16_t g1 = 0x3FFu;
    uint16_t g2 = 0x3FFu;

    for (size_t c = 0u; c < 1023u; ++c) {
        const uint32_t g1_out = (g1 >> 9) & 1u;
        const uint32_t g2_out = (((g2 >> t1) ^ (g2 >> t2)) & 1u);
        const uint32_t chip = g1_out ^ g2_out;
        if (chip != 0u) {
            out_words[c >> 5] |= (1u << (c & 31u));
        }

        const uint16_t fb1 = static_cast<uint16_t>(((g1 >> 2) ^ (g1 >> 9)) & 1u);
        const uint16_t fb2 = static_cast<uint16_t>(
            ((g2 >> 1) ^ (g2 >> 2) ^ (g2 >> 5) ^ (g2 >> 7) ^ (g2 >> 8) ^ (g2 >> 9)) & 1u);
        g1 = static_cast<uint16_t>(((g1 << 1) | fb1) & 0x3FFu);
        g2 = static_cast<uint16_t>(((g2 << 1) | fb2) & 0x3FFu);
    }
}

uint32_t GpsTxProcessor::encode_gps_word(uint32_t data24, uint32_t prev_word, bool solve_d29_d30) {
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

int64_t GpsTxProcessor::compute_pseudorange_mm(const SvChannel& sv, int64_t t_rx_ms) const {
    int64_t rho_mm = (sv.rho_mm > 0) ? sv.rho_mm : 21000000000LL;
    const int64_t cos_i = cos_q30(static_cast<uint32_t>(sv.i0_sc));
    const int64_t sin_i = sin_q30(static_cast<uint32_t>(sv.i0_sc));

    constexpr uint64_t kN0Hi = kN0PerMsQ32 >> 32;
    constexpr uint64_t kN0Lo = kN0PerMsQ32 & 0xFFFFFFFFULL;
    constexpr uint64_t kOeHi = kOePerMsQ32 >> 32;
    constexpr uint64_t kOeLo = kOePerMsQ32 & 0xFFFFFFFFULL;

    for (uint8_t iter = 0u; iter < 2u; ++iter) {
        const int64_t dt_ms_q16 = (rho_mm << 16) / kCmmPerMs;
        const int64_t t_tx_ms_q16 = (t_rx_ms << 16) - dt_ms_q16;
        const uint64_t t_int_ms = static_cast<uint64_t>(t_tx_ms_q16 >> 16);
        const uint64_t t_frac_q16 = static_cast<uint64_t>(t_tx_ms_q16 & 0xFFFFLL);

        const uint64_t du = t_int_ms * kN0Hi +
                            ((t_int_ms * kN0Lo) >> 32) +
                            ((t_frac_q16 * (kN0PerMsQ32 >> 16)) >> 32);
        const uint64_t doe = t_int_ms * kOeHi +
                             ((t_int_ms * kOeLo) >> 32) +
                             ((t_frac_q16 * (kOePerMsQ32 >> 16)) >> 32);

        const uint32_t uk = static_cast<uint32_t>(sv.m0_sc) + static_cast<uint32_t>(du);
        const uint32_t omk = static_cast<uint32_t>(sv.omega0_sc) - static_cast<uint32_t>(doe);

        const int64_t cos_u = cos_q30(uk);
        const int64_t sin_u = sin_q30(uk);
        const int64_t cos_om = cos_q30(omk);
        const int64_t sin_om = sin_q30(omk);

        const int64_t xp = (kAMm * cos_u) >> 30;
        const int64_t yp = (kAMm * sin_u) >> 30;
        const int64_t yp_ci = (yp * cos_i) >> 30;

        const int64_t xs = ((xp * cos_om) - (yp_ci * sin_om)) >> 30;
        const int64_t ys = ((xp * sin_om) + (yp_ci * cos_om)) >> 30;
        const int64_t zs = (yp * sin_i) >> 30;

        const uint64_t adx = static_cast<uint64_t>((xs >= user_x_mm_) ? (xs - user_x_mm_) : (user_x_mm_ - xs));
        const uint64_t ady = static_cast<uint64_t>((ys >= user_y_mm_) ? (ys - user_y_mm_) : (user_y_mm_ - ys));
        const uint64_t adz = static_cast<uint64_t>((zs >= user_z_mm_) ? (zs - user_z_mm_) : (user_z_mm_ - zs));

        const uint64_t dx8 = adx >> 3;
        const uint64_t dy8 = ady >> 3;
        const uint64_t dz8 = adz >> 3;
        const uint64_t sum8 = dx8 * dx8 + dy8 * dy8 + dz8 * dz8;
        const uint64_t r8 = isqrt64(sum8);

        const uint64_t rx = adx & 7ULL;
        const uint64_t ry = ady & 7ULL;
        const uint64_t rz = adz & 7ULL;
        const uint64_t rem8 = sum8 - r8 * r8;
        const uint64_t diff_mm2 = (rem8 << 6) +
                                  ((dx8 * rx + dy8 * ry + dz8 * rz) << 4) +
                                  (rx * rx + ry * ry + rz * rz);
        const uint64_t r0 = r8 << 3;
        const int64_t geom_mm = static_cast<int64_t>(r0 + ((r0 > 0ULL) ? ((diff_mm2 + r0) / (r0 << 1)) : 0ULL));

        const int64_t xs_m = xs / 1000LL;
        const int64_t ys_m = ys / 1000LL;
        const int64_t xu_m = user_x_mm_ / 1000LL;
        const int64_t yu_m = user_y_mm_ / 1000LL;
        const int64_t cross_m2 = xs_m * yu_m - ys_m * xu_m;
        const int64_t sagnac_mm = ((cross_m2 / 1024LL) * kSagnacQ50) >> 40;

        rho_mm = geom_mm + sagnac_mm;
    }

    return rho_mm;
}

void GpsTxProcessor::init_simulation() {
    sim_rx_ms_ = 100;
    samples_to_step_ = kOrbitStepSamples;
    next_update_sv_ = 0u;
    status_ticks_ = 0u;

    for (size_t i = 0u; i < num_svs_; ++i) {
        SvChannel& sv = svs_[i];
        sv.rho_mm = 0;
        const int64_t rho0 = compute_pseudorange_mm(sv, sim_rx_ms_);
        sv.rho_mm = rho0;
        sv.last_rx_ms = sim_rx_ms_;
        const int64_t rho1 = compute_pseudorange_mm(sv, sim_rx_ms_ + 100);
        sv.rho_next_mm = rho1;

        const uint64_t delay_chips_q32 = static_cast<uint64_t>((rho0 * kCodeQ16PerMm) >> 16);
        const uint64_t tx_chips_q32 = (static_cast<uint64_t>(sim_rx_ms_) * 1023ULL << 32) - delay_chips_q32;

        const uint64_t total_chips = tx_chips_q32 >> 32;
        const uint32_t frac32 = static_cast<uint32_t>(tx_chips_q32 & 0xFFFFFFFFULL);
        sv.half_chip = (frac32 >= 0x80000000u) ? 1u : 0u;
        sv.slip_acc = static_cast<int64_t>((frac32 << 1));

        sv.total_ms = static_cast<uint32_t>(total_chips / 1023ULL);
        const uint32_t chip_idx = static_cast<uint32_t>(total_chips % 1023ULL);

        sv.sf_idx = 0u;
        sv.how_tow = 1u;
        sv.bit_in_sf = static_cast<uint16_t>(sv.total_ms / 20u);
        sv.ms_in_bit = static_cast<uint8_t>(sv.total_ms % 20u);

        const uint32_t how_raw = (sv.how_tow << 7) | ((static_cast<uint32_t>(sv.sf_idx) + 1u) << 2);
        sv.sf_words[0][1] = encode_gps_word(how_raw, sv.sf_words[0][0], true);

        const uint32_t w_i = sv.bit_in_sf / 30u;
        const uint32_t b_i = 29u - (sv.bit_in_sf % 30u);
        const uint32_t nav_bit = (sv.sf_words[sv.sf_idx][w_i] >> b_i) & 1u;
        sv.nav_mask = (nav_bit != 0u) ? 0xFFFFFFFFu : 0u;

        sv.word_idx = static_cast<uint8_t>(chip_idx >> 5);
        const uint32_t bit_in_word = chip_idx & 31u;
        const uint32_t word_len = (sv.word_idx == 31u) ? 31u : 32u;
        const uint32_t w = sv.ca_code[sv.word_idx] ^ sv.nav_mask;
        sv.bits_left = static_cast<uint8_t>(word_len - bit_in_word);
        sv.chip_word = w >> bit_in_word;

        const int64_t drho = rho1 - rho0;
        const int64_t dcode_chips_q32 = (-drho * kCodeQ16PerMm) >> 16;
        sv.dopp_samp_step = div_204600(dcode_chips_q32 << 1);

        const int64_t dphi_carr = (-drho * kCarrQ16PerMm) >> 16;
        sv.carr_step = div_204600(dphi_carr);
        sv.carr_phi = static_cast<uint32_t>((-rho0 * kCarrQ16PerMm) >> 16);
        sv.doppler_hz = static_cast<int16_t>((static_cast<int64_t>(sv.carr_step) * static_cast<int64_t>(kFs)) >> 32);
    }
}

void GpsTxProcessor::update_one_sv_orbit() {
    sim_rx_ms_ += 20;

    if (next_update_sv_ < num_svs_) {
        SvChannel& sv = svs_[next_update_sv_];
        const int64_t rho0 = compute_pseudorange_mm(sv, sim_rx_ms_);
        sv.rho_mm = rho0;
        const int64_t rho1 = compute_pseudorange_mm(sv, sim_rx_ms_ + 100);
        sv.rho_next_mm = rho1;

        const uint32_t word_len = (sv.word_idx == 31u) ? 31u : 32u;
        const uint32_t cur_chip = static_cast<uint32_t>(sv.word_idx) * 32u + (word_len - sv.bits_left);
        const uint32_t cur_frac = (static_cast<uint32_t>(sv.half_chip) << 31) |
                                  static_cast<uint32_t>((sv.slip_acc >> 1) & 0x7FFFFFFFULL);
        const uint64_t cur_chips_q32 =
            ((static_cast<uint64_t>(sv.total_ms) * 1023ULL + cur_chip) << 32) | cur_frac;

        const uint64_t delay1_q32 = static_cast<uint64_t>((rho1 * kCodeQ16PerMm) >> 16);
        const uint64_t tx1_chips_q32 = (static_cast<uint64_t>(sim_rx_ms_ + 100) * 1023ULL << 32) - delay1_q32;
        const int64_t dchips_q32 = static_cast<int64_t>(tx1_chips_q32 - cur_chips_q32);
        const int64_t nom_chips_q32 = 102300LL << 32;
        sv.dopp_samp_step = div_204600((dchips_q32 - nom_chips_q32) << 1);

        const int64_t drho = rho1 - rho0;
        const int64_t dphi_carr = (-drho * kCarrQ16PerMm) >> 16;
        sv.carr_step = div_204600(dphi_carr);
        sv.doppler_hz = static_cast<int16_t>((static_cast<int64_t>(sv.carr_step) * static_cast<int64_t>(kFs)) >> 32);
    }

    ++next_update_sv_;
    if (next_update_sv_ >= kMaxSvs) {
        next_update_sv_ = 0u;
        ++status_ticks_;
        if (status_ticks_ >= 10u) {
            status_ticks_ = 0u;
            status_msg_.tow_s = static_cast<uint32_t>((sim_rx_ms_ / 1000) % 604800);
            status_msg_.active_svs = num_svs_;
            status_msg_.sf_num = static_cast<uint8_t>(svs_[0].sf_idx + 1u);
            for (size_t i = 0u; i < kMaxSvs; ++i) {
                status_msg_.doppler_hz[i] = (i < num_svs_) ? svs_[i].doppler_hz : 0;
            }
            shared_memory.application_queue.push(status_msg_);
        }
    }
}

void GpsTxProcessor::advance_word_and_nav(SvChannel& sv) {
    ++sv.word_idx;
    if (sv.word_idx >= 32u) {
        sv.word_idx = 0u;
        ++sv.total_ms;
        ++sv.ms_in_bit;
        if (sv.ms_in_bit >= 20u) {
            sv.ms_in_bit = 0u;
            ++sv.bit_in_sf;
            if (sv.bit_in_sf >= 300u) {
                sv.bit_in_sf = 0u;
                ++sv.sf_idx;
                if (sv.sf_idx >= 5u) {
                    sv.sf_idx = 0u;
                }
                ++sv.how_tow;
                if (sv.how_tow >= 100800u) {
                    sv.how_tow = 0u;
                }
                const uint32_t how_raw = (sv.how_tow << 7) | ((static_cast<uint32_t>(sv.sf_idx) + 1u) << 2);
                sv.sf_words[sv.sf_idx][1] = encode_gps_word(how_raw, sv.sf_words[sv.sf_idx][0], true);
            }
            const uint32_t w_i = sv.bit_in_sf / 30u;
            const uint32_t b_i = 29u - (sv.bit_in_sf % 30u);
            const uint32_t nav_bit = (sv.sf_words[sv.sf_idx][w_i] >> b_i) & 1u;
            sv.nav_mask = (nav_bit != 0u) ? 0xFFFFFFFFu : 0u;
        }
    }
    sv.bits_left = (sv.word_idx == 31u) ? 31u : 32u;
    sv.chip_word = sv.ca_code[sv.word_idx] ^ sv.nav_mask;
}

void GpsTxProcessor::advance_one_chip(SvChannel& sv) {
    sv.chip_word >>= 1;
    --sv.bits_left;
    if (sv.bits_left == 0u) {
        advance_word_and_nav(sv);
    }
}

template <uint8_t Mode>
void GpsTxProcessor::mix_sv_block(SvChannel& sv, uint32_t* acc, complex8_t* out_buf, size_t count) {
    sv.slip_acc += static_cast<int64_t>(sv.dopp_samp_step) * static_cast<int64_t>(count);
    if (sv.slip_acc >= 0x100000000LL) {
        sv.slip_acc -= 0x100000000LL;
        if (sv.half_chip == 0u) {
            sv.half_chip = 1u;
        } else {
            sv.half_chip = 0u;
            advance_one_chip(sv);
        }
    } else if (sv.slip_acc < 0) {
        sv.slip_acc += 0x100000000LL;
        if (sv.half_chip == 1u) {
            sv.half_chip = 0u;
        } else {
            sv.half_chip = 1u;
        }
    }

    uint32_t phi = sv.carr_phi;
    const uint32_t step = static_cast<uint32_t>(sv.carr_step);
    const uint32_t* const lut = iq_lut_;
    size_t idx = 0u;

    auto emit_one = [&](uint32_t cx) {
        const uint32_t iq = lut[(phi >> 24) ^ cx];
        phi += step;
        if constexpr (Mode == 0u) {
            acc[idx] = iq;
        } else if constexpr (Mode == 1u) {
            acc[idx] = sadd16(acc[idx], iq);
        } else {
            const uint32_t s = sadd16(acc[idx], iq);
            out_buf[idx] = {static_cast<int8_t>(s & 0xFFu), static_cast<int8_t>((s >> 16) & 0xFFu)};
        }
        ++idx;
    };

    if (sv.half_chip == 1u && idx < count) {
        emit_one((sv.chip_word & 1u) ? 128u : 0u);
        sv.half_chip = 0u;
        advance_one_chip(sv);
    }

    while (idx + 1u < count) {
        uint32_t cw = sv.chip_word;
        uint8_t bl = sv.bits_left;
        const size_t pairs_rem = (count - idx) >> 1;
        const size_t run = (pairs_rem < bl) ? pairs_rem : bl;

        uint32_t* ap = acc + idx;
        if constexpr (Mode == 0u) {
            for (size_t r = 0u; r < run; ++r) {
                const uint32_t c = (cw & 1u) ? 128u : 0u;
                cw >>= 1;
                const uint32_t q0 = lut[(phi >> 24) ^ c];
                phi += step;
                const uint32_t q1 = lut[(phi >> 24) ^ c];
                phi += step;
                ap[0] = q0;
                ap[1] = q1;
                ap += 2;
            }
        } else if constexpr (Mode == 1u) {
            for (size_t r = 0u; r < run; ++r) {
                const uint32_t c = (cw & 1u) ? 128u : 0u;
                cw >>= 1;
                const uint32_t q0 = lut[(phi >> 24) ^ c];
                phi += step;
                const uint32_t q1 = lut[(phi >> 24) ^ c];
                phi += step;
                ap[0] = sadd16(ap[0], q0);
                ap[1] = sadd16(ap[1], q1);
                ap += 2;
            }
        } else {
            uint16_t* op16 = reinterpret_cast<uint16_t*>(out_buf + idx);
            for (size_t r = 0u; r < run; ++r) {
                const uint32_t c = (cw & 1u) ? 128u : 0u;
                cw >>= 1;
                const uint32_t q0 = lut[(phi >> 24) ^ c];
                phi += step;
                const uint32_t q1 = lut[(phi >> 24) ^ c];
                phi += step;
                const uint32_t s0 = sadd16(ap[0], q0);
                const uint32_t s1 = sadd16(ap[1], q1);
                ap += 2;
                op16[0] = static_cast<uint16_t>((s0 & 0xFFu) | ((s0 >> 8) & 0xFF00u));
                op16[1] = static_cast<uint16_t>((s1 & 0xFFu) | ((s1 >> 8) & 0xFF00u));
                op16 += 2;
            }
        }

        idx += run * 2u;
        sv.chip_word = cw;
        sv.bits_left = static_cast<uint8_t>(bl - run);
        if (sv.bits_left == 0u) {
            advance_word_and_nav(sv);
        }
    }

    if (idx < count) {
        emit_one((sv.chip_word & 1u) ? 128u : 0u);
        sv.half_chip = 1u;
    }

    sv.carr_phi = phi;
}

void GpsTxProcessor::execute(const buffer_c8_t& buffer) {
    if (!tx_enabled_ || num_svs_ < 4u) {
        fast_zero_iq(buffer.p, buffer.count);
        return;
    }

    size_t offset = 0u;
    while (offset < buffer.count) {
        if (samples_to_step_ == 0u) {
            update_one_sv_orbit();
            samples_to_step_ = kOrbitStepSamples;
        }
        size_t chunk = buffer.count - offset;
        if (chunk > kBlockSamples) {
            chunk = kBlockSamples;
        }
        if (chunk > samples_to_step_) {
            chunk = samples_to_step_;
        }

        mix_sv_block<0u>(svs_[0], acc_buf_, nullptr, chunk);
        for (size_t s = 1u; s + 1u < num_svs_; ++s) {
            mix_sv_block<1u>(svs_[s], acc_buf_, nullptr, chunk);
        }
        mix_sv_block<2u>(svs_[num_svs_ - 1u], acc_buf_, buffer.p + offset, chunk);

        samples_to_step_ -= static_cast<uint32_t>(chunk);
        offset += chunk;
    }
}

void GpsTxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::GpsTxSvData) {
        const auto& m = *reinterpret_cast<const GpsTxSvDataMessage*>(message);
        if (m.sv_idx < kMaxSvs) {
            const auto& p = *reinterpret_cast<const GpsTxSvPayload*>(shared_memory.bb_data.data);
            SvChannel& sv = svs_[m.sv_idx];
            sv.prn = p.prn;
            sv.m0_sc = p.m0_sc;
            sv.omega0_sc = p.omega0_sc;
            sv.i0_sc = p.i0_sc;
            std::memcpy(sv.sf_words, p.sf_words, sizeof(sv.sf_words));
            generate_ca_code(sv.prn, sv.ca_code);
            sv.configured = true;
        }
    } else if (message->id == Message::ID::GpsTxConfigure) {
        const auto& cfg = *reinterpret_cast<const GpsTxConfigureMessage*>(message);
        user_x_mm_ = cfg.user_x_mm;
        user_y_mm_ = cfg.user_y_mm;
        user_z_mm_ = cfg.user_z_mm;
        num_svs_ = (cfg.num_svs >= 4u && cfg.num_svs <= kMaxSvs) ? cfg.num_svs : 5u;
        const bool was_enabled = tx_enabled_;
        tx_enabled_ = cfg.tx_enable;
        if (!was_enabled && tx_enabled_) {
            init_simulation();
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<GpsTxProcessor>()};
    event_dispatcher.run();
    return 0;
}
