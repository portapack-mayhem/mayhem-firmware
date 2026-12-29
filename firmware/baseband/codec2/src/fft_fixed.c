#include "fft_fixed.h"
#include "tables.h"

/*
  Radix-4 FFT with 32-bit data and Q15 twiddle factors.
  The products are calculated in half of the scale of the data, so that one takes a single instruction
  on Cortex-M4. 16-bit factors are also faster on cores without a long multiplication.
*/

#define N 256 /* complex points */

/* half of x * e^(-jw), cs holds the cosine and the sine of w */
static inline complex_t rotate_half(complex_t x, int32_t cs)
{
    complex_t y;

    y.r = mulw_hi(mulw_lo(0, x.r, cs), x.i, cs);
    y.i = mulw_hi(mulw_lo(0, x.i, cs), -x.r, cs);

    return y;
}

/* 4-point DFT, the inputs b, c and d are halved */
static inline void butterfly(complex_t *x, int m, complex_t b, complex_t c, complex_t d)
{
    const complex_t a = x[0];
    const int32_t acr = a.r + 2 * c.r, aci = a.i + 2 * c.i;
    const int32_t bdr = b.r + d.r, bdi = b.i + d.i;
    const int32_t amr = a.r - 2 * c.r, ami = a.i - 2 * c.i;
    const int32_t bmr = b.r - d.r, bmi = b.i - d.i;

    x[0].r = acr + 2 * bdr;
    x[0].i = aci + 2 * bdi;
    x[2 * m].r = acr - 2 * bdr;
    x[2 * m].i = aci - 2 * bdi;
    x[m].r = amr + 2 * bmi;
    x[m].i = ami - 2 * bmr;
    x[3 * m].r = amr - 2 * bmi;
    x[3 * m].i = ami + 2 * bmr;
}

static void stages(complex_t *x)
{
    for (int m = 4; m < N; m *= 4)
    {
        const int step = 256 / m;

        for (int j = 0; j < m; j++)
        {
            const int32_t cs1 = c2m_cos_sin_at((uint32_t)(j * step));
            const int32_t cs2 = c2m_cos_sin_at((uint32_t)(2 * j * step));
            const int32_t cs3 = c2m_cos_sin_at((uint32_t)(3 * j * step));

            for (complex_t *p = x + j; p < x + N; p += 4 * m)
                butterfly(p, m, rotate_half(p[m], cs1), rotate_half(p[2 * m], cs2), rotate_half(p[3 * m], cs3));
        }
    }
}

/* index with its four base-4 digits reversed */
static inline int reverse(int i)
{
    return (i & 3) << 6 | (i & 12) << 2 | (i & 48) >> 2 | i >> 6;
}

void fft_real_512(const alias_i32 *in, complex_t *out, complex_t *scratch, int head)
{
    /* even samples go to the real part, odd ones to the imaginary part, the first stage is included */
    for (int i = 0; i < N / 4; i++)
    {
        const complex_t *x = (const complex_t *)in + i;
        complex_t *y = &scratch[reverse(i)];

        if (head)
        {
            const complex_t a = i < N / 8 ? x[0] : (complex_t){0, 0};
            y[0] = y[1] = y[2] = y[3] = a;
        }
        else
        {
            const complex_t a = x[0], b = x[N / 4], c = x[N / 2], d = x[3 * N / 4];
            const int32_t acr = a.r + c.r, aci = a.i + c.i, bdr = b.r + d.r, bdi = b.i + d.i;
            const int32_t amr = a.r - c.r, ami = a.i - c.i, bmr = b.r - d.r, bmi = b.i - d.i;

            y[0].r = acr + bdr;
            y[0].i = aci + bdi;
            y[1].r = amr + bmi;
            y[1].i = ami - bmr;
            y[2].r = acr - bdr;
            y[2].i = aci - bdi;
            y[3].r = amr - bmi;
            y[3].i = ami + bmr;
        }
    }

    stages(scratch);

    /* separate the spectra of the even and the odd samples, then combine them */
    out[0].r = scratch[0].r + scratch[0].i;
    out[0].i = 0;
    out[N].r = scratch[0].r - scratch[0].i;
    out[N].i = 0;

    for (int k = 1; k <= N / 2; k++)
    {
        const complex_t a = scratch[k];
        const complex_t b = scratch[N - k];
        const complex_t d = {a.r - b.r, a.i + b.i};
        const complex_t t = rotate_half((complex_t){d.i, -d.r}, c2m_cos_sin_at((uint32_t)(2 * k)));
        const int32_t er = (a.r + b.r) >> 1;
        const int32_t ei = (a.i - b.i) >> 1;

        out[k].r = er + t.r;
        out[k].i = ei + t.i;
        out[N - k].r = er - t.r;
        out[N - k].i = t.i - ei;
    }
}
