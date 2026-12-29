#include "umts_dsp.hpp"

#include <cstring>

namespace umts {

namespace {

constexpr int8_t kA16[16] = {
    1, 1, 1, 1, 1, 1, -1, -1, 1, -1, 1, -1, 1, -1, -1, 1};

constexpr int8_t kB16[16] = {
    1, 1, 1, 1, 1, 1, -1, -1, -1, 1, -1, 1, -1, 1, 1, -1};

constexpr int8_t kPscOuter[16] = {
    1, 1, 1, -1, -1, 1, -1, -1, 1, 1, 1, -1, 1, -1, 1, 1};

constexpr int8_t kZOuter[16] = {
    1, 1, 1, -1, 1, 1, -1, -1, 1, -1, 1, -1, -1, -1, -1, -1};

constexpr uint8_t kP2[30] = {
    0u, 20u, 10u, 5u, 15u, 25u, 3u, 13u, 23u, 8u,
    18u, 28u, 1u, 11u, 21u, 6u, 16u, 26u, 4u, 14u,
    24u, 19u, 9u, 29u, 12u, 2u, 7u, 22u, 27u, 17u};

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

constexpr uint8_t pack2(uint8_t a, uint8_t b) {
    return static_cast<uint8_t>((((a - 1u) & 0x0Fu) << 4) | ((b - 1u) & 0x0Fu));
}

constexpr uint8_t kSschTable[64][8] = {
    {pack2(1, 1), pack2(2, 8), pack2(9, 10), pack2(15, 8), pack2(10, 16), pack2(2, 7), pack2(15, 7), pack2(16, 1)},
    {pack2(1, 1), pack2(5, 16), pack2(7, 3), pack2(14, 16), pack2(3, 10), pack2(5, 12), pack2(14, 12), pack2(10, 1)},
    {pack2(1, 2), pack2(1, 15), pack2(5, 5), pack2(12, 16), pack2(6, 11), pack2(2, 16), pack2(11, 15), pack2(12, 1)},
    {pack2(1, 2), pack2(3, 1), pack2(8, 6), pack2(5, 2), pack2(5, 8), pack2(4, 4), pack2(6, 3), pack2(7, 1)},
    {pack2(1, 2), pack2(16, 6), pack2(6, 11), pack2(15, 5), pack2(12, 1), pack2(15, 12), pack2(16, 11), pack2(2, 1)},
    {pack2(1, 3), pack2(4, 7), pack2(4, 1), pack2(5, 5), pack2(3, 6), pack2(2, 8), pack2(7, 6), pack2(8, 1)},
    {pack2(1, 4), pack2(11, 3), pack2(4, 10), pack2(9, 2), pack2(11, 2), pack2(10, 12), pack2(12, 9), pack2(3, 1)},
    {pack2(1, 5), pack2(6, 6), pack2(14, 9), pack2(10, 2), pack2(13, 9), pack2(2, 5), pack2(14, 1), pack2(13, 1)},
    {pack2(1, 6), pack2(10, 10), pack2(4, 11), pack2(7, 13), pack2(16, 11), pack2(13, 6), pack2(4, 1), pack2(16, 1)},
    {pack2(1, 6), pack2(13, 2), pack2(14, 2), pack2(6, 5), pack2(5, 13), pack2(10, 9), pack2(1, 14), pack2(10, 1)},
    {pack2(1, 7), pack2(8, 5), pack2(7, 2), pack2(4, 3), pack2(8, 3), pack2(2, 6), pack2(6, 4), pack2(5, 1)},
    {pack2(1, 7), pack2(10, 9), pack2(16, 7), pack2(9, 15), pack2(1, 8), pack2(16, 8), pack2(15, 2), pack2(2, 1)},
    {pack2(1, 8), pack2(12, 9), pack2(9, 4), pack2(13, 16), pack2(5, 1), pack2(13, 5), pack2(12, 4), pack2(8, 1)},
    {pack2(1, 8), pack2(14, 10), pack2(14, 1), pack2(15, 15), pack2(8, 5), pack2(11, 4), pack2(10, 5), pack2(4, 1)},
    {pack2(1, 9), pack2(2, 15), pack2(15, 16), pack2(10, 7), pack2(8, 1), pack2(10, 8), pack2(2, 16), pack2(9, 1)},
    {pack2(1, 9), pack2(15, 6), pack2(16, 2), pack2(13, 14), pack2(10, 11), pack2(7, 4), pack2(5, 12), pack2(3, 1)},
    {pack2(1, 10), pack2(9, 11), pack2(15, 7), pack2(6, 4), pack2(16, 5), pack2(2, 12), pack2(13, 3), pack2(14, 1)},
    {pack2(1, 11), pack2(14, 4), pack2(13, 2), pack2(9, 10), pack2(12, 16), pack2(8, 5), pack2(3, 15), pack2(6, 1)},
    {pack2(1, 12), pack2(12, 13), pack2(14, 7), pack2(2, 8), pack2(14, 2), pack2(1, 13), pack2(11, 8), pack2(11, 1)},
    {pack2(1, 12), pack2(15, 5), pack2(4, 14), pack2(3, 16), pack2(7, 8), pack2(6, 2), pack2(10, 11), pack2(13, 1)},
    {pack2(1, 15), pack2(4, 3), pack2(7, 6), pack2(10, 13), pack2(12, 5), pack2(14, 16), pack2(8, 2), pack2(11, 1)},
    {pack2(1, 16), pack2(3, 12), pack2(11, 9), pack2(13, 5), pack2(8, 2), pack2(14, 7), pack2(4, 10), pack2(15, 1)},
    {pack2(2, 2), pack2(5, 10), pack2(16, 11), pack2(3, 10), pack2(11, 8), pack2(5, 13), pack2(3, 13), pack2(8, 1)},
    {pack2(2, 2), pack2(12, 3), pack2(15, 5), pack2(8, 3), pack2(5, 14), pack2(12, 9), pack2(8, 9), pack2(14, 1)},
    {pack2(2, 3), pack2(6, 16), pack2(12, 16), pack2(3, 13), pack2(13, 6), pack2(7, 9), pack2(2, 12), pack2(7, 1)},
    {pack2(2, 3), pack2(8, 2), pack2(9, 15), pack2(14, 3), pack2(14, 9), pack2(5, 5), pack2(15, 8), pack2(12, 1)},
    {pack2(2, 4), pack2(7, 9), pack2(5, 4), pack2(9, 11), pack2(2, 14), pack2(5, 14), pack2(11, 16), pack2(16, 1)},
    {pack2(2, 4), pack2(13, 12), pack2(12, 7), pack2(15, 10), pack2(5, 2), pack2(15, 5), pack2(13, 7), pack2(4, 1)},
    {pack2(2, 5), pack2(9, 9), pack2(3, 12), pack2(8, 14), pack2(15, 12), pack2(14, 5), pack2(3, 2), pack2(15, 1)},
    {pack2(2, 5), pack2(11, 7), pack2(2, 11), pack2(9, 4), pack2(16, 7), pack2(16, 9), pack2(14, 14), pack2(4, 1)},
    {pack2(2, 6), pack2(2, 13), pack2(3, 3), pack2(12, 9), pack2(7, 16), pack2(6, 9), pack2(16, 13), pack2(12, 1)},
    {pack2(2, 6), pack2(9, 7), pack2(7, 16), pack2(13, 3), pack2(12, 2), pack2(13, 12), pack2(9, 16), pack2(6, 1)},
    {pack2(2, 7), pack2(12, 15), pack2(2, 12), pack2(4, 10), pack2(13, 15), pack2(13, 4), pack2(5, 5), pack2(10, 1)},
    {pack2(2, 7), pack2(14, 16), pack2(5, 9), pack2(2, 9), pack2(16, 11), pack2(11, 5), pack2(7, 4), pack2(14, 1)},
    {pack2(2, 8), pack2(5, 12), pack2(5, 2), pack2(14, 14), pack2(8, 15), pack2(3, 9), pack2(12, 15), pack2(9, 1)},
    {pack2(2, 9), pack2(13, 4), pack2(2, 13), pack2(8, 11), pack2(6, 4), pack2(6, 8), pack2(15, 15), pack2(11, 1)},
    {pack2(2, 10), pack2(3, 2), pack2(13, 16), pack2(8, 10), pack2(8, 13), pack2(11, 11), pack2(16, 3), pack2(5, 1)},
    {pack2(2, 11), pack2(15, 3), pack2(11, 6), pack2(14, 10), pack2(15, 10), pack2(6, 7), pack2(7, 14), pack2(3, 1)},
    {pack2(2, 16), pack2(4, 5), pack2(16, 14), pack2(7, 11), pack2(4, 11), pack2(14, 9), pack2(9, 7), pack2(5, 1)},
    {pack2(3, 3), pack2(4, 6), pack2(11, 12), pack2(13, 6), pack2(12, 14), pack2(4, 5), pack2(13, 5), pack2(14, 1)},
    {pack2(3, 3), pack2(6, 5), pack2(16, 9), pack2(15, 5), pack2(9, 10), pack2(6, 4), pack2(15, 4), pack2(10, 1)},
    {pack2(3, 4), pack2(5, 14), pack2(4, 6), pack2(12, 13), pack2(5, 13), pack2(6, 11), pack2(11, 12), pack2(14, 1)},
    {pack2(3, 4), pack2(9, 16), pack2(10, 4), pack2(16, 15), pack2(3, 5), pack2(10, 5), pack2(15, 6), pack2(6, 1)},
    {pack2(3, 4), pack2(16, 10), pack2(5, 10), pack2(4, 9), pack2(9, 16), pack2(15, 6), pack2(3, 5), pack2(15, 1)},
    {pack2(3, 5), pack2(12, 11), pack2(14, 5), pack2(11, 13), pack2(3, 6), pack2(14, 6), pack2(13, 4), pack2(4, 1)},
    {pack2(3, 6), pack2(4, 10), pack2(6, 5), pack2(9, 15), pack2(4, 15), pack2(5, 16), pack2(16, 9), pack2(10, 1)},
    {pack2(3, 7), pack2(8, 8), pack2(16, 11), pack2(12, 4), pack2(15, 11), pack2(4, 7), pack2(16, 3), pack2(15, 1)},
    {pack2(3, 7), pack2(16, 11), pack2(4, 15), pack2(3, 15), pack2(11, 12), pack2(12, 4), pack2(7, 8), pack2(16, 1)},
    {pack2(3, 8), pack2(7, 15), pack2(4, 8), pack2(15, 12), pack2(3, 16), pack2(4, 16), pack2(12, 11), pack2(11, 1)},
    {pack2(3, 8), pack2(15, 4), pack2(16, 4), pack2(8, 7), pack2(7, 15), pack2(12, 11), pack2(3, 16), pack2(12, 1)},
    {pack2(3, 10), pack2(10, 15), pack2(16, 5), pack2(4, 6), pack2(16, 4), pack2(3, 15), pack2(9, 6), pack2(9, 1)},
    {pack2(3, 13), pack2(11, 5), pack2(4, 12), pack2(4, 11), pack2(6, 6), pack2(5, 3), pack2(14, 13), pack2(12, 1)},
    {pack2(3, 14), pack2(7, 9), pack2(14, 10), pack2(13, 8), pack2(7, 8), pack2(10, 4), pack2(4, 13), pack2(9, 1)},
    {pack2(5, 5), pack2(8, 14), pack2(16, 13), pack2(6, 14), pack2(13, 7), pack2(8, 15), pack2(6, 15), pack2(7, 1)},
    {pack2(5, 6), pack2(11, 7), pack2(10, 8), pack2(5, 8), pack2(7, 12), pack2(12, 10), pack2(6, 9), pack2(11, 1)},
    {pack2(5, 6), pack2(13, 8), pack2(13, 5), pack2(7, 7), pack2(6, 16), pack2(14, 15), pack2(8, 16), pack2(15, 1)},
    {pack2(5, 7), pack2(9, 10), pack2(7, 11), pack2(6, 12), pack2(9, 12), pack2(11, 8), pack2(8, 6), pack2(10, 1)},
    {pack2(5, 9), pack2(6, 8), pack2(10, 9), pack2(8, 12), pack2(5, 11), pack2(10, 11), pack2(12, 7), pack2(7, 1)},
    {pack2(5, 10), pack2(10, 12), pack2(8, 11), pack2(9, 7), pack2(8, 9), pack2(5, 12), pack2(6, 7), pack2(6, 1)},
    {pack2(5, 10), pack2(12, 6), pack2(5, 12), pack2(8, 9), pack2(7, 6), pack2(7, 8), pack2(11, 11), pack2(9, 1)},
    {pack2(5, 13), pack2(15, 15), pack2(14, 8), pack2(6, 7), pack2(16, 8), pack2(7, 13), pack2(14, 5), pack2(16, 1)},
    {pack2(9, 10), pack2(13, 10), pack2(11, 15), pack2(15, 9), pack2(16, 12), pack2(14, 13), pack2(16, 14), pack2(11, 1)},
    {pack2(9, 11), pack2(12, 15), pack2(12, 9), pack2(13, 13), pack2(11, 14), pack2(10, 16), pack2(15, 14), pack2(16, 1)},
    {pack2(9, 12), pack2(10, 15), pack2(13, 14), pack2(9, 14), pack2(15, 11), pack2(11, 13), pack2(12, 16), pack2(10, 1)},
};

inline uint8_t ssch_code_idx(uint8_t scg, uint8_t slot) {
    const uint8_t b = kSschTable[scg][slot >> 1];
    return (slot & 1u) ? (b & 0x0Fu) : (b >> 4);
}

inline uint32_t step_x_once(uint32_t st) {
    const uint32_t nxt = ((st >> 7) ^ st) & 1u;
    return (st >> 1) | (nxt << 17);
}

inline uint32_t step_y_once(uint32_t st) {
    const uint32_t nxt = ((st >> 10) ^ (st >> 7) ^ (st >> 5) ^ st) & 1u;
    return (st >> 1) | (nxt << 17);
}

uint32_t gf2_mat_vec(const uint32_t mat[18], uint32_t v) {
    uint32_t r = 0u;
    for (uint32_t i = 0u; i < 18u; ++i) {
        if ((v >> i) & 1u) {
            r ^= mat[i];
        }
    }
    return r;
}

void gf2_mat_mul(uint32_t out[18], const uint32_t a[18], const uint32_t b[18]) {
    uint32_t tmp[18];
    for (uint32_t i = 0u; i < 18u; ++i) {
        tmp[i] = gf2_mat_vec(a, b[i]);
    }
    std::memcpy(out, tmp, sizeof(tmp));
}

uint32_t lfsr_jump(uint32_t init_st, uint32_t steps, bool is_y) {
    if (steps == 0u) {
        return init_st;
    }
    uint32_t base[18];
    uint32_t res[18];
    for (uint32_t i = 0u; i < 18u; ++i) {
        const uint32_t e = 1u << i;
        base[i] = is_y ? step_y_once(e) : step_x_once(e);
        res[i] = e;
    }
    uint32_t k = steps;
    while (k > 0u) {
        if (k & 1u) {
            gf2_mat_mul(res, res, base);
        }
        k >>= 1;
        if (k > 0u) {
            gf2_mat_mul(base, base, base);
        }
    }
    return gf2_mat_vec(res, init_st);
}

inline int32_t iabs32(int32_t v) {
    return (v < 0) ? -v : v;
}

inline int8_t clamp_s8(int32_t v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return static_cast<int8_t>(v);
}

constexpr uint8_t parity9(uint32_t x) {
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return static_cast<uint8_t>((x ^ (x >> 8)) & 1u);
}

// Precomputed branch-metric LUT index (c0<<1)|c1 for Viterbi states s=0..127.
struct VitCodeTable {
    uint8_t v[128];
};

constexpr VitCodeTable make_vit_code_table() {
    VitCodeTable t{};
    for (uint32_t s = 0u; s < 128u; ++s) {
        const uint32_t p0 = s << 1;
        t.v[s] = static_cast<uint8_t>((parity9(p0 & 0x171u) << 1) | parity9(p0 & 0x1EBu));
    }
    return t;
}

constexpr VitCodeTable kVitCode = make_vit_code_table();

// Packed int16x2 (+1/-1) sign pairs for 2-bit scrambling indices (bit0=chip0, bit1=chip1).
constexpr uint32_t kSignPair[4] = {
    0x00010001u,  // (+1, +1)
    0x0001FFFFu,  // (-1, +1)
    0xFFFF0001u,  // (+1, -1)
    0xFFFFFFFFu,  // (-1, -1)
};

inline __attribute__((always_inline)) uint32_t load_u32_unaligned(const void* p) {
    uint32_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline __attribute__((always_inline)) uint32_t simd_pkhbt16(uint32_t a, uint32_t b) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t r;
    asm("pkhbt %0, %1, %2, lsl #16" : "=r"(r) : "r"(a), "r"(b));
    return r;
#else
    return (a & 0xFFFFu) | ((b & 0xFFFFu) << 16);
#endif
}

inline __attribute__((always_inline)) uint32_t simd_pkhtb16(uint32_t a, uint32_t b) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t r;
    asm("pkhtb %0, %1, %2, asr #16" : "=r"(r) : "r"(a), "r"(b));
    return r;
#else
    return (a & 0xFFFF0000u) | (b >> 16);
#endif
}

inline __attribute__((always_inline)) uint32_t simd_sxtb16_0(uint32_t w) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t r;
    asm("sxtb16 %0, %1" : "=r"(r) : "r"(w));
    return r;
#else
    const uint16_t lo = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(w & 0xFFu)));
    const uint16_t hi = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>((w >> 16) & 0xFFu)));
    return static_cast<uint32_t>(lo) | (static_cast<uint32_t>(hi) << 16);
#endif
}

inline __attribute__((always_inline)) uint32_t simd_sxtb16_8(uint32_t w) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t r;
    asm("sxtb16 %0, %1, ror #8" : "=r"(r) : "r"(w));
    return r;
#else
    const uint16_t lo = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>((w >> 8) & 0xFFu)));
    const uint16_t hi = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>((w >> 24) & 0xFFu)));
    return static_cast<uint32_t>(lo) | (static_cast<uint32_t>(hi) << 16);
#endif
}

inline __attribute__((always_inline)) int32_t simd_smlad(uint32_t a, uint32_t b, int32_t acc) {
#if defined(__ARM_FEATURE_SIMD32)
    int32_t r;
    asm("smlad %0, %1, %2, %3" : "=r"(r) : "r"(a), "r"(b), "r"(acc));
    return r;
#else
    const int32_t a0 = static_cast<int16_t>(a & 0xFFFFu);
    const int32_t a1 = static_cast<int16_t>(a >> 16);
    const int32_t b0 = static_cast<int16_t>(b & 0xFFFFu);
    const int32_t b1 = static_cast<int16_t>(b >> 16);
    return acc + a0 * b0 + a1 * b1;
#endif
}

inline __attribute__((always_inline)) uint32_t simd_sadd16(uint32_t a, uint32_t b) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t r;
    asm("sadd16 %0, %1, %2" : "=r"(r) : "r"(a), "r"(b) : "cc");
    return r;
#else
    const uint16_t lo = static_cast<uint16_t>(static_cast<int16_t>(a & 0xFFFFu) + static_cast<int16_t>(b & 0xFFFFu));
    const uint16_t hi = static_cast<uint16_t>(static_cast<int16_t>(a >> 16) + static_cast<int16_t>(b >> 16));
    return static_cast<uint32_t>(lo) | (static_cast<uint32_t>(hi) << 16);
#endif
}

inline __attribute__((always_inline)) uint32_t simd_ssub16(uint32_t a, uint32_t b) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t r;
    asm("ssub16 %0, %1, %2" : "=r"(r) : "r"(a), "r"(b) : "cc");
    return r;
#else
    const uint16_t lo = static_cast<uint16_t>(static_cast<int16_t>(a & 0xFFFFu) - static_cast<int16_t>(b & 0xFFFFu));
    const uint16_t hi = static_cast<uint16_t>(static_cast<int16_t>(a >> 16) - static_cast<int16_t>(b >> 16));
    return static_cast<uint32_t>(lo) | (static_cast<uint32_t>(hi) << 16);
#endif
}

inline __attribute__((always_inline)) void simd_max16_ge(uint32_t m0, uint32_t m1, uint32_t& best, uint32_t& ge) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t diff;
    asm("ssub16 %2, %3, %4\n\t"
        "sel    %0, %3, %4\n\t"
        "mrs    %1, apsr"
        : "=&r"(best), "=&r"(ge), "=&r"(diff)
        : "r"(m0), "r"(m1)
        : "cc");
#else
    const int16_t a0 = static_cast<int16_t>(m0 & 0xFFFFu);
    const int16_t a1 = static_cast<int16_t>(m0 >> 16);
    const int16_t b0 = static_cast<int16_t>(m1 & 0xFFFFu);
    const int16_t b1 = static_cast<int16_t>(m1 >> 16);
    const uint16_t r0 = static_cast<uint16_t>((a0 >= b0) ? a0 : b0);
    const uint16_t r1 = static_cast<uint16_t>((a1 >= b1) ? a1 : b1);
    best = static_cast<uint32_t>(r0) | (static_cast<uint32_t>(r1) << 16);
    ge = ((a0 >= b0) ? (3u << 16) : 0u) | ((a1 >= b1) ? (3u << 18) : 0u);
#endif
}

inline __attribute__((always_inline)) uint32_t simd_max16(uint32_t a, uint32_t b) {
#if defined(__ARM_FEATURE_SIMD32)
    uint32_t best;
    uint32_t diff;
    asm("ssub16 %1, %2, %3\n\t"
        "sel    %0, %2, %3"
        : "=&r"(best), "=&r"(diff)
        : "r"(a), "r"(b)
        : "cc");
    return best;
#else
    const int16_t a0 = static_cast<int16_t>(a & 0xFFFFu);
    const int16_t a1 = static_cast<int16_t>(a >> 16);
    const int16_t b0 = static_cast<int16_t>(b & 0xFFFFu);
    const int16_t b1 = static_cast<int16_t>(b >> 16);
    const uint16_t r0 = static_cast<uint16_t>((a0 >= b0) ? a0 : b0);
    const uint16_t r1 = static_cast<uint16_t>((a1 >= b1) ? a1 : b1);
    return static_cast<uint32_t>(r0) | (static_cast<uint32_t>(r1) << 16);
#endif
}

// Despread 16 chips at stride 2 samples (sp[0], sp[2], ..., sp[30]) using packed
// scrambling word `code` (bits 0..15 = bi, bits 16..31 = bq). Bit-identical to
// per-chip ((real<<4)-dc_q4) despreading.
inline __attribute__((always_inline)) void despread16_simd(const complex8_t* sp,
                                                           uint32_t code,
                                                           int16_t dc_i_q4,
                                                           int16_t dc_q_q4,
                                                           int32_t& ti,
                                                           int32_t& tq) {
    uint32_t bi = code & 0xFFFFu;
    uint32_t bq = code >> 16;
    const int32_t si_sum = 16 - 2 * __builtin_popcount(bi);
    const int32_t sq_sum = 16 - 2 * __builtin_popcount(bq);

    int32_t raw_i = 0;
    int32_t raw_q = 0;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(sp);
    for (uint32_t pair = 0u; pair < 8u; ++pair) {
        const uint32_t w0 = load_u32_unaligned(p);
        const uint32_t w1 = load_u32_unaligned(p + 4u);
        p += 8u;
        const uint32_t lo = simd_pkhbt16(w0, w1);
        const uint32_t xi = simd_sxtb16_0(lo);
        const uint32_t xq = simd_sxtb16_8(lo);
        const uint32_t si = kSignPair[bi & 3u];
        const uint32_t sq = kSignPair[bq & 3u];
        const uint32_t neg_sq = kSignPair[(bq & 3u) ^ 3u];
        raw_i = simd_smlad(xi, si, raw_i);
        raw_i = simd_smlad(xq, sq, raw_i);
        raw_q = simd_smlad(xq, si, raw_q);
        raw_q = simd_smlad(xi, neg_sq, raw_q);
        bi >>= 2;
        bq >>= 2;
    }

    ti = (raw_i << 4) - dc_i_q4 * si_sum - dc_q_q4 * sq_sum;
    tq = (raw_q << 4) - dc_q_q4 * si_sum + dc_i_q4 * sq_sum;
}

uint16_t crc16_ccitt_bits(const uint8_t* bits, size_t count) {
    uint16_t crc = 0u;
    for (size_t i = 0u; i < count; ++i) {
        const uint16_t top = static_cast<uint16_t>(((crc >> 15) ^ (bits[i] & 1u)) & 1u);
        crc = static_cast<uint16_t>((crc << 1) ^ (top ? 0x1021u : 0u));
    }
    return crc;
}

uint16_t bitrev16(uint16_t v) {
    uint16_t r = 0u;
    for (uint32_t i = 0u; i < 16u; ++i) {
        r = static_cast<uint16_t>((r << 1) | (v & 1u));
        v >>= 1;
    }
    return r;
}

struct BitStream {
    const uint8_t* bits{nullptr};
    const uint8_t* bytes{nullptr};
    uint16_t len{0u};
    uint16_t pos{0u};

    uint32_t get(uint8_t n) {
        uint32_t v = 0u;
        for (uint8_t i = 0u; i < n; ++i) {
            uint8_t b = 0u;
            if (pos < len) {
                if (bits != nullptr) {
                    b = bits[pos] & 1u;
                } else if (bytes != nullptr) {
                    b = static_cast<uint8_t>((bytes[pos >> 3] >> (7u - (pos & 7u))) & 1u);
                }
            }
            v = (v << 1) | b;
            ++pos;
        }
        return v;
    }
};

void append_bits_to_reasm(SibReasm& dst, const uint8_t* src_bits, uint16_t src_pos, uint16_t count) {
    for (uint16_t i = 0u; i < count; ++i) {
        if (dst.bit_len >= 512u) {
            break;
        }
        const uint16_t bp = dst.bit_len;
        const uint8_t bit = src_bits[src_pos + i] & 1u;
        if ((bp & 7u) == 0u) {
            dst.data[bp >> 3] = 0u;
        }
        if (bit != 0u) {
            dst.data[bp >> 3] |= static_cast<uint8_t>(1u << (7u - (bp & 7u)));
        }
        ++dst.bit_len;
    }
}

bool parse_mib_bytes(const uint8_t* bytes, uint16_t bit_len, CellInfo& info) {
    if (bit_len < 27u) {
        return false;
    }
    BitStream bs{nullptr, bytes, bit_len, 0u};
    (void)bs.get(1u);
    const uint8_t vtag = static_cast<uint8_t>(bs.get(3u) + 1u);
    const uint8_t ptype = static_cast<uint8_t>(bs.get(2u));
    if (ptype != 0u && ptype != 2u) {
        return false;
    }
    const uint8_t d0 = static_cast<uint8_t>(bs.get(4u));
    const uint8_t d1 = static_cast<uint8_t>(bs.get(4u));
    const uint8_t d2 = static_cast<uint8_t>(bs.get(4u));
    if (d0 > 9u || d1 > 9u || d2 > 9u) {
        return false;
    }
    const uint8_t mnc3 = static_cast<uint8_t>(bs.get(1u));
    const uint8_t m0 = static_cast<uint8_t>(bs.get(4u));
    const uint8_t m1 = static_cast<uint8_t>(bs.get(4u));
    if (m0 > 9u || m1 > 9u) {
        return false;
    }
    uint16_t mnc = static_cast<uint16_t>(m0 * 10u + m1);
    if (mnc3 != 0u) {
        const uint8_t m2 = static_cast<uint8_t>(bs.get(4u));
        if (m2 > 9u) {
            return false;
        }
        mnc = static_cast<uint16_t>(mnc * 10u + m2);
        info.flags |= kFlagMnc3Digits;
    } else {
        info.flags &= static_cast<uint8_t>(~kFlagMnc3Digits);
    }
    info.mcc = static_cast<uint16_t>(d0 * 100u + d1 * 10u + d2);
    info.mnc = mnc;
    info.mib_vtag = vtag;
    info.flags |= kFlagValidMib;
    return true;
}

bool parse_sib1_bytes(const uint8_t* bytes, uint16_t bit_len, CellInfo& info) {
    if (bit_len < 24u) {
        return false;
    }
    BitStream bs{nullptr, bytes, bit_len, 0u};
    (void)bs.get(3u);
    const uint8_t common_len = static_cast<uint8_t>(bs.get(3u) + 1u);
    if (static_cast<uint16_t>(bs.pos + common_len * 8u) > bit_len || common_len < 2u) {
        return false;
    }
    const uint8_t lac_hi = static_cast<uint8_t>(bs.get(8u));
    const uint8_t lac_lo = static_cast<uint8_t>(bs.get(8u));
    for (uint8_t i = 2u; i < common_len; ++i) {
        (void)bs.get(8u);
    }
    info.lac = static_cast<uint16_t>((static_cast<uint16_t>(lac_hi) << 8) | lac_lo);
    info.flags |= kFlagValidSib1;

    if (static_cast<uint16_t>(bs.pos + 2u) <= bit_len) {
        const uint8_t dom_cnt = static_cast<uint8_t>(bs.get(2u) + 1u);
        for (uint8_t d = 0u; d < dom_cnt; ++d) {
            if (static_cast<uint16_t>(bs.pos + 2u) > bit_len) {
                break;
            }
            const uint8_t dom_id = static_cast<uint8_t>(bs.get(1u));
            const uint8_t cn_type = static_cast<uint8_t>(bs.get(1u));
            if (cn_type == 0u) {
                if (static_cast<uint16_t>(bs.pos + 3u) > bit_len) {
                    break;
                }
                const uint8_t nas_len = static_cast<uint8_t>(bs.get(3u) + 1u);
                if (static_cast<uint16_t>(bs.pos + nas_len * 8u) > bit_len) {
                    break;
                }
                const uint8_t b0 = static_cast<uint8_t>(bs.get(8u));
                for (uint8_t j = 1u; j < nas_len; ++j) {
                    (void)bs.get(8u);
                }
                if (dom_id == 1u) {
                    info.rac = b0;
                    info.flags |= kFlagValidRac;
                }
            } else {
                break;
            }
            if (static_cast<uint16_t>(bs.pos + 2u) > bit_len) {
                break;
            }
            (void)bs.get(2u);
        }
    }
    return true;
}

bool parse_sib3_bytes(const uint8_t* bytes, uint16_t bit_len, CellInfo& info) {
    if (bit_len < 30u) {
        return false;
    }
    BitStream bs{nullptr, bytes, bit_len, 0u};
    (void)bs.get(1u);
    const uint8_t sib4 = static_cast<uint8_t>(bs.get(1u));
    const uint32_t cid28 = bs.get(28u);
    info.cell_id = cid28;
    if (sib4 != 0u) {
        info.flags |= kFlagSib4Present;
    } else {
        info.flags &= static_cast<uint8_t>(~kFlagSib4Present);
    }
    info.flags |= kFlagValidSib3;
    return true;
}

int8_t sib_slot_for_type(uint8_t sib_type) {
    if (sib_type == 0u) return 0;
    if (sib_type == 1u) return 1;
    if (sib_type == 3u) return 2;
    return -1;
}

bool dispatch_complete_sib(uint8_t sib_type, const uint8_t* bytes, uint16_t bit_len, CellInfo& info) {
    if (sib_type == 0u) return parse_mib_bytes(bytes, bit_len, info);
    if (sib_type == 1u) return parse_sib1_bytes(bytes, bit_len, info);
    if (sib_type == 3u) return parse_sib3_bytes(bytes, bit_len, info);
    return false;
}

bool handle_first_seg(RrcState& rrc, uint8_t sib_type, uint8_t seg_count, const uint8_t* bits, uint16_t pos, uint16_t len) {
    const int8_t slot = sib_slot_for_type(sib_type);
    if (slot < 0) return false;
    SibReasm& sr = rrc.sib[slot];
    sr.bit_len = 0u;
    sr.seg_count = seg_count;
    sr.next_idx = 1u;
    sr.active = true;
    append_bits_to_reasm(sr, bits, pos, len);
    return false;
}

bool handle_subseq_seg(RrcState& rrc, uint8_t sib_type, uint8_t seg_idx, const uint8_t* bits, uint16_t pos, uint16_t len) {
    const int8_t slot = sib_slot_for_type(sib_type);
    if (slot < 0) return false;
    SibReasm& sr = rrc.sib[slot];
    if (!sr.active || seg_idx != sr.next_idx) {
        sr.active = false;
        return false;
    }
    append_bits_to_reasm(sr, bits, pos, len);
    ++sr.next_idx;
    return false;
}

bool handle_last_seg(RrcState& rrc, uint8_t sib_type, uint8_t seg_idx, const uint8_t* bits, uint16_t pos, uint16_t len, CellInfo& info) {
    const int8_t slot = sib_slot_for_type(sib_type);
    if (slot < 0) return false;
    SibReasm& sr = rrc.sib[slot];
    if (!sr.active || seg_idx != sr.next_idx || static_cast<uint8_t>(seg_idx + 1u) != sr.seg_count) {
        sr.active = false;
        return false;
    }
    append_bits_to_reasm(sr, bits, pos, len);
    sr.active = false;
    return dispatch_complete_sib(sib_type, sr.data, sr.bit_len, info);
}

bool handle_complete_sib(uint8_t sib_type, const uint8_t* bits, uint16_t pos, uint16_t len, CellInfo& info) {
    const int8_t slot = sib_slot_for_type(sib_type);
    if (slot < 0) return false;
    SibReasm tmp{};
    append_bits_to_reasm(tmp, bits, pos, len);
    return dispatch_complete_sib(sib_type, tmp.data, tmp.bit_len, info);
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

int16_t log10_approx_x10(uint32_t val) {
    if (val == 0u) {
        return 0;
    }
    uint32_t msb = 31u - static_cast<uint32_t>(__builtin_clz(val));
    uint32_t norm = (msb >= 8u) ? (val >> (msb - 8u)) : (val << (8u - msb));
    uint32_t frac = norm & 0xFFu;
    int32_t log2_q8 = static_cast<int32_t>((msb << 8) + frac + ((frac * (256u - frac)) >> 10));
    return static_cast<int16_t>((log2_q8 * 77) >> 8);
}

int8_t rssi_dbm_from_power(uint32_t mean_pwr) {
    if (mean_pwr == 0u) {
        return -120;
    }
    int32_t db_x10 = log10_approx_x10(mean_pwr);
    int32_t dbm = (db_x10 / 10) - 115;
    if (dbm < -120) dbm = -120;
    if (dbm > -20) dbm = -20;
    return static_cast<int8_t>(dbm);
}

void GoldGen::init(uint16_t psc, uint32_t chip_offset) {
    const uint32_t n = static_cast<uint32_t>(psc & 0x1FFu) * 16u;
    const uint32_t x_steps = n + chip_offset;
    xi = lfsr_jump(1u, x_steps, false);
    xq = lfsr_jump(0x01008u, x_steps, false);
    yi = lfsr_jump(0x3FFFFu, chip_offset, true);
    yq = lfsr_jump(0x2FAA8u, chip_offset, true);
}

void GoldGen::step_chip(uint8_t& bi, uint8_t& bq) {
    bi = static_cast<uint8_t>((xi ^ yi) & 1u);
    bq = static_cast<uint8_t>((xq ^ yq) & 1u);
    xi = step_x_once(xi);
    xq = step_x_once(xq);
    yi = step_y_once(yi);
    yq = step_y_once(yq);
}

void init_frame_code(uint16_t psc, uint32_t* code_2400) {
    GoldGen gold{};
    gold.init(psc, 0u);
    uint32_t xi = gold.xi;
    uint32_t xq = gold.xq;
    uint32_t yi = gold.yi;
    uint32_t yq = gold.yq;
    for (uint32_t w = 0u; w < kSlotsPerFrame * 160u; ++w) {
        uint32_t bi_mask = 0u;
        uint32_t bq_mask = 0u;
        for (uint32_t c = 0u; c < 16u; ++c) {
            bi_mask |= ((xi ^ yi) & 1u) << c;
            bq_mask |= ((xq ^ yq) & 1u) << c;
            xi = step_x_once(xi);
            xq = step_x_once(xq);
            yi = step_y_once(yi);
            yq = step_y_once(yq);
        }
        code_2400[w] = bi_mask | (bq_mask << 16);
    }
}

void RrcState::reset() {
    for (uint8_t i = 0u; i < 3u; ++i) {
        sib[i].bit_len = 0u;
        sib[i].seg_count = 0u;
        sib[i].next_idx = 0u;
        sib[i].active = false;
    }
    last_sfn_prime = 0xFFFFu;
    sfn_streak = 0u;
    parity_locked = false;
}

void psch_clear_acc(uint32_t* acc) {
    std::memset(acc, 0, kSamplesPerSlot * sizeof(uint32_t));
}

void psch_accumulate_2slots(const complex8_t* samples,
                            size_t num_samples,
                            int16_t dc_i_q4,
                            int16_t dc_q_q4,
                            uint32_t* acc,
                            int16_t* inner_i,
                            int16_t* inner_q) {
    if (num_samples < kSamplesPerSlot + kHeaderSamples) {
        return;
    }
    const size_t n_slots = (num_samples - kHeaderSamples) / kSamplesPerSlot;
    if (n_slots == 0u) {
        return;
    }

    const int32_t dc_i_bias = static_cast<int32_t>(dc_i_q4) << 2;
    const int32_t dc_q_bias = static_cast<int32_t>(dc_q_q4) << 2;

    for (size_t sl = 0u; sl < n_slots; ++sl) {
        const complex8_t* base = samples + sl * kSamplesPerSlot;
        for (uint32_t phase = 0u; phase < 2u; ++phase) {
            constexpr uint32_t kInnerLen = kChipsPerSlot + kHeaderChips;
            for (uint32_t c = 0u; c < kInnerLen; ++c) {
                const complex8_t* p = base + phase + (c << 1);
                const int32_t raw_i =
                    static_cast<int32_t>(p[0].real()) + p[2].real() + p[4].real() + p[6].real() +
                    p[8].real() + p[10].real() - p[12].real() - p[14].real() +
                    p[16].real() - p[18].real() + p[20].real() - p[22].real() +
                    p[24].real() - p[26].real() - p[28].real() + p[30].real();
                const int32_t raw_q =
                    static_cast<int32_t>(p[0].imag()) + p[2].imag() + p[4].imag() + p[6].imag() +
                    p[8].imag() + p[10].imag() - p[12].imag() - p[14].imag() +
                    p[16].imag() - p[18].imag() + p[20].imag() - p[22].imag() +
                    p[24].imag() - p[26].imag() - p[28].imag() + p[30].imag();
                inner_i[c] = static_cast<int16_t>(((raw_i << 4) - dc_i_bias) >> 5);
                inner_q[c] = static_cast<int16_t>(((raw_q << 4) - dc_q_bias) >> 5);
            }

            for (uint32_t c = 0u; c < kChipsPerSlot; ++c) {
                int32_t h0i = 0;
                int32_t h0q = 0;
                int32_t h1i = 0;
                int32_t h1q = 0;
                for (uint32_t k = 0u; k < 8u; ++k) {
                    const uint32_t idx0 = c + (k << 4);
                    const uint32_t idx1 = c + ((k + 8u) << 4);
                    if (kPscOuter[k] > 0) {
                        h0i += inner_i[idx0];
                        h0q += inner_q[idx0];
                    } else {
                        h0i -= inner_i[idx0];
                        h0q -= inner_q[idx0];
                    }
                    if (kPscOuter[k + 8u] > 0) {
                        h1i += inner_i[idx1];
                        h1q += inner_q[idx1];
                    } else {
                        h1i -= inner_i[idx1];
                        h1q -= inner_q[idx1];
                    }
                }
                const int32_t h0is = h0i >> 3;
                const int32_t h0qs = h0q >> 3;
                const int32_t h1is = h1i >> 3;
                const int32_t h1qs = h1q >> 3;
                const int32_t p0 = h0is * h0is + h0qs * h0qs;
                const int32_t p1 = h1is * h1is + h1qs * h1qs;
                const int32_t re = h0is * h1is + h0qs * h1qs;
                const int32_t im = h0qs * h1is - h0is * h1qs;
                const int32_t cross = (iabs32(re) > iabs32(im)) ? iabs32(re) : iabs32(im);
                const uint32_t metric = static_cast<uint32_t>(p0 + p1 + (cross << 1));
                acc[(c << 1) + phase] += metric >> 4;
            }
        }
    }
}

PschResult psch_find_peak(const complex8_t* samples,
                          size_t num_samples,
                          int16_t dc_i_q4,
                          int16_t dc_q_q4,
                          const uint32_t* acc,
                          uint8_t num_slots_acc) {
    PschResult res{};
    uint32_t best = 0u;
    uint16_t best_lag = 0u;
    uint32_t sum = 0u;
    for (uint16_t i = 0u; i < kSamplesPerSlot; ++i) {
        const uint32_t v = acc[i];
        sum += v >> 6;
        if (v > best) {
            best = v;
            best_lag = i;
        }
    }
    const uint32_t mean = (sum / (kSamplesPerSlot >> 6)) + 1u;
    const uint32_t papr_x16 = (best << 4) / mean;
    res.lag = best_lag;
    res.quality = static_cast<uint16_t>((papr_x16 > 65535u) ? 65535u : papr_x16);

    const uint32_t min_papr = (num_slots_acc >= 6u) ? 56u : 72u;
    if (papr_x16 < min_papr) {
        return res;
    }

    int32_t cross_re = 0;
    int32_t cross_im = 0;
    const size_t n_slots = (num_samples >= best_lag + kHeaderSamples)
                               ? ((num_samples - best_lag - kHeaderSamples) / kSamplesPerSlot + 1u)
                               : 0u;
    for (size_t sl = 0u; sl < n_slots; ++sl) {
        const complex8_t* p = samples + best_lag + sl * kSamplesPerSlot;
        int32_t h0i = 0;
        int32_t h0q = 0;
        int32_t h1i = 0;
        int32_t h1q = 0;
        for (uint32_t k = 0u; k < 16u; ++k) {
            int32_t bi = 0;
            int32_t bq = 0;
            for (uint32_t m = 0u; m < 16u; ++m) {
                const uint32_t idx = ((k << 4) + m) << 1;
                const int32_t ri = (static_cast<int32_t>(p[idx].real()) << 4) - dc_i_q4;
                const int32_t rq = (static_cast<int32_t>(p[idx].imag()) << 4) - dc_q_q4;
                if (kA16[m] > 0) {
                    bi += ri;
                    bq += rq;
                } else {
                    bi -= ri;
                    bq -= rq;
                }
            }
            bi >>= 5;
            bq >>= 5;
            if (k < 8u) {
                if (kPscOuter[k] > 0) {
                    h0i += bi;
                    h0q += bq;
                } else {
                    h0i -= bi;
                    h0q -= bq;
                }
            } else {
                if (kPscOuter[k] > 0) {
                    h1i += bi;
                    h1q += bq;
                } else {
                    h1i -= bi;
                    h1q -= bq;
                }
            }
        }
        h0i >>= 3;
        h0q >>= 3;
        h1i >>= 3;
        h1q >>= 3;
        cross_re += h0i * h1i + h0q * h1q;
        cross_im += h0i * h1q - h0q * h1i;
    }

    const int32_t ang16 = fast_atan2_deg16(cross_im, cross_re);
    int32_t cfo = (ang16 * 15000) >> 15;
    if (cfo > 18000) cfo = 18000;
    if (cfo < -18000) cfo = -18000;
    res.coarse_cfo_hz = static_cast<int16_t>(cfo);
    res.found = true;
    return res;
}

SschResult detect_ssch(const complex8_t* headers_15x512,
                       int16_t dc_i_q4,
                       int16_t dc_q_q4,
                       int16_t cfo_hz,
                       WorkScratch& scratch) {
    SschResult res{};
    auto& scores = scratch.ssch.scores;
    auto& signed_scores = scratch.ssch.signed_scores;

    int32_t cfo_re = 0;
    int32_t cfo_im = 0;
    for (uint8_t sl = 0u; sl < kSlotsPerFrame; ++sl) {
        const complex8_t* p = headers_15x512 + static_cast<size_t>(sl) * kHeaderSamples;
        int32_t h0i = 0;
        int32_t h0q = 0;
        int32_t h1i = 0;
        int32_t h1q = 0;
        for (uint8_t k = 0u; k < 16u; ++k) {
            int32_t bi = 0;
            int32_t bq = 0;
            for (uint8_t m = 0u; m < 16u; ++m) {
                const uint32_t idx = ((static_cast<uint32_t>(k) << 4) + m) << 1;
                const int32_t ri = (static_cast<int32_t>(p[idx].real()) << 4) - dc_i_q4;
                const int32_t rq = (static_cast<int32_t>(p[idx].imag()) << 4) - dc_q_q4;
                if (kA16[m] > 0) {
                    bi += ri;
                    bq += rq;
                } else {
                    bi -= ri;
                    bq -= rq;
                }
            }
            bi >>= 5;
            bq >>= 5;
            if (k < 8u) {
                if (kPscOuter[k] > 0) {
                    h0i += bi;
                    h0q += bq;
                } else {
                    h0i -= bi;
                    h0q -= bq;
                }
            } else {
                if (kPscOuter[k] > 0) {
                    h1i += bi;
                    h1q += bq;
                } else {
                    h1i -= bi;
                    h1q -= bq;
                }
            }
        }
        h0i >>= 3;
        h0q >>= 3;
        h1i >>= 3;
        h1q >>= 3;
        cfo_re += h0i * h1i + h0q * h1q;
        cfo_im += h0i * h1q - h0q * h1i;
    }

    int32_t refined_cfo = (fast_atan2_deg16(cfo_im, cfo_re) * 15000) >> 15;
    if (refined_cfo > 18000) refined_cfo = 18000;
    if (refined_cfo < -18000) refined_cfo = -18000;
    if (cfo_re == 0 && cfo_im == 0) {
        refined_cfo = cfo_hz;
    }
    res.refined_cfo_hz = static_cast<int16_t>(refined_cfo);

    const int32_t dphase_per_16 = (refined_cfo * 273) / 1000;

    for (uint8_t sl = 0u; sl < kSlotsPerFrame; ++sl) {
        const complex8_t* p = headers_15x512 + static_cast<size_t>(sl) * kHeaderSamples;
        int32_t psc_i = 0;
        int32_t psc_q = 0;
        int32_t blk_i[16];
        int32_t blk_q[16];

        uint16_t phase = 0u;
        for (uint8_t k = 0u; k < 16u; ++k) {
            int32_t ai = 0;
            int32_t aq = 0;
            int32_t bi = 0;
            int32_t bq = 0;
            for (uint8_t m = 0u; m < 16u; ++m) {
                const uint32_t idx = ((static_cast<uint32_t>(k) << 4) + m) << 1;
                const int32_t ri = (static_cast<int32_t>(p[idx].real()) << 4) - dc_i_q4;
                const int32_t rq = (static_cast<int32_t>(p[idx].imag()) << 4) - dc_q_q4;
                if (kA16[m] > 0) {
                    ai += ri;
                    aq += rq;
                } else {
                    ai -= ri;
                    aq -= rq;
                }
                if (kB16[m] > 0) {
                    bi += ri;
                    bq += rq;
                } else {
                    bi -= ri;
                    bq -= rq;
                }
            }
            const int32_t cs = cos_q14(phase);
            const int32_t sn = sin_q14(phase);
            phase = static_cast<uint16_t>(phase + dphase_per_16);

            const int32_t air = (ai * cs + aq * sn) >> 18;
            const int32_t aqr = (aq * cs - ai * sn) >> 18;
            const int32_t bir = (bi * cs + bq * sn) >> 18;
            const int32_t bqr = (bq * cs - bi * sn) >> 18;

            if (kPscOuter[k] > 0) {
                psc_i += air;
                psc_q += aqr;
            } else {
                psc_i -= air;
                psc_q -= aqr;
            }
            if (kZOuter[k] > 0) {
                blk_i[k] = bir;
                blk_q[k] = bqr;
            } else {
                blk_i[k] = -bir;
                blk_q[k] = -bqr;
            }
        }

        for (uint8_t step = 1u; step < 16u; step <<= 1) {
            for (uint8_t i = 0u; i < 16u; i = static_cast<uint8_t>(i + (step << 1))) {
                for (uint8_t j = 0u; j < step; ++j) {
                    const int32_t ui = blk_i[i + j];
                    const int32_t uq = blk_q[i + j];
                    const int32_t vi = blk_i[i + j + step];
                    const int32_t vq = blk_q[i + j + step];
                    blk_i[i + j] = ui + vi;
                    blk_q[i + j] = uq + vq;
                    blk_i[i + j + step] = ui - vi;
                    blk_q[i + j + step] = uq - vq;
                }
            }
        }

        const int32_t psc_mag = iabs32(psc_i) + iabs32(psc_q) + 1;
        for (uint8_t c = 0u; c < 16u; ++c) {
            const int32_t proj = (blk_i[c] * psc_i + blk_q[c] * psc_q) / psc_mag;
            const int32_t clamped = (proj > 30000) ? 30000 : ((proj < -30000) ? -30000 : proj);
            signed_scores[sl][c] = static_cast<int16_t>(clamped);
            scores[sl][c] = static_cast<int16_t>(iabs32(clamped));
        }
    }

    int32_t best_sum = 0;
    int32_t second_sum = 0;
    int32_t best_signed = 0;
    uint8_t best_scg = 0u;
    uint8_t best_off = 0u;

    for (uint8_t scg = 0u; scg < 64u; ++scg) {
        for (uint8_t off = 0u; off < kSlotsPerFrame; ++off) {
            int32_t s_abs = 0;
            int32_t s_sgn = 0;
            for (uint8_t s = 0u; s < kSlotsPerFrame; ++s) {
                const uint8_t sl = static_cast<uint8_t>((off + s) % kSlotsPerFrame);
                const uint8_t code = ssch_code_idx(scg, s);
                s_abs += scores[sl][code];
                s_sgn += signed_scores[sl][code];
            }
            if (s_abs > best_sum) {
                second_sum = best_sum;
                best_sum = s_abs;
                best_signed = s_sgn;
                best_scg = scg;
                best_off = off;
            } else if (s_abs > second_sum) {
                second_sum = s_abs;
            }
        }
    }

    if (second_sum <= 0) {
        second_sum = 1;
    }
    const int32_t ratio_x16 = (best_sum << 4) / second_sum;
    res.scg = best_scg;
    res.slot0_offset = best_off;
    res.sttd = (best_signed < 0);
    res.quality = static_cast<uint16_t>((ratio_x16 > 65535) ? 65535 : ratio_x16);
    res.found = (ratio_x16 >= 20);
    return res;
}

CpichResult detect_cpich_psc(const complex8_t* two_slots,
                             size_t num_samples,
                             int16_t dc_i_q4,
                             int16_t dc_q_q4,
                             uint8_t scg,
                             int16_t coarse_cfo_hz,
                             int8_t rssi_dbm) {
    CpichResult res{};
    if (num_samples < kSamplesPerSlot * 2u) {
        return res;
    }

    const int32_t dphase_per_16 = (static_cast<int32_t>(coarse_cfo_hz) * 273) / 1000;

    uint32_t best_metric = 0u;
    uint32_t second_metric = 0u;
    uint8_t best_cand = 0u;
    int32_t best_cross_re = 0;
    int32_t best_cross_im = 0;
    uint32_t best_h2_pwr = 0u;
    uint32_t best_sym_pwr = 0u;
    uint32_t chip_pwr_sum = 0u;

    for (uint32_t idx = 0u; idx < kChipsPerSlot * 2u; ++idx) {
        const int32_t ri = (static_cast<int32_t>(two_slots[idx << 1].real()) << 4) - dc_i_q4;
        const int32_t rq = (static_cast<int32_t>(two_slots[idx << 1].imag()) << 4) - dc_q_q4;
        chip_pwr_sum += static_cast<uint32_t>((ri * ri + rq * rq) >> 8);
    }
    const uint32_t mean_chip_pwr = (chip_pwr_sum / (kChipsPerSlot * 2u)) + 1u;

    for (uint8_t cand = 0u; cand < 8u; ++cand) {
        const uint16_t psc = static_cast<uint16_t>(static_cast<uint16_t>(scg) * 8u + cand);
        GoldGen gold{};
        gold.init(psc, 0u);

        int32_t blk_i[10];
        int32_t blk_q[10];
        int32_t h2_i = 0;
        int32_t h2_q = 0;
        uint16_t phase = 0u;

        for (uint8_t b = 0u; b < 10u; ++b) {
            int32_t bi_sum = 0;
            int32_t bq_sum = 0;
            for (uint8_t sub = 0u; sub < 2u; ++sub) {
                const uint8_t sym = static_cast<uint8_t>((b << 1) + sub);
                const complex8_t* sp = two_slots + static_cast<size_t>(sym) * 512u;
                int32_t acc_i = 0;
                int32_t acc_q = 0;
                for (uint8_t sb = 0u; sb < 16u; ++sb) {
                    uint32_t bi_mask = 0u;
                    uint32_t bq_mask = 0u;
                    for (uint8_t c = 0u; c < 16u; ++c) {
                        uint8_t gbi = 0u;
                        uint8_t gbq = 0u;
                        gold.step_chip(gbi, gbq);
                        bi_mask |= static_cast<uint32_t>(gbi) << c;
                        bq_mask |= static_cast<uint32_t>(gbq) << c;
                    }
                    int32_t ti = 0;
                    int32_t tq = 0;
                    despread16_simd(sp + (static_cast<size_t>(sb) << 5),
                                    bi_mask | (bq_mask << 16),
                                    dc_i_q4, dc_q_q4, ti, tq);
                    const int32_t cs = cos_q14(phase);
                    const int32_t sn = sin_q14(phase);
                    phase = static_cast<uint16_t>(phase + dphase_per_16);
                    acc_i += (ti * cs + tq * sn) >> 14;
                    acc_q += (tq * cs - ti * sn) >> 14;
                }
                const int32_t pi = (acc_i + acc_q) >> 7;
                const int32_t pq = (acc_q - acc_i) >> 7;
                bi_sum += pi;
                bq_sum += pq;
                if (sym < 8u) {
                    const uint8_t m4 = sym & 3u;
                    if (m4 == 0u || m4 == 3u) {
                        h2_i += pi;
                        h2_q += pq;
                    } else {
                        h2_i -= pi;
                        h2_q -= pq;
                    }
                }
            }
            blk_i[b] = bi_sum >> 1;
            blk_q[b] = bq_sum >> 1;
        }

        int32_t cre = 0;
        int32_t cim = 0;
        uint32_t spwr = 0u;
        for (uint8_t b = 0u; b < 9u; ++b) {
            cre += (blk_i[b] * blk_i[b + 1u] + blk_q[b] * blk_q[b + 1u]) >> 4;
            cim += (blk_i[b] * blk_q[b + 1u] - blk_q[b] * blk_i[b + 1u]) >> 4;
            spwr += static_cast<uint32_t>((blk_i[b] * blk_i[b] + blk_q[b] * blk_q[b]) >> 4);
        }
        const uint32_t metric = static_cast<uint32_t>(iabs32(cre) + iabs32(cim));
        if (metric > best_metric) {
            second_metric = best_metric;
            best_metric = metric;
            best_cand = cand;
            best_cross_re = cre;
            best_cross_im = cim;
            best_sym_pwr = spwr;
            const int32_t h2is = h2_i >> 3;
            const int32_t h2qs = h2_q >> 3;
            best_h2_pwr = static_cast<uint32_t>(h2is * h2is + h2qs * h2qs);
        } else if (metric > second_metric) {
            second_metric = metric;
        }
    }

    if (second_metric == 0u) {
        second_metric = 1u;
    }
    const uint32_t ratio_x16 = (best_metric << 4) / second_metric;
    if (ratio_x16 < 32u) {
        return res;
    }

    const int32_t ang16 = fast_atan2_deg16(best_cross_im, best_cross_re);
    const int32_t fine_err = (ang16 * 3750) >> 15;
    int32_t total_cfo = static_cast<int32_t>(coarse_cfo_hz) + fine_err;
    if (total_cfo > 25000) total_cfo = 25000;
    if (total_cfo < -25000) total_cfo = -25000;

    int32_t ecio = (log10_approx_x10(best_metric + 1u) - log10_approx_x10(mean_chip_pwr) - 336) / 10;
    if (ecio > 0) ecio = 0;
    if (ecio < -24) ecio = -24;

    int32_t snr = (log10_approx_x10(best_metric + 1u) - log10_approx_x10(second_metric + 1u)) / 10;
    if (snr < 0) snr = 0;
    if (snr > 40) snr = 40;

    res.found = true;
    res.psc = static_cast<uint16_t>(static_cast<uint16_t>(scg) * 8u + best_cand);
    res.fine_cfo_hz = static_cast<int16_t>(total_cfo);
    res.ecio_db = static_cast<int8_t>(ecio);
    res.rscp_dbm = static_cast<int16_t>(static_cast<int16_t>(rssi_dbm) + ecio);
    res.snr_db = static_cast<int8_t>(snr);
    res.sttd = (best_h2_pwr * 5u > best_sym_pwr);
    return res;
}

__attribute__((optimize("O3"))) void demod_slot_cpich_pccpch(const complex8_t* slot_samples,
                                                             size_t num_samples,
                                                             int16_t dc_i_q4,
                                                             int16_t dc_q_q4,
                                                             const uint32_t* slot_code_160,
                                                             int16_t cfo_hz,
                                                             bool use_sttd,
                                                             bool check_early_late,
                                                             int8_t* out_18_llrs,
                                                             int8_t rssi_dbm,
                                                             SlotDemodMetrics& metrics) {
    if (num_samples < kSamplesPerSlot) {
        std::memset(out_18_llrs, 0, 18u);
        return;
    }

    const int32_t dphase_per_16 = (static_cast<int32_t>(cfo_hz) * 273) / 1000;
    uint16_t phase = 0u;

    int32_t cp_i[10];
    int32_t cp_q[10];
    int32_t ch_i[10];
    int32_t ch_q[10];

    int32_t early_i = 0;
    int32_t early_q = 0;
    int32_t late_i = 0;
    int32_t late_q = 0;
    uint32_t chip_pwr_acc = 0u;

    const uint32_t* code_p = slot_code_160;
    for (uint8_t sym = 0u; sym < 10u; ++sym) {
        int32_t a_i = 0;
        int32_t a_q = 0;
        int32_t b_i = 0;
        int32_t b_q = 0;
        const complex8_t* sp = slot_samples + static_cast<size_t>(sym) * 512u;
        const bool do_el = check_early_late && (sym < 4u);

        for (uint8_t sb = 0u; sb < 16u; ++sb) {
            const uint32_t code = *code_p++;
            const complex8_t* sbp = sp + (static_cast<size_t>(sb) << 5);

            // Power samples at c == 0 and c == 8 (matches original (c & 7u) == 0u).
            {
                const int32_t r0i = (static_cast<int32_t>(sbp[0].real()) << 4) - dc_i_q4;
                const int32_t r0q = (static_cast<int32_t>(sbp[0].imag()) << 4) - dc_q_q4;
                const int32_t r8i = (static_cast<int32_t>(sbp[16].real()) << 4) - dc_i_q4;
                const int32_t r8q = (static_cast<int32_t>(sbp[16].imag()) << 4) - dc_q_q4;
                chip_pwr_acc += static_cast<uint32_t>((r0i * r0i + r0q * r0q) >> 8);
                chip_pwr_acc += static_cast<uint32_t>((r8i * r8i + r8q * r8q) >> 8);
            }

            int32_t ti = 0;
            int32_t tq = 0;
            despread16_simd(sbp, code, dc_i_q4, dc_q_q4, ti, tq);

            const int32_t cs = cos_q14(phase);
            const int32_t sn = sin_q14(phase);
            phase = static_cast<uint16_t>(phase + dphase_per_16);

            const int32_t rre = (ti * cs + tq * sn) >> 14;
            const int32_t rim = (tq * cs - ti * sn) >> 14;
            if (sb < 8u) {
                a_i += rre;
                a_q += rim;
            } else {
                b_i += rre;
                b_q += rim;
            }

            if (do_el) {
                int32_t lti = 0;
                int32_t ltq = 0;
                // Late samples are at sbp[1], sbp[3], ..., sbp[31] (all < 512).
                despread16_simd(sbp + 1u, code, dc_i_q4, dc_q_q4, lti, ltq);
                late_i += (lti * cs + ltq * sn) >> 14;
                late_q += (ltq * cs - lti * sn) >> 14;

                int32_t eti = 0;
                int32_t etq = 0;
                if (sb > 0u) {
                    // Early samples are at sbp[-1], sbp[1], ..., sbp[29] (all valid).
                    despread16_simd(sbp - 1u, code, dc_i_q4, dc_q_q4, eti, etq);
                } else {
                    // sb == 0: sidx == 0 is skipped (chips 1..15 at sbp[1], sbp[3], ..., sbp[29]).
                    uint32_t bi = (code & 0xFFFFu) >> 1;
                    uint32_t bq = (code >> 17);
                    for (uint8_t c = 1u; c < 16u; ++c) {
                        const int32_t ei = (static_cast<int32_t>(sbp[(static_cast<size_t>(c) << 1) - 1u].real()) << 4) - dc_i_q4;
                        const int32_t eq = (static_cast<int32_t>(sbp[(static_cast<size_t>(c) << 1) - 1u].imag()) << 4) - dc_q_q4;
                        eti += ((bi & 1u) ? -ei : ei) + ((bq & 1u) ? -eq : eq);
                        etq += ((bi & 1u) ? -eq : eq) - ((bq & 1u) ? -ei : ei);
                        bi >>= 1;
                        bq >>= 1;
                    }
                }
                early_i += (eti * cs + etq * sn) >> 14;
                early_q += (etq * cs - eti * sn) >> 14;
            }
        }

        const int32_t sum_i = a_i + b_i;
        const int32_t sum_q = a_q + b_q;
        cp_i[sym] = (sum_i + sum_q) >> 7;
        cp_q[sym] = (sum_q - sum_i) >> 7;
        ch_i[sym] = (a_i - b_i) >> 6;
        ch_q[sym] = (a_q - b_q) >> 6;
    }

    int32_t h0_i = 0;
    int32_t h0_q = 0;
    int32_t h1_i = 0;
    int32_t h1_q = 0;
    int32_t h2_i = 0;
    int32_t h2_q = 0;
    for (uint8_t sym = 0u; sym < 10u; ++sym) {
        if (sym < 5u) {
            h0_i += cp_i[sym];
            h0_q += cp_q[sym];
        } else {
            h1_i += cp_i[sym];
            h1_q += cp_q[sym];
        }
        if (sym < 8u) {
            const uint8_t m4 = sym & 3u;
            if (m4 == 0u || m4 == 3u) {
                h2_i += cp_i[sym];
                h2_q += cp_q[sym];
            } else {
                h2_i -= cp_i[sym];
                h2_q -= cp_q[sym];
            }
        }
    }

    const int32_t h_i = h0_i + h1_i;
    const int32_t h_q = h0_q + h1_q;
    metrics.cpich_h_i = h_i;
    metrics.cpich_h_q = h_q;

    const int32_t c_re = (h0_i >> 3) * (h1_i >> 3) + (h0_q >> 3) * (h1_q >> 3);
    const int32_t c_im = (h0_i >> 3) * (h1_q >> 3) - (h0_q >> 3) * (h1_i >> 3);
    const int32_t ang16 = fast_atan2_deg16(c_im, c_re);
    metrics.cfo_err_hz = static_cast<int16_t>((ang16 * 1500) >> 15);

    const int32_t his = h_i >> 4;
    const int32_t hqs = h_q >> 4;
    const int32_t h2is = h2_i >> 4;
    const int32_t h2qs = h2_q >> 4;
    const uint32_t h1_pwr = static_cast<uint32_t>(his * his + hqs * hqs);
    const uint32_t h2_pwr = static_cast<uint32_t>(h2is * h2is + h2qs * h2qs);
    metrics.cpich_h1_pwr = static_cast<int32_t>(h1_pwr);
    metrics.cpich_h2_pwr = static_cast<int32_t>(h2_pwr);

    const uint32_t mean_chip_pwr = (chip_pwr_acc / 320u) + 1u;
    int32_t ecio = (log10_approx_x10(h1_pwr + 1u) - log10_approx_x10(mean_chip_pwr) - 320) / 10;
    if (ecio > 0) ecio = 0;
    if (ecio < -24) ecio = -24;
    metrics.ecio_db = static_cast<int8_t>(ecio);
    metrics.rscp_dbm = static_cast<int16_t>(static_cast<int16_t>(rssi_dbm) + ecio);

    int32_t noise_acc = 0;
    const int32_t avg_i = h_i / 10;
    const int32_t avg_q = h_q / 10;
    for (uint8_t sym = 0u; sym < 10u; ++sym) {
        const int32_t ei = cp_i[sym] - avg_i;
        const int32_t eq = cp_q[sym] - avg_q;
        noise_acc += (ei * ei + eq * eq) >> 4;
    }
    const uint32_t sig_pwr = static_cast<uint32_t>((avg_i * avg_i + avg_q * avg_q) >> 4) + 1u;
    const uint32_t n_pwr = static_cast<uint32_t>(noise_acc / 10) + 1u;
    int32_t snr = (log10_approx_x10(sig_pwr) - log10_approx_x10(n_pwr)) / 10;
    if (snr < 0) snr = 0;
    if (snr > 40) snr = 40;
    metrics.snr_db = static_cast<int8_t>(snr);

    metrics.timing_err = 0;
    if (check_early_late) {
        int32_t pr_i = 0;
        int32_t pr_q = 0;
        for (uint8_t sym = 0u; sym < 4u; ++sym) {
            pr_i += cp_i[sym];
            pr_q += cp_q[sym];
        }
        const int32_t e_mag = iabs32((early_i + early_q) >> 7) + iabs32((early_q - early_i) >> 7);
        const int32_t p_mag = iabs32(pr_i) + iabs32(pr_q);
        const int32_t l_mag = iabs32((late_i + late_q) >> 7) + iabs32((late_q - late_i) >> 7);
        if (e_mag > p_mag + (p_mag >> 3) && e_mag > l_mag) {
            metrics.timing_err = -1;
        } else if (l_mag > p_mag + (p_mag >> 3) && l_mag > e_mag) {
            metrics.timing_err = 1;
        }
    }

    int32_t norm = iabs32(h_i) + iabs32(h_q);
    if (norm < 16) norm = 16;
    const int32_t scale_den = (norm >> 4) + 1;

    if (!use_sttd) {
        for (uint8_t sym = 1u; sym < 10u; ++sym) {
            const int32_t lh_i = (sym <= 5u) ? h0_i : h1_i;
            const int32_t lh_q = (sym <= 5u) ? h0_q : h1_q;
            const int32_t zi = (ch_i[sym] * lh_i + ch_q[sym] * lh_q) / (scale_den * 8);
            const int32_t zq = (ch_q[sym] * lh_i - ch_i[sym] * lh_q) / (scale_den * 8);
            out_18_llrs[(sym - 1u) * 2u] = clamp_s8(zi);
            out_18_llrs[(sym - 1u) * 2u + 1u] = clamp_s8(zq);
        }
    } else {
        const int32_t a1i = h_i >> 2;
        const int32_t a1q = h_q >> 2;
        const int32_t a2i = h2_i >> 2;
        const int32_t a2q = h2_q >> 2;
        const int32_t sttd_den = (iabs32(a1i) + iabs32(a1q) + iabs32(a2i) + iabs32(a2q)) + 16;
        for (uint8_t sym = 1u; sym < 9u; sym = static_cast<uint8_t>(sym + 2u)) {
            const int32_t r0i = ch_i[sym];
            const int32_t r0q = ch_q[sym];
            const int32_t r1i = ch_i[sym + 1u];
            const int32_t r1q = ch_q[sym + 1u];
            const int32_t s0i = (r0i * a1i + r0q * a1q + r1i * a2i + r1q * a2q) / (sttd_den * 2);
            const int32_t s0q = (r0q * a1i - r0i * a1q + r1i * a2q - r1q * a2i) / (sttd_den * 2);
            const int32_t s1i = (r1i * a1i + r1q * a1q - r0i * a2i - r0q * a2q) / (sttd_den * 2);
            const int32_t s1q = (r1q * a1i - r1i * a1q + r0q * a2i - r0i * a2q) / (sttd_den * 2);
            out_18_llrs[(sym - 1u) * 2u] = clamp_s8(s0i);
            out_18_llrs[(sym - 1u) * 2u + 1u] = clamp_s8(s0q);
            out_18_llrs[sym * 2u] = clamp_s8(s1i);
            out_18_llrs[sym * 2u + 1u] = clamp_s8(s1q);
        }
        const int32_t zi = (ch_i[9] * h1_i + ch_q[9] * h1_q) / (scale_den * 8);
        const int32_t zq = (ch_q[9] * h1_i - ch_i[9] * h1_q) / (scale_den * 8);
        out_18_llrs[16] = clamp_s8(zi);
        out_18_llrs[17] = clamp_s8(zq);
    }
}

void ViterbiState::start(const int8_t* frame0_270, const int8_t* frame1_270) {
    for (uint16_t k = 0u; k < 30u; ++k) {
        const uint16_t col = kP2[k];
        for (uint16_t r = 0u; r < 9u; ++r) {
            const uint16_t src = static_cast<uint16_t>(k * 9u + r);
            const uint16_t dst = static_cast<uint16_t>((r * 30u + col) << 1);
            tti_llrs[dst] = frame0_270[src];
            tti_llrs[dst + 1u] = frame1_270[src];
        }
    }
    for (uint16_t s = 0u; s < 256u; ++s) {
        pm[0][s] = -20000;
    }
    pm[0][0] = 0;
    step = 0u;
    cur_buf = 0u;
    running = true;
}

__attribute__((optimize("O3"))) void ViterbiState::run_steps(uint16_t count) {
    if (!running) {
        return;
    }
    uint16_t end = static_cast<uint16_t>(step + count);
    if (end > 270u) {
        end = 270u;
    }

    for (uint16_t t = step; t < end; ++t) {
        const uint32_t* prev32 = reinterpret_cast<const uint32_t*>(pm[cur_buf]);
        uint32_t* next32 = reinterpret_cast<uint32_t*>(pm[cur_buf ^ 1u]);
        uint32_t* tbr = tb[t];

        const int16_t l0 = tti_llrs[t << 1];
        const int16_t l1 = tti_llrs[(t << 1) + 1u];
        const uint16_t b_lut[4] = {
            static_cast<uint16_t>(static_cast<int16_t>(l0 + l1)),
            static_cast<uint16_t>(static_cast<int16_t>(l0 - l1)),
            static_cast<uint16_t>(static_cast<int16_t>(-l0 + l1)),
            static_cast<uint16_t>(static_cast<int16_t>(-l0 - l1)),
        };

        uint32_t max_pair = 0x8AD08AD0u;  // (-30000, -30000)
        for (uint32_t w = 0u; w < 4u; ++w) {
            uint32_t tb0 = 0u;
            uint32_t tb1 = 0u;
            const uint32_t s_base = w << 5;
            for (uint32_t k = 0u; k < 32u; k += 2u) {
                const uint32_t s = s_base + k;
                const uint32_t pp0 = prev32[s];
                const uint32_t pp1 = prev32[s + 1u];
                const uint32_t even = simd_pkhbt16(pp0, pp1);
                const uint32_t odd = simd_pkhtb16(pp1, pp0);

                const uint32_t bm_pair = simd_pkhbt16(b_lut[kVitCode.v[s]], b_lut[kVitCode.v[s + 1u]]);

                const uint32_t m00 = simd_sadd16(even, bm_pair);
                const uint32_t m10 = simd_ssub16(odd, bm_pair);
                uint32_t best0;
                uint32_t ge0;
                simd_max16_ge(m00, m10, best0, ge0);
                next32[s >> 1] = best0;
                max_pair = simd_max16(max_pair, best0);
                const uint32_t d0 = (((~ge0) >> 16) & 1u) | (((~ge0) >> 17) & 2u);
                tb0 |= d0 << k;

                const uint32_t m01 = simd_ssub16(even, bm_pair);
                const uint32_t m11 = simd_sadd16(odd, bm_pair);
                uint32_t best1;
                uint32_t ge1;
                simd_max16_ge(m01, m11, best1, ge1);
                next32[(s >> 1) + 64u] = best1;
                max_pair = simd_max16(max_pair, best1);
                const uint32_t d1 = (((~ge1) >> 16) & 1u) | (((~ge1) >> 17) & 2u);
                tb1 |= d1 << k;
            }
            tbr[w] = tb0;
            tbr[w + 4u] = tb1;
        }

        const int16_t mx0 = static_cast<int16_t>(max_pair & 0xFFFFu);
        const int16_t mx1 = static_cast<int16_t>(max_pair >> 16);
        if (mx0 > 16000 || mx1 > 16000) {
            constexpr uint32_t kNorm = 0x3E803E80u;  // (16000, 16000)
            for (uint32_t i = 0u; i < 128u; ++i) {
                next32[i] = simd_ssub16(next32[i], kNorm);
            }
        }
        cur_buf ^= 1u;
    }
    step = end;
}

bool ViterbiState::finish(uint8_t* out_bits_262) {
    if (!running || step < 270u) {
        return false;
    }
    running = false;

    uint32_t st = 0u;
    for (int32_t t = 269; t >= 0; --t) {
        const uint8_t bit = static_cast<uint8_t>((st >> 7) & 1u);
        if (t < 262) {
            out_bits_262[t] = bit;
        }
        const uint32_t prev_lsb = (tb[t][st >> 5] >> (st & 31u)) & 1u;
        st = ((st << 1) & 0xFFu) | prev_lsb;
    }

    uint16_t rx_crc = 0u;
    for (uint32_t i = 0u; i < 16u; ++i) {
        rx_crc = static_cast<uint16_t>((rx_crc << 1) | (out_bits_262[246u + i] & 1u));
    }
    const uint16_t calc = crc16_ccitt_bits(out_bits_262, 246u);
    return (rx_crc == bitrev16(calc)) || (rx_crc == calc);
}

bool parse_bch_rrc(const uint8_t* bits_246, RrcState& rrc, CellInfo& info) {
    BitStream bs{bits_246, nullptr, 246u, 0u};
    const uint16_t sfn_prime = static_cast<uint16_t>(bs.get(11u));
    const uint8_t choice = static_cast<uint8_t>(bs.get(4u));
    if (choice > 10u) {
        return false;
    }

    if (rrc.last_sfn_prime != 0xFFFFu) {
        const uint16_t expected = static_cast<uint16_t>((rrc.last_sfn_prime + 1u) & 0x7FFu);
        if (sfn_prime == expected) {
            if (rrc.sfn_streak < 255u) {
                ++rrc.sfn_streak;
            }
            rrc.parity_locked = true;
        } else {
            rrc.sfn_streak = 0u;
        }
    }
    rrc.last_sfn_prime = sfn_prime;
    info.sfn = static_cast<uint16_t>(sfn_prime << 1);

    auto read_last_short = [&](bool& updated) {
        if (bs.pos + 17u > 246u) return;
        const uint8_t st = static_cast<uint8_t>(bs.get(5u));
        const uint8_t idx = static_cast<uint8_t>(bs.get(4u) + 1u);
        const uint16_t len = static_cast<uint16_t>(bs.get(8u) + 1u);
        if (bs.pos + len > 246u) return;
        updated |= handle_last_seg(rrc, st, idx, bits_246, bs.pos, len, info);
        bs.pos = static_cast<uint16_t>(bs.pos + len);
    };

    auto read_first_short = [&]() {
        if (bs.pos + 17u > 246u) return;
        const uint8_t st = static_cast<uint8_t>(bs.get(5u));
        const uint8_t cnt = static_cast<uint8_t>(bs.get(4u) + 2u);
        const uint16_t len = static_cast<uint16_t>(bs.get(8u) + 1u);
        if (bs.pos + len > 246u) return;
        (void)handle_first_seg(rrc, st, cnt, bits_246, bs.pos, len);
        bs.pos = static_cast<uint16_t>(bs.pos + len);
    };

    auto read_complete_list = [&](bool& updated) {
        if (bs.pos + 4u > 246u) return;
        const uint8_t cnt = static_cast<uint8_t>(bs.get(4u) + 1u);
        for (uint8_t i = 0u; i < cnt; ++i) {
            if (bs.pos + 13u > 246u) break;
            const uint8_t st = static_cast<uint8_t>(bs.get(5u));
            const uint16_t len = static_cast<uint16_t>(bs.get(8u) + 1u);
            if (bs.pos + len > 246u) break;
            updated |= handle_complete_sib(st, bits_246, bs.pos, len, info);
            bs.pos = static_cast<uint16_t>(bs.pos + len);
        }
    };

    bool updated = false;
    switch (choice) {
        case 0u:
            break;
        case 1u: {
            const uint8_t st = static_cast<uint8_t>(bs.get(5u));
            const uint8_t cnt = static_cast<uint8_t>(bs.get(4u) + 2u);
            (void)handle_first_seg(rrc, st, cnt, bits_246, bs.pos, 222u);
            break;
        }
        case 2u: {
            const uint8_t st = static_cast<uint8_t>(bs.get(5u));
            const uint8_t idx = static_cast<uint8_t>(bs.get(4u) + 1u);
            (void)handle_subseq_seg(rrc, st, idx, bits_246, bs.pos, 222u);
            break;
        }
        case 3u:
            read_last_short(updated);
            break;
        case 4u:
            read_last_short(updated);
            read_first_short();
            break;
        case 5u:
            read_last_short(updated);
            read_complete_list(updated);
            break;
        case 6u:
            read_last_short(updated);
            read_complete_list(updated);
            read_first_short();
            break;
        case 7u:
            read_complete_list(updated);
            break;
        case 8u:
            read_complete_list(updated);
            read_first_short();
            break;
        case 9u: {
            const uint8_t st = static_cast<uint8_t>(bs.get(5u));
            updated |= handle_complete_sib(st, bits_246, bs.pos, 226u, info);
            break;
        }
        case 10u: {
            const uint8_t st = static_cast<uint8_t>(bs.get(5u));
            const uint8_t idx = static_cast<uint8_t>(bs.get(4u) + 1u);
            updated |= handle_last_seg(rrc, st, idx, bits_246, bs.pos, 222u, info);
            break;
        }
        default:
            break;
    }
    return true;
}

}  // namespace umts
