#include "codec2_internal.h"
#include "fft_fixed.h"
#include "nlp.h"
#include "tables.h"

/* the pitch is a bin of a 2560-point spectrum (512 points after decimation by 5), f0 = bin * 3.125 Hz */
#define BIN_MIN (PE_FFT_SIZE * DEC / P_MAX)
#define BIN_MAX (PE_FFT_SIZE * DEC / P_MIN)

static int post_process_sub_multiples(const alias_i64 *Fw, int64_t gmax, int gmax_bin, int prev_f0_bin)
{
    int cmax_bin = gmax_bin;

    /* post process estimate by searching submultiples */
    for (int mult = 2; gmax_bin / mult >= BIN_MIN; mult++)
    {
        int b = gmax_bin / mult; /* determine search interval */
        int bmin = 4 * b / 5;    /* 0.8 b */
        int bmax = 6 * b / 5;    /* 1.2 b */
        if (bmin < BIN_MIN)
            bmin = BIN_MIN;

        /* lower threshold to favour previous frames pitch estimate,
            this is a form of pitch tracking */
        int64_t thresh = (mul64((int32_t)(gmax >> 31), CNLP) << 11) +
                         (mul64((int32_t)(gmax & INT32_MAX), CNLP) >> 20);
        if ((prev_f0_bin > bmin) && (prev_f0_bin < bmax))
            thresh >>= 1;

        int64_t lmax = 0;
        int lmax_bin = bmin;
        for (b = bmin; b <= bmax; b++) /* look for maximum in interval */
        {
            if (Fw[b] > lmax)
            {
                lmax = Fw[b];
                lmax_bin = b;
            }
        }

        if (lmax > thresh && lmax > Fw[lmax_bin - 1] && lmax > Fw[lmax_bin + 1])
            cmax_bin = lmax_bin;
    }

    return cmax_bin;
}

int nlp(
    nlp_t *restrict nlp,
    const int16_t *restrict Sn, /* new input speech, N_SAMP samples */
    int *restrict prev_f0_bin,  /* previous pitch, memory for pitch tracking */
    complex_t *restrict buf     /* scratch, FFT_ENC + 2 values */
)
{
    const int n = N_SAMP / DEC;
    alias_i32 *sq = (alias_i32 *)buf;

    memcpy(sq, nlp->sq, sizeof(nlp->sq));

    /* square latest input samples and apply the notch filter at DC */
    for (int i = 0; i < N_SAMP; i++)
    {
        int32_t x = Sn[i] * Sn[i];

        /* the rounding error is carried over to the next sample, otherwise it would appear as DC */
        int64_t acc = mul64(nlp->mem_y, COEFF) + nlp->mem_r;
        nlp->mem_r = (int32_t)(acc & INT32_MAX);
        nlp->mem_y = sat32((int64_t)x - nlp->mem_x + (acc >> 31));
        nlp->mem_x = x;

        sq[NLP_NTAP - 1 + i] = sat32((int64_t)nlp->mem_y + 1);
    }

    /* decimating FIR filter */
    memmove(nlp->sq_fir, nlp->sq_fir + n, (NDEC - n) * sizeof(int32_t));

    for (int i = 0; i < n; i++)
    {
        const alias_i32 *a = &sq[DEC * i];
        const alias_i32 *b = &sq[DEC * i + NLP_NTAP - 1];
        int64_t acc = 1 << 19;

        for (int j = 0; j < NLP_NTAP / 2; j++)
        {
            acc += mul64(*a++, c2m_nlp_fir[j]);
            acc += mul64(*b--, c2m_nlp_fir[j]);
        }

        nlp->sq_fir[NDEC - n + i] = sat32(acc >> 20);
    }

    memcpy(nlp->sq, &sq[N_SAMP], sizeof(nlp->sq));

    /* Window and DFT. The sum of the window is below 2^20 (Q15), the FFT needs a sum of the input
       magnitudes below 2^31. All decisions are based on ratios, so any scale will do. */
    uint32_t peak = 1;
    for (int i = 0; i < NDEC; i++)
        peak |= (uint32_t)abs32(nlp->sq_fir[i]);

    int shift = 21 - clz32(peak);
    if (shift < 0)
        shift = 0;

    alias_i32 *in = (alias_i32 *)buf;
    for (int i = 0; i < NDEC / 2; i++)
    {
        in[i] = (int32_t)(mul64(nlp->sq_fir[i], c2m_nlp_window[i]) >> shift);
        in[NDEC - 1 - i] = (int32_t)(mul64(nlp->sq_fir[NDEC - 1 - i], c2m_nlp_window[i]) >> shift);
    }

    fft_real_512(in, buf, &buf[FFT_ENC / 2 + 1], 1);

    /* power spectrum, the search looks also at the neighbours of the bins in range */
    alias_i64 *Fw = (alias_i64 *)&buf[FFT_ENC / 2 + 1];
    for (int i = BIN_MIN - 1; i <= BIN_MAX + 1; i++)
        Fw[i] = mul64(buf[i].r, buf[i].r) + mul64(buf[i].i, buf[i].i);

    /* find global peak */
    int64_t gmax = 0;
    int gmax_bin = BIN_MIN;
    for (int i = BIN_MIN; i <= BIN_MAX; i++)
    {
        if (Fw[i] > gmax)
        {
            gmax = Fw[i];
            gmax_bin = i;
        }
    }

    *prev_f0_bin = post_process_sub_multiples(Fw, gmax, gmax_bin, *prev_f0_bin);

    return *prev_f0_bin;
}

void nlp_init(nlp_t *nlp)
{
    memset(nlp, 0, sizeof(*nlp));
}
