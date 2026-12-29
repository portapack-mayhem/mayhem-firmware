#include "codec2_internal.h"
#include "lpc.h"
#include "tables.h"
#include "util.h"

/* first sample of the analysis window, the outermost ones of its 279 samples are zero */
#define W_START (M_PITCH / 2 - NW / 2)

static void autocorrelate(
    const alias_i32 *restrict Wn, /* frame of windowed speech, NW samples */
    int64_t *restrict Rn          /* array of P+1 autocorrelation coefficients */
)
{
    for (int j = 0; j < LPC_ORD + 1; j++)
    {
        int64_t acc = 0;
        for (int i = 0; i < NW - j; i++)
            acc += mul64(Wn[i], Wn[i + j]);
        Rn[j] = acc;
    }
}

static void levinson_durbin(
    const int32_t *restrict R, /* order+1 autocorrelation coeff, R[0] is between 2^29 and 2^30 */
    int32_t *restrict a        /* order+1 LPC's */
)
{
    int32_t a_prev[LPC_ORD + 1];
    int32_t e = R[0];

    memset(a, 0, (LPC_ORD + 1) * sizeof(int32_t));
    a[0] = 1 << 24;

    for (int i = 1; i <= LPC_ORD && e > 0; i++)
    {
        int64_t sum = 1 << 23;
        for (int j = 1; j <= i - 1; j++)
            sum += mul64(a[j], R[i - j]);
        sum = (sum >> 24) + R[i];

        /* k = -sum / e in Q31 */
        int32_t k = 0;
        if (sum < e && sum > -(int64_t)e)
            k = c2m_div64_32(-sum * (1LL << 31), (uint32_t)e);

        memcpy(a_prev, a, sizeof(a_prev));
        a[i] = k >> 7;
        for (int j = 1; j <= i - 1; j++)
            a[j] = sat32((int64_t)a_prev[j] + (mul64(k, a_prev[i - j]) >> 31));

        /* e *= 1 - k^2 */
        e -= mul_shr(mul_shr(k, k, 31), e, 31);
    }
}

/* the sign of the result is what matters, coef is below 2^29 and x is in Q30 */
static int64_t cheb_poly_eva(
    const int32_t *restrict coef, /* coefficients of the polynomial to be evaluated */
    int32_t x                     /* the point where polynomial is to be evaluated */
)
{
    // N = 5 (LPC_ORD/2)
    int32_t T0 = 1 << 30;
    int32_t T1 = x;
    int64_t sum = mul64(coef[5], T0) + mul64(coef[4], T1);

    for (int i = 3; i >= 0; i--)
    {
        int32_t T2 = (int32_t)((mul64(x, T1) >> 29) - T0); /* x can be slightly below -1 */
        sum += mul64(coef[i], T2);
        T0 = T1;
        T1 = T2;
    }

    return sum;
}

/* Round x to 24 significant bits, half to even. The reference searches for the roots
   in single precision, and which points it tests decides the last digits of the LSPs. */
static int32_t round_to_float(int32_t x)
{
    uint32_t a = (uint32_t)abs32(x);
    int s = a ? 8 - clz32(a) : 0;

    if (s > 0)
    {
        uint32_t rem = a & ((1u << s) - 1);
        uint32_t half = 1u << (s - 1);

        a >>= s;
        if (rem > half || (rem == half && (a & 1)))
            a++;
        a <<= s;
    }

    return x < 0 ? -(int32_t)a : (int32_t)a;
}

/* NOTE: This function uses 6 bisections */
static int lpc_to_lsp(
    const int32_t *a, /* LPC coefficients */
    int32_t *freq     /* cosines of the LSP frequencies, Q30 */
)
{
    int64_t P[LPC_ORD / 2 + 1], Q[LPC_ORD / 2 + 1];
    int32_t poly[2][LPC_ORD / 2 + 1];
    uint64_t peak = 1;
    int roots = 0; /* number of roots found */

    const int m = LPC_ORD / 2; /* order of P'(z) & Q'(z) polynomials */

    P[0] = Q[0] = 1 << 24;
    for (int i = 1; i <= m; i++)
    {
        P[i] = (int64_t)a[i] + a[LPC_ORD + 1 - i] - P[i - 1];
        Q[i] = (int64_t)a[i] - a[LPC_ORD + 1 - i] + Q[i - 1];
    }

    for (int i = 0; i < m; i++)
    {
        P[i] *= 2;
        Q[i] *= 2;
    }

    /* scaling a polynomial does not move its roots */
    for (int i = 0; i <= m; i++)
        peak |= (uint64_t)(P[i] < 0 ? -P[i] : P[i]) | (uint64_t)(Q[i] < 0 ? -Q[i] : Q[i]);

    int shift = 35 - clz64(peak);
    if (shift < 0)
        shift = 0;
    for (int i = 0; i <= m; i++)
    {
        poly[0][i] = (int32_t)(P[i] >> shift);
        poly[1][i] = (int32_t)(Q[i] >> shift);
    }

    /* Search for a zero in P'(z) polynomial first and then alternate to Q'(z).
    Keep alternating between the two polynomials as each zero is found 	*/
    int32_t xl = 1 << 30; /* start at point xl = 1 */

    for (int j = 0; j < LPC_ORD; j++)
    {
        const int32_t *pt = poly[j & 1]; /* determines whether P' or Q' is eval. */
        int32_t xr = xl;
        int64_t psuml = cheb_poly_eva(pt, xl); /* evals poly. at xl */

        while (xr >= -(1 << 30))
        {
            xr = round_to_float(xl - LSP_DELTA1);  /* interval spacing */
            int64_t psumr = cheb_poly_eva(pt, xr); /* poly(xl-delta_x) */

            /* if no sign change increment xr and re-evaluate
               poly(xr). Repeat til sign change.  if a sign change has
               occurred the interval is bisected and then checked again
               for a sign change which determines in which interval the
               zero lies in.  If there is no sign change between poly(xm)
               and poly(xl) set interval between xm and xr else set
               interval between xl and xr and repeat till root is located
               within the specified limits  */
            if ((psumr > 0 && psuml < 0) || (psumr < 0 && psuml > 0) || psumr == 0)
            {
                int32_t xm = xl;
                roots++;

                for (int k = 0; k < 6; k++)
                {
                    /* the halves are added, the sum could overflow */
                    xm = round_to_float((xl >> 1) + (xr >> 1) + (xl & xr & 1));
                    int64_t psumm = cheb_poly_eva(pt, xm);

                    if ((psumm > 0 && psuml > 0) || (psumm < 0 && psuml < 0))
                    {
                        xl = xm;
                        psuml = psumm;
                    }
                    else
                    {
                        xr = xm;
                    }
                }

                /* once zero is found, reset initial interval to xr */
                freq[j] = xm;
                xl = xm;
                break;
            }
            else
            {
                psuml = psumr;
                xl = xr;
            }
        }
    }

    return (roots);
}

/* LSPs evenly spaced between 0 and 0.9 pi */
static void benign_lsps(int32_t *lsp)
{
    /* the reference gets values just below the borders of the 12.5 Hz steps */
    for (int i = 0; i < LPC_ORD; i++)
        lsp[i] = lsp_cos(i * 320 / LPC_ORD) + 1;
}

void speech_to_uq_lsps(
    codec2_encoder_t *c2,
    int32_t *restrict lsp,   /* cosines of the LSP frequencies, Q30 */
    int32_t *restrict energy /* log2, Q16 */
)
{
    int64_t R[LPC_ORD + 1];
    int32_t Rn[LPC_ORD + 1];
    int32_t ak[LPC_ORD + 1];
    alias_i32 *Wn = (alias_i32 *)c2->fft_buffer;
    const int16_t *Sn = &c2->Sn[W_START];

    for (int i = 0; i < NW; i++)
        Wn[i] = (int32_t)((mul64(Sn[i], (int32_t)c2m_window[i <= NW / 2 ? i : NW - 1 - i] << 13) + 2048) >> 12);

    autocorrelate(Wn, R);

    /* trap 0 energy case as LPC analysis will fail */
    if (R[0] == 0)
    {
        benign_lsps(lsp);
        *energy = ENERGY_ZERO;
        return;
    }

    /* normalize R[0] to 30 bits */
    const int shift = 34 - clz64((uint64_t)R[0]);
    for (int i = 0; i <= LPC_ORD; i++)
        Rn[i] = (int32_t)(shift >= 0 ? R[i] >> shift : R[i] * (1 << -shift));

    levinson_durbin(Rn, ak);

    int64_t E = 0;
    for (int i = 0; i <= LPC_ORD; i++)
        E += mul64(ak[i], Rn[i]);

    /* Rn is in Q(32 - shift), ak is in Q24 */
    *energy = E > 0 ? fixed_log2((uint64_t)E) + (shift - 56) * 65536 : ENERGY_ZERO;

    /* 15 Hz BW expansion as I can't hear the difference and it may help
       help occasional fails in the LSP root finding.  Important to do this
       after energy calculation to avoid -ve energy values.
    */
    for (int i = 0; i <= LPC_ORD; i++)
        ak[i] = mul_shr(ak[i], c2m_bw_gamma[i], 30);

    /* if root finding fails use some benign LSP values instead */
    if (lpc_to_lsp(ak, lsp) != LPC_ORD) // hardcoded to 6 bisections
        benign_lsps(lsp);
}

void lsp_to_lpc(
    const int *restrict lsp, /* array of LSP frequencies in steps of 12.5 Hz */
    int32_t *restrict ak     /* array of LPC coefficients */
)
{
    int64_t xout1, xout2, xin1, xin2;
    int64_t *n1, *n2, *n3, *n4 = 0;
    int32_t freq[LPC_ORD];
    int64_t Wp[2 * LPC_ORD + 2];

    /* convert to the x=cos(w) domain */
    for (int i = 0; i < LPC_ORD; i++)
        freq[i] = lsp_cos(lsp[i]);

    /* initialise contents of array */
    memset(Wp, 0, sizeof(Wp));

    xin1 = 1 << 24;
    xin2 = 1 << 24;

/* 2 * x * c for a 64-bit x and c in Q30 */
#define MUL_2X(x, c) ((mul64((int32_t)((x) >> 15), (c)) >> 14) + (mul64((int32_t)((x) & 0x7FFF), (c)) >> 29))

    /* reconstruct P(z) and Q(z) by cascading second order polynomials
      in form 1 - 2xz(-1) +z(-2), where x is the LSP coefficient */
    for (int j = 0; j <= LPC_ORD; j++)
    {
        for (int i = 0; i < (LPC_ORD / 2); i++)
        {
            n1 = Wp + (i * 4);
            n2 = n1 + 1;
            n3 = n2 + 1;
            n4 = n3 + 1;
            xout1 = xin1 - MUL_2X(*n1, freq[2 * i]) + *n2;
            xout2 = xin2 - MUL_2X(*n3, freq[2 * i + 1]) + *n4;
            *n2 = *n1;
            *n4 = *n3;
            *n1 = xin1;
            *n3 = xin2;
            xin1 = xout1;
            xin2 = xout2;
        }

        xout1 = xin1 + *(n4 + 1);
        xout2 = xin2 - *(n4 + 2);

        ak[j] = sat32((xout1 + xout2) >> 1);

        *(n4 + 1) = xin1;
        *(n4 + 2) = xin2;

        xin1 = 0;
        xin2 = 0;
    }
}

/* log2(re^2 + im^2 + eps), Q16 */
static inline int32_t log2_power(int32_t re, int32_t im, uint32_t eps)
{
    uint32_t ar = (uint32_t)abs32(re);
    uint32_t ai = (uint32_t)abs32(im);
    int s = 17 - clz32(ar | ai | 1); /* 15 bits are enough */

    if (s < 0)
        s = 0;
    ar >>= s;
    ai >>= s;

    uint32_t p = ar * ar + ai * ai + (s < 16 ? eps >> (2 * s) : 0);

    return fixed_log2_inline(p | (p == 0)) + 2 * s * 65536;
}

/* cos(2 * pi * i / 512), Q30 */
static int32_t cos512(int i)
{
    i &= 511;
    if (i > 256)
        i = 512 - i;

    return i > 128 ? -((int32_t)c2m_cos_q15[256 - i] << 15) : ((int32_t)c2m_cos_q15[i] << 15);
}

/* Scale the coefficients so that the sum of their products with Q15 factors fits in 32 bits.
   Returns the number of bits they were shifted right by. */
static int scale_coefs(const int32_t *restrict a, int16_t *restrict a16)
{
    uint32_t sum = 0;

    for (int k = 0; k <= LPC_ORD; k++)
        sum += (uint32_t)abs32(a[k]) >> 4;

    const int shift = 21 - clz32(sum); /* the sum gets below 2^15 */
    for (int k = 0; k <= LPC_ORD; k++)
        a16[k] = (int16_t)(shift > 0 ? a[k] >> shift : a[k]);

    return shift > 0 ? shift : 0;
}

/*
  Spectrum of the LPC synthesis filter, evaluated directly instead of with two FFTs.
  Based on the DM32 decoder by Henri Lavikainen, OH6HL, and its version in codec2-vhf.

  Aw gets A(z), only its angle is correct, and Pw the power after the postfilter in Q8.
  Returns log2 of the postfilter's effect on the total energy.
*/
static int32_t lpc_spectrum(const int32_t *restrict ak, complex_t *restrict Aw, alias_i32 *restrict Pw)
{
    const int nbin = FFT_DEC / 2;
    int32_t a[LPC_ORD + 1], ag[LPC_ORD + 1];
    int16_t a16[LPC_ORD + 1];
    int32_t log_ag[FFT_DEC / 8 + 1];
    uint32_t peak = 0;
    uint64_t e_before = 0, e_after = 0;
    int shift;

    for (int k = 0; k <= LPC_ORD; k++)
    {
        a[k] = ak[k] > (1 << 29) ? (1 << 29) : ak[k] < -(1 << 29) ? -(1 << 29) : ak[k];
        ag[k] = a[k] >> k; /* gamma = 0.5 */
        if ((uint32_t)abs32(a[k]) > peak)
            peak = (uint32_t)abs32(a[k]);
    }

    /* log2 |A(z/gamma)|^2 is smooth, every 4th bin is enough and the rest is interpolated */
    shift = scale_coefs(ag, a16);
    for (int i = 0; i <= nbin / 4; i++)
    {
        int32_t re = a16[0] * (1 << 15), im = 0;

        for (int k = 1, t = 8 * i; k <= LPC_ORD; k++, t += 8 * i)
        {
            const int32_t cs = c2m_cos_sin_at((uint32_t)t);
            re += a16[k] * cos_q15(cs);
            im -= a16[k] * sin_q15(cs);
        }
        log_ag[i] = log2_power(re, im, 0) - 2 * (39 - shift) * 65536;
    }

    shift = scale_coefs(a, a16);
    const int32_t small = (int32_t)((peak >> shift) << 11); /* 1/16 of the largest coefficient */

    /* bins i and 256 - i differ only in the sign of the odd coefficients */
    for (int i = 0; i <= nbin / 2; i++)
    {
        int32_t re0 = a16[0] * (1 << 15), im0 = 0, re1 = 0, im1 = 0;

        for (int k = 1, t = 2 * i; k <= LPC_ORD; k += 2)
        {
            int32_t cs = c2m_cos_sin_at((uint32_t)t);
            re1 += a16[k] * cos_q15(cs);
            im1 -= a16[k] * sin_q15(cs);
            t += 2 * i;

            cs = c2m_cos_sin_at((uint32_t)t);
            re0 += a16[k + 1] * cos_q15(cs);
            im0 -= a16[k + 1] * sin_q15(cs);
            t += 2 * i;
        }

        for (int mirror = 0; mirror < 2; mirror++)
        {
            const int b = mirror ? nbin - i : i;
            int32_t r = mirror ? re0 - re1 : re0 + re1;
            int32_t m = mirror ? im1 - im0 : im1 + im0;
            int32_t log_a;

            if (mirror && i == nbin / 2)
                break;

            if (abs32(r) < small && abs32(m) < small)
            {
                /* close to a formant, a small difference of large terms needs full precision */
                int64_t r64 = 1 << 29, m64 = 1 << 29;

                for (int k = 1; k <= LPC_ORD; k++)
                {
                    r64 += mul64(a[k], cos512(b * k));
                    m64 -= mul64(a[k], cos512(b * k - 128));
                }
                r = a[0] + (int32_t)(r64 >> 30);
                m = (int32_t)(m64 >> 30);
                log_a = log2_power(r, m, 281474977) - 48 * 65536; /* + 1e-6 */
            }
            else
            {
                log_a = log2_power(r, m, 0) - 2 * (39 - shift) * 65536;
            }

            Aw[b].r = r;
            Aw[b].i = m;
            if (b == nbin)
                continue;

            int32_t g = log_ag[b >> 2];
            g += ((log_ag[(b >> 2) + 1] - g) * (b & 3)) >> 2;

            /* (|A(z/gamma)|^2 / |A(z)|^2)^beta / |A(z)|^2 */
            uint32_t p = fixed_exp2_inline(mul16_shr(g, LPCPF_BETA, 16) - log_a - mul16_shr(log_a, LPCPF_BETA, 16), 8);
            if (p > INT32_MAX)
                p = INT32_MAX;
            Pw[b] = (int32_t)p;
            e_after += p;
            e_before += fixed_exp2_inline(-log_a, 8);
        }
    }

    return fixed_log2(e_before | 1) - fixed_log2(e_after | 1);
}

void aks_to_mag2(
    codec2_decoder_t *c2,
    const int32_t *restrict ak,    /* LPC's */
    const model_t *restrict model, /* sinusoidal model parameters for this frame */
    int32_t E,                     /* energy term, log2 */
    int32_t *restrict A            /* amplitudes of the harmonics, Q8 */
)
{
    alias_i32 *Pw = (alias_i32 *)&c2->fft_buffer[FFT_DEC / 2 + 1];
    const int32_t step = mul_shr(model->Wo, WO_TO_BINS, 28); /* bins per harmonic, Q20 */
    const int32_t gain = E + lpc_spectrum(ak, c2->fft_buffer, Pw);
    int bin = ((step >> 1) + (1 << 19)) >> 20;

    /* Determine magnitudes */
    for (int m = 1; m <= model->L; m++)
    {
        int end = (m * step + (step >> 1) + (1 << 19)) >> 20;
        uint64_t Em = 0;

        if (end > FFT_DEC / 2)
            end = FFT_DEC / 2;
        for (; bin < end; bin++)
        {
            uint32_t p = (uint32_t)Pw[bin];
            Em += p;
            if (bin < FFT_DEC / 8) /* boost low frequencies a bit, 1.96 below 1 kHz */
                Em += p - (p >> 5) - (p >> 7);
        }

        uint32_t Am = Em ? fixed_exp2((fixed_log2(Em) + gain) >> 1, 4) : 0;
        A[m] = Am > (1 << 24) ? (1 << 24) : (int32_t)Am;
    }
}

/* Apply first harmonic LPC correction at decoder.
   This helps improve low pitch males after LPC modelling. */
void apply_lpc_correction(const model_t *restrict model, int32_t *restrict A)
{
    if (model->Wo < WO_150HZ)
        A[1] = mul16_shr(A[1], 1049, 15); /* 0.032 */
}
