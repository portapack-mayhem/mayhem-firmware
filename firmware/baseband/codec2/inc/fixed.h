#ifndef CODEC2_MOD_FIXED_H
#define CODEC2_MOD_FIXED_H

/*
  Fixed-point arithmetic.

  A product of int64_t type compiles to a single instruction on most cores. C-SKY CK803S and
  Cortex-M0/M0+/M23 do not have one and the compiler calls a library function for a full 64x64 bit
  multiplication. For them the product is built from 16-bit halves, which is faster and gives
  the same result.

  The split multiplication is based on fx_mul.h of codec2-vhf.
*/

#include <stdint.h>

#if defined(__CSKY__) || defined(__csky__) || defined(__ARM_ARCH_6M__) || defined(__ARM_ARCH_8M_BASE__)
#define C2M_NO_LONG_MUL
#endif

/* the scratch buffers are shared between arrays of these types */
typedef int32_t __attribute__((may_alias)) alias_i32;
typedef int64_t __attribute__((may_alias)) alias_i64;

typedef struct __attribute__((may_alias)) complex_t
{
    int32_t r;
    int32_t i;
} complex_t;

/* a * b */
static inline int64_t mul64(int32_t a, int32_t b)
{
#ifdef C2M_NO_LONG_MUL
    int32_t ah = a >> 16, bh = b >> 16;
    uint32_t al = (uint32_t)a & 0xFFFFu, bl = (uint32_t)b & 0xFFFFu;
    int32_t u = ah * (int32_t)bl;
    int32_t v = (int32_t)al * bh;
    uint32_t mid = ((uint32_t)u & 0xFFFFu) + ((uint32_t)v & 0xFFFFu) + ((al * bl) >> 16);
    int32_t hi = ah * bh + (u >> 16) + (v >> 16) + (int32_t)(mid >> 16);

    return (int64_t)(((uint64_t)(uint32_t)hi << 32) | (uint32_t)((uint32_t)a * (uint32_t)b));
#else
    return (int64_t)a * b;
#endif
}

/* (a * b) >> s, the result has to fit in 32 bits */
static inline int32_t mul_shr(int32_t a, int32_t b, int s)
{
    return (int32_t)(mul64(a, b) >> s);
}

/* (a * b) >> s for |b| <= 2^15 and s <= 16, the result has to fit in 32 bits */
static inline int32_t mul16_shr(int32_t a, int32_t b, int s)
{
#ifdef C2M_NO_LONG_MUL
    return (int32_t)(((uint32_t)((a >> 16) * b) << (16 - s)) + (uint32_t)(((a & 0xFFFF) * b) >> s));
#else
    return (int32_t)(((int64_t)a * b) >> s);
#endif
}

/* c + ((a * low half of b) >> 16) and the same with the high half, one instruction on Cortex-M4 */
static inline int32_t mulw_lo(int32_t c, int32_t a, int32_t b)
{
#if defined(__ARM_FEATURE_DSP) && defined(__GNUC__)
    int32_t r;
    __asm__("smlawb %0, %1, %2, %3" : "=r"(r) : "r"(a), "r"(b), "r"(c));
    return r;
#else
    return c + mul16_shr(a, (int16_t)b, 16);
#endif
}

static inline int32_t mulw_hi(int32_t c, int32_t a, int32_t b)
{
#if defined(__ARM_FEATURE_DSP) && defined(__GNUC__)
    int32_t r;
    __asm__("smlawt %0, %1, %2, %3" : "=r"(r) : "r"(a), "r"(b), "r"(c));
    return r;
#else
    return c + mul16_shr(a, b >> 16, 16);
#endif
}

/* The 16-bit halves of x times those of y: add the difference of the products (low - high) to *d and
   their sum to *s, two instructions on Cortex-M4 */
static inline void dual_mac(int32_t *d, int32_t *s, int32_t x, int32_t y)
{
#if defined(__ARM_FEATURE_DSP) && defined(__GNUC__)
    __asm__("smlsd %0, %1, %2, %0" : "+r"(*d) : "r"(x), "r"(y));
    __asm__("smlad %0, %1, %2, %0" : "+r"(*s) : "r"(x), "r"(y));
#else
    int32_t lo = (int16_t)x * (int16_t)y;
    int32_t hi = (x >> 16) * (y >> 16);

    *d += lo - hi;
    *s += lo + hi;
#endif
}

/* number of leading zeros, x != 0 */
static inline int clz32(uint32_t x)
{
    return __builtin_clz(x);
}

static inline int clz64(uint64_t x)
{
    return __builtin_clzll(x);
}

static inline int32_t abs32(int32_t x)
{
    return x < 0 ? -x : x;
}

static inline int32_t sat32(int64_t x)
{
    return x > INT32_MAX ? INT32_MAX : x < INT32_MIN ? INT32_MIN : (int32_t)x;
}

/* floor((a * 2^s) / b) for a >= 0, b > 0 and b * 2^s <= 2^32, uses only 32-bit divisions */
static inline uint32_t shl_div(uint32_t a, int s, uint32_t b)
{
    uint32_t q = a / b;

    return (q << s) + ((a - q * b) << s) / b;
}

#endif /* CODEC2_MOD_FIXED_H */
