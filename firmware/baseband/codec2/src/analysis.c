#include "codec2_internal.h"
#include "analysis.h"
#include "util.h"
#include "fft_fixed.h"
#include "nlp.h"
#include "tables.h"

/* FFT bins per harmonic in Q20 for a pitch period in Q12, 512 * 2^32 / p */
static inline int32_t bins_per_harmonic(int32_t p)
{
	return (int32_t)shl_div(1u << 31, 10, p);
}

/* first bin of harmonic m, step is in Q20 */
static inline int harmonic_edge(int m, int32_t step)
{
	return (m * step - (step >> 1) + (1 << 19)) >> 20;
}

/* the same, but rounded up */
static inline int voicing_edge(int l, int32_t step)
{
	return (l * step - (step >> 1) + (1 << 20) - 1) >> 20;
}

static int32_t hs_pitch_refinement(int32_t p0, const alias_i64 *restrict Pw, int32_t range, int32_t pstep)
{
	int32_t pm = p0; /* pitch period that maximises E */
	int64_t Em = 0;	 /* maximum energy */
	const int L = p0 >> 13; /* number of harmonics, pi / Wo = p / 2 */

	/* Determine harmonic sum for a range of pitch values */
	for (int32_t p = p0 - range; p <= p0 + range; p += pstep)
	{
		const int32_t step = bins_per_harmonic(p);
		int32_t currentB = step + (1 << 19); // bin for current harmonic centre
		int64_t E = 0;

		// limiting m to L=PI/Wo causes problems
		// we test the same number of harmonics per candidate
		for (int m = 1; m <= L; m++)
		{
			int b = currentB >> 20;

			// early breaking causes problems
			// reading past Nyquist adds some noise that helps
			E += Pw[b <= FFT_ENC / 2 ? b : FFT_ENC - b];
			currentB += step;
		}

		/* Compare to see if this is a maximum */
		if (E > Em)
		{
			Em = E;
			pm = p;
		}
	}

	return pm;
}

static int32_t two_stage_pitch_refinement(model_t *restrict model, const alias_i64 *restrict Pw, int32_t p)
{
	/* Coarse refinement, +/- 5 samples */
	p = hs_pitch_refinement(p, Pw, 5 << 12, 1 << 12);

	/* Fine refinement, +/- 1 sample */
	p = hs_pitch_refinement(p, Pw, 1 << 12, 1 << 10);

	/* Limit range */
	if (p > P_MAX << 12)
		p = P_MAX << 12;
	if (p < P_MIN << 12)
		p = P_MIN << 12;

	model->Wo = (int32_t)shl_div(TWO_PI_Q24, 12, p);
	model->L = p >> 13;

	/* drop a harmonic at or above 0.95 pi */
	if (model->L * (40 << 12) >= 19 * p)
		model->L--;

	return p;
}

static void est_voicing_mbe(model_t *restrict model, const complex_t *restrict Sw, const alias_i64 *restrict Pw, int32_t step)
{
	/*
	   Determine the ratio of low frequency to high frequency energy,
	   voiced speech tends to be dominated by low frequency energy,
	   unvoiced by high frequency. This measure can be used to
	   determine if we have made any gross errors.
	*/
	const int l_1000hz = model->L / 4;
	const int l_2000hz = model->L / 2;
	const int l_4000hz = model->L;

	/* energies are in Q16, sums over the whole spectrum are below 2^47 */
	int64_t sig = 0, elow = 0, ehigh = 0;
	int bin = harmonic_edge(1, step);

	for (int l = 1; l <= l_4000hz; l++)
	{
		int end = harmonic_edge(l + 1, step);
		int64_t t = 0;

		if (end > FFT_ENC / 2)
			end = FFT_ENC / 2;
		for (; bin < end; bin++)
			t += Pw[bin];
		t >>= 16;

		if (l <= l_2000hz)
		{
			elow += t;
			if (l <= l_1000hz)
				sig += t;
		}
		if (l >= l_2000hz)
			ehigh += t;
	}

	int64_t error = 0; /* accumulated error between original and synthesised */

	/* Just test across the harmonics in the first 1000 Hz */
	for (int l = 1; l <= l_1000hz; l++)
	{
		const int al = voicing_edge(l, step);
		const int bl = voicing_edge(l + 1, step);
		const int centre = (l * step + (1 << 19)) >> 20;

		/* Estimate amplitude of harmonic assuming harmonic is totally voiced */
		int64_t Amr = 0, Ami = 0;
		int32_t den = 0; /* Q30, the total energy of the window is 1 */

		for (int m = al; m < bl; m++)
		{
			int32_t w = c2m_window_spectrum[abs32(m - centre)];

			Amr += mul64(Sw[m].r, w);
			Ami += mul64(Sw[m].i, w);
			den += w * w;
		}

		/* amplitudes in Q15 */
		const int32_t ar = c2m_div64_32(Amr * (1LL << 14), (uint32_t)den);
		const int32_t ai = c2m_div64_32(Ami * (1LL << 14), (uint32_t)den);

		/* Determine error between estimated harmonic and original */
		for (int m = al; m < bl; m++)
		{
			int32_t w = c2m_window_spectrum[abs32(m - centre)];
			int32_t dr = (Sw[m].r - mul16_shr(ar, w, 14) + 128) >> 8;
			int32_t di = (Sw[m].i - mul16_shr(ai, w, 14) + 128) >> 8;

			error += mul64(dr, dr) + mul64(di, di);
		}
	}

	model->voiced = sig > (error * V_THRESH) >> 14;

	/* post processing, helps clean up some voicing errors ------------------*/
	/* Look for Type 1 errors, strongly V speech that has been
	   accidentally declared UV */
	if (model->voiced == 0)
		if (elow > 10 * ehigh)
			model->voiced = 1;

	/* Look for Type 2 errors, strongly UV speech that has been
	   accidentally declared V */
	if (model->voiced == 1)
	{
		if (10 * elow < ehigh)
			model->voiced = 0;

		/* A common source of Type 2 errors is the pitch estimator
		   gives a low (50Hz) estimate for UV speech, which gives a
		   good match with noise due to the close harmoonic spacing.
		   These errors are much more common than people with 50Hz3
		   pitch, so we have just a small eratio threshold. */
		if ((elow * 65536 < ehigh * ERATIO_LOW_WO) && (model->Wo <= WO_60HZ))
			model->voiced = 0;
	}
}

static void dft_speech(complex_t *Sw, const int16_t *Sn)
{
	alias_i32 *x = (alias_i32 *)Sw;
	const int16_t *s = &Sn[M_PITCH / 2];

	/* Centre analysis window on time axis */
	x[0] = (int32_t)((mul64(s[0], (int32_t)c2m_window[NW / 2] << 13) + 2048) >> 12);
	for (int i = 1; i <= FFT_ENC / 2; i++)
	{
		int32_t a = 0, b = 0;

		if (i < NW / 2)
		{
			int32_t w = (int32_t)c2m_window[NW / 2 - i] << 13;

			a = (int32_t)((mul64(s[i], w) + 2048) >> 12);
			b = (int32_t)((mul64(s[-i], w) + 2048) >> 12);
		}

		x[i] = a;
		x[FFT_ENC - i] = b;
	}

	fft_real_512(x, Sw, &Sw[FFT_ENC / 2 + 1], 0);
}

void analyse_one_frame(codec2_encoder_t *c2, model_t *model, const int16_t *speech)
{
	complex_t *Sw = c2->fft_buffer; // reuse scratch array

	/* Read input speech */
	memmove(c2->Sn, &c2->Sn[N_SAMP], (M_PITCH - N_SAMP) * sizeof(int16_t));
	memcpy(&c2->Sn[M_PITCH - N_SAMP], speech, N_SAMP * sizeof(int16_t));

	/* Estimate pitch, the period is 8000 / f0 = 2560 / bin */
	int f0_bin = nlp(&c2->nlp, speech, &c2->prev_f0_bin, c2->fft_buffer);
	int32_t p = ((PE_FFT_SIZE * DEC) << 12) / f0_bin;

	dft_speech(Sw, c2->Sn);

	/* the FFT scratch is free now, use it for the power spectrum */
	alias_i64 *Pw = (alias_i64 *)&Sw[FFT_ENC / 2 + 1];
	for (int i = 0; i <= FFT_ENC / 2; i++)
		Pw[i] = mul64(Sw[i].r, Sw[i].r) + mul64(Sw[i].i, Sw[i].i);

	/* estimate model parameters */
	p = two_stage_pitch_refinement(model, Pw, p);
	est_voicing_mbe(model, Sw, Pw, bins_per_harmonic(p));
}
