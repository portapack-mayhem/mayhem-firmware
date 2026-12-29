#ifndef CODEC2_MOD_UTIL_H
#define CODEC2_MOD_UTIL_H

#include "fixed.h"
#include "tables.h"

int32_t fixed_log2(uint64_t x);
uint32_t fixed_exp2(int32_t x, int q);
int32_t lsp_cos(int k);
uint32_t fixed_atan2(int32_t y, int32_t x);
int32_t c2m_div64_32(int64_t num, uint32_t den);

/* log2(x) in Q16 for x > 0, the error is below 2e-4 */
static inline int32_t fixed_log2_inline(uint64_t x)
{
    int lz = clz64(x);
    uint32_t m = (uint32_t)((x << lz) >> 32); /* 1.0 is 2^31 */
    uint32_t j = (m >> 26) & 31;
    int32_t frac = (int32_t)((m >> 10) & 0xFFFF);
    int32_t a = c2m_log2[j];

    return (63 - lz) * 65536 + a + (((c2m_log2[j + 1] - a) * frac) >> 16);
}

/* 2^(x + q) for x in Q16, rounded and saturated */
static inline uint32_t fixed_exp2_inline(int32_t x, int q)
{
    int s = 30 - q - (x >> 16);
    uint32_t j = ((uint32_t)x >> 11) & 31;
    uint32_t a = c2m_exp2[j];
    uint32_t m = a + ((((c2m_exp2[j + 1] - a) >> 5) * ((uint32_t)x & 2047u)) >> 6); /* Q30, 1 to 2 */

    if (s > 31)
        return 0;
    if (s > 0)
        return (m + (1u << (s - 1))) >> s;
    if (s == 0)
        return m;
    if (s == -1)
        return m << 1;
    return UINT32_MAX;
}

static inline int codec2_rand(uint32_t *prng_state)
{
	*prng_state = *prng_state * 1103515245U + 12345U;
	return ((unsigned)(*prng_state >> 16) & 0x7FFF);
}

#endif /* CODEC2_MOD_UTIL_H */
