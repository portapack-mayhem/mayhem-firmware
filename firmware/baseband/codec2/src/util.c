#include "fixed.h"
#include "tables.h"
#include "util.h"

int32_t fixed_log2(uint64_t x)
{
    return fixed_log2_inline(x);
}

uint32_t fixed_exp2(int32_t x, int q)
{
    return fixed_exp2_inline(x, q);
}

/* cos(pi * k / 320) in Q30, k is a frequency in steps of 12.5 Hz (interpolated from c2m_cos_q15) */
int32_t lsp_cos(int k)
{
    k %= 640;
    if (k > 320)
        k = 640 - k;

    int neg = 0;
    if (k > 160) {
        k = 320 - k;
        neg = 1;
    }
    uint32_t x = ((uint32_t)k << 10) / 5u;
    uint32_t i = x >> 8;
    int32_t v = (i >= 128u)
                    ? (int32_t)c2m_cos_q15[128]
                    : (int32_t)c2m_cos_q15[i] + ((((int32_t)c2m_cos_q15[i + 1] - (int32_t)c2m_cos_q15[i]) * (int32_t)(x & 255u)) >> 8);
    int32_t q30 = v << 15;
    return neg ? -q30 : q30;
}

/* angle of x + jy, 2^32 is a full turn, based on the DM32 decoder by Henri Lavikainen, OH6HL */
uint32_t fixed_atan2(int32_t y, int32_t x)
{
    uint32_t ax = x < 0 ? 0u - (uint32_t)x : (uint32_t)x;
    uint32_t ay = y < 0 ? 0u - (uint32_t)y : (uint32_t)y;

    if ((ax | ay) == 0)
        return 0;

    int s = 17 - clz32(ax | ay); /* the larger one gets 15 bits */
    if (s > 0)
    {
        ax >>= s;
        ay >>= s;
    }
    else
    {
        ax <<= -s;
        ay <<= -s;
    }

    int swap = ay > ax;
    uint32_t t = swap ? (ax << 16) / ay : (ay << 16) / ax;
    uint32_t i = t >> 11;
    uint32_t a = c2m_atan[i];

    if (i < 32)
        a += (((c2m_atan[i + 1] - a) >> 4) * (t & 2047u)) >> 7;
    if (swap)
        a = (1u << 30) - a;
    if (x < 0)
        a = (1u << 31) - a;

    return y < 0 ? 0u - a : a;
}

int32_t c2m_div64_32(int64_t num, uint32_t den)
{
    if (den == 0u) return 0;
    int neg = num < 0;
    uint64_t n = neg ? (0ULL - (uint64_t)num) : (uint64_t)num;
    uint32_t hi = (uint32_t)(n >> 32);
    uint32_t lo = (uint32_t)n;
    if (hi == 0u) {
        uint32_t q = lo / den;
        if (q > 0x7FFFFFFFu) q = 0x7FFFFFFFu;
        return neg ? -(int32_t)q : (int32_t)q;
    }
    if (hi >= den) return neg ? (-0x7FFFFFFF - 1) : 0x7FFFFFFF;
    uint32_t q = 0u;
    for (int b = 31; b >= 0; b--) {
        uint32_t carry = hi >> 31;
        hi = (hi << 1) | (lo >> 31);
        lo <<= 1;
        if (carry || hi >= den) {
            hi -= den;
            q |= (1u << b);
        }
    }
    if (q > 0x7FFFFFFFu) q = 0x7FFFFFFFu;
    return neg ? -(int32_t)q : (int32_t)q;
}
