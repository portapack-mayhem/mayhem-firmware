#include "codec2_internal.h"
#include "synthesis.h"
#include "tables.h"
#include "util.h"

/* Update the background noise estimate in unvoiced frames.
   Returns the amplitude below which the harmonics of a voiced frame are noise. */
static uint32_t postfilter(codec2_decoder_t *restrict c2, const model_t *restrict model, const int32_t *restrict A)
{
	if (model->voiced)
		return fixed_exp2(c2->bg_est / 2 + BG_MARGIN, 8);

	/* determine average energy across spectrum */
	int64_t sum = 0;
	for (int m = 1; m <= model->L; m++)
		sum += mul64(A[m], A[m]);

	int32_t e = ENERGY_ZERO;
	if (sum > 0)
		e = fixed_log2((uint64_t)sum) - 16 * 65536 - fixed_log2((uint64_t)model->L);

	/* If beneath threshold, update bg estimate.  The idea
	   of the threshold is to prevent updating during high level
	   speech. */
	if (e < BG_THRESH)
		c2->bg_est += (e - c2->bg_est) / 10;

	return 0;
}

static void ear_protection(int32_t *in_out, int n)
{
	const int32_t limit = 30000 << 8;
	int32_t max_abs = 0;

	/* find maximum sample in frame */
	for (int i = 0; i < n; i++)
	{
		int32_t tmp = abs32(in_out[i]);
		if (tmp > max_abs)
			max_abs = tmp;
	}

	if (max_abs <= limit)
		return; // nothing to do here

	/* If we are x dB over set point we reduce level by 2x dB, this
	   attenuates major excursions in amplitude (likely to be caused
	   by bit errors) more than smaller ones */
	int32_t gain = c2m_div64_32((int64_t)limit << 15, (uint32_t)max_abs);
	gain = (gain * gain) >> 15;

	for (int i = 0; i < n; i++)
		in_out[i] = mul16_shr(in_out[i], gain, 15);
}

typedef struct harmonic_t
{
	int32_t ac_as; /* a cos(phi) in the low half, a sin(phi) in the high half */
	int32_t step;  /* 1024ths of a turn per sample */
} __attribute__((may_alias)) harmonic_t;

/*
  Prepare the harmonics. The amplitudes are scaled to have a sum below 2^15, then their products
  with Q15 factors can be summed in 32 bits.

  Returns the number of harmonics. shift is the number of bits to shift the sums right by to get Q8.
*/
static int prepare_harmonics(
	codec2_decoder_t *restrict c2,
	const model_t *restrict model,
	const int32_t *restrict A,
	harmonic_t *restrict h,
	int *restrict shift)
{
	const complex_t *Aw = c2->fft_buffer;
	const uint32_t noise = postfilter(c2, model, A);
	const int32_t step = mul_shr(model->Wo, WO_TO_BINS, 28); /* bins per harmonic, Q20 */
	uint32_t sum = 1;
	int count = 0;

	/* excitation phase of the first harmonic */
	c2->ex_phase += (uint32_t)mul_shr(model->Wo, WO_TO_PHASE, 24) * N_SAMP;

	for (int m = 1; m <= model->L; m++)
		sum += (uint32_t)A[m];
	const int s = 17 - clz32(sum);

	for (int m = 1; m <= model->L; m++)
	{
		int b = (m * step + (1 << 19)) >> 20;
		if (b > FFT_DEC / 2 - 1)
			b = FFT_DEC / 2 - 1;

		/* Phase, 2^32 is a full turn. Harmonics weaker than the background noise get a random one,
		   the others get the phase of the excitation and of the filter 1 / A(z). */
		uint32_t phi = c2->ex_phase * (uint32_t)m;
		const int is_noise = model->voiced && (uint32_t)A[m] < noise;

		if (!model->voiced || is_noise)
			phi = (uint32_t)codec2_rand(&c2->next_rn) * (UINT32_MAX / CODEC2_RAND_MAX);

		const int32_t a = s > 0 ? (A[m] + (1 << (s - 1))) >> s : A[m] * (1 << -s);
		if (a == 0)
			continue;

		if (!is_noise)
			phi += fixed_atan2(-Aw[b].i, Aw[b].r);

		/* interpolate between table entries */
		const int32_t cs0 = c2m_cos_sin_at(phi >> 22);
		const int32_t cs1 = c2m_cos_sin_at((phi >> 22) + 1u);
		const int32_t frac = (int32_t)((phi >> 7) & 0x7FFF);
		const int32_t cos_phi = cos_q15(cs0) + (((cos_q15(cs1) - cos_q15(cs0)) * frac) >> 15);
		const int32_t sin_phi = sin_q15(cs0) + (((sin_q15(cs1) - sin_q15(cs0)) * frac) >> 15);
		const int32_t ac = (a * cos_phi + (1 << 14)) >> 15;
		const int32_t as = (a * sin_phi + (1 << 14)) >> 15;

		h[count].ac_as = (int32_t)((uint32_t)as << 16 | ((uint32_t)ac & 0xFFFF));
		h[count].step = 2 * b;
		count++;
	}

	/* a harmonic is a pair of bins, which doubles its amplitude */
	*shift = 14 - s;

	return count;
}

/*
  Sum the harmonics for samples -79 to 79 around the centre of the frame, the rest is outside of the
  synthesis window. With C = a cos(phi) cos(wn) and S = a sin(phi) sin(wn), sample n is C - S and
  sample -n is C + S, so both are found at once. The idea to do this instead of an inverse FFT comes
  from the DM32 decoder by Henri Lavikainen, OH6HL.
*/
static void sum_harmonics(const harmonic_t *restrict h, int count, alias_i32 *restrict after, alias_i32 *restrict before)
{
	const harmonic_t *end = h + count;

	for (int n = 0; n < N_SAMP; n++)
	{
		int32_t d = 0, s = 0;

		for (const harmonic_t *p = h; p < end; p++)
			dual_mac(&d, &s, p->ac_as, c2m_cos_sin_at((uint32_t)(p->step * n)));

		after[n] = d;
		before[n] = s;
	}
}

/* sample i of the synthesis window (a triangle of 160 samples) times x, in Q8 */
static inline int32_t windowed(int32_t x, int i, int shift)
{
	x = mul16_shr(x, (i <= N_SAMP ? i : 2 * N_SAMP - i) * 2048 / 5, 15);

	return shift > 0 ? (x + (1 << (shift - 1))) >> shift : sat32((int64_t)x * (1 << -shift));
}

void synthesise_one_frame(
	codec2_decoder_t *c2,
	int16_t *speech,
	const model_t *model,
	const int32_t *A)
{
	/* the spectrum is not needed when the harmonics are ready, the samples can overwrite it */
	harmonic_t *h = (harmonic_t *)&c2->fft_buffer[FFT_DEC / 2 + 1];
	alias_i32 *after = (alias_i32 *)c2->fft_buffer;
	alias_i32 *before = &after[N_SAMP];
	int32_t out[N_SAMP];
	int shift;

	const int count = prepare_harmonics(c2, model, A, h, &shift);
	sum_harmonics(h, count, after, before);

	/* Overlap add to previous samples */
	for (int i = 0; i < N_SAMP; i++)
	{
		int64_t x = windowed(before[N_SAMP - 1 - i], i, shift);

		if (i < N_SAMP - 1)
			x += c2->Sn_[i];

		/* leave some room, ear_protection() deals with the rest */
		out[i] = x > INT32_MAX ? INT32_MAX : x < -INT32_MAX ? -INT32_MAX : (int32_t)x;
	}

	/* the second half waits for the next frame */
	for (int n = 1; n < N_SAMP; n++)
		c2->Sn_[n - 1] = windowed(after[n], N_SAMP - 1 + n, shift);

	ear_protection(out, N_SAMP);

	for (int i = 0; i < N_SAMP; i++)
	{
		int32_t x = out[i] / 256;

		speech[i] = (int16_t)(x > 32767 ? 32767 : x < -32767 ? -32767 : x);
	}
}
