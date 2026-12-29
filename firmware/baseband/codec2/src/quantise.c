#include "codec2_internal.h"
#include "quantise.h"
#include "util.h"

static inline unsigned int binary_to_gray(unsigned int x)
{
	return x ^ (x >> 1);
}

static inline unsigned int gray_to_binary(unsigned int g)
{
	g ^= g >> 16;
	g ^= g >> 8;
	g ^= g >> 4;
	g ^= g >> 2;
	g ^= g >> 1;
	return g;
}

void pack(
	uint8_t *bitArray,		/* The output bit array. */
	unsigned int *bitIndex, /* Index into the string in BITS, not bytes. */
	unsigned int field,		/* The bit field to be packed. */
	unsigned int fieldWidth /* Width of the field in BITS, not bytes. */
)
{
	/* Convert to Gray code if multi-bit */
	if (fieldWidth > 1)
		field = binary_to_gray(field);

	do
	{
		unsigned int bI = *bitIndex;
		unsigned int bitsLeft = 8 - (bI & 0x7);
		unsigned int sliceWidth = bitsLeft < fieldWidth ? bitsLeft : fieldWidth;
		unsigned int wordIndex = bI >> 3;

		bitArray[wordIndex] |=
			(uint8_t)((field >> (fieldWidth - sliceWidth)) << (bitsLeft - sliceWidth));

		*bitIndex = bI + sliceWidth;
		fieldWidth -= sliceWidth;

	} while (fieldWidth != 0);
}

int unpack(
	const uint8_t *bitArray, /* The input bit string. */
	unsigned int *bitIndex,	 /* Index into the string in BITS, not bytes. */
	unsigned int fieldWidth	 /* Width of the field in BITS, not bytes. */
)
{
	static const uint8_t mask8[9] = {
		0x00, 0x01, 0x03, 0x07, 0x0F,
		0x1F, 0x3F, 0x7F, 0xFF};

	unsigned int field = 0;
	unsigned int origWidth = fieldWidth;

	do
	{
		unsigned int bI = *bitIndex;
		unsigned int bitsLeft = 8 - (bI & 0x7);
		unsigned int sliceWidth = bitsLeft < fieldWidth ? bitsLeft : fieldWidth;

		field |= (((bitArray[bI >> 3] >> (bitsLeft - sliceWidth)) &
				   mask8[sliceWidth])
				  << (fieldWidth - sliceWidth));

		*bitIndex = bI + sliceWidth;
		fieldWidth -= sliceWidth;
	} while (fieldWidth != 0);

	return (origWidth > 1) ? gray_to_binary(field) : field;
}

int encode_Wo(int32_t Wo, uint8_t bits)
{
	const int Wo_levels = 1 << bits;
	const int32_t range = W0_MAX - W0_MIN;
	int32_t x = Wo - W0_MIN;

	if (x < 0)
		x = 0;

	int index = (int)((x * (2 * Wo_levels) + (uint32_t)range) / (uint32_t)(2 * range));

	if (index > Wo_levels - 1)
		index = Wo_levels - 1;

	return index;
}

int32_t decode_Wo(int index, int bits)
{
	// note: the return value should be
	// `W0_MIN + step * (index + 0.5)`
	// to achieve symmetry with the encoder,
	// but for some reason, it lowers ViSQOL MOS slightly
	return W0_MIN + (((W0_MAX - W0_MIN) * index) >> bits);
}

int encode_energy(int32_t e, int bits)
{
	const int e_levels = 1 << bits;
	const int32_t range = (E_MAX_DB - E_MIN_DB) * 65536;
	int32_t x = mul_shr(e, LOG2_TO_DB, 16) - E_MIN_DB * 65536;

	if (x < 0)
		x = 0;
	if (x > range)
		x = range;

	int index = (int)(((uint32_t)x * (uint32_t)(2 * e_levels) + (uint32_t)range) / (uint32_t)(2 * range));

	if (index > e_levels - 1)
		index = e_levels - 1;

	return index;
}

int32_t decode_energy(int index, int bits)
{
	int32_t e_db = E_MIN_DB * 65536 + (((E_MAX_DB - E_MIN_DB) * 65536 * index) >> bits);

	return mul_shr(e_db, DB_TO_LOG2, 16);
}

/* number of whole 12.5 Hz steps below the frequency given as its cosine in Q30 */
static int lsp_steps(int32_t x)
{
	int lo = 0, hi = 320;

	while (lo + 1 < hi)
	{
		int mid = (lo + hi) >> 1;
		if (x <= lsp_cos(mid))
			lo = mid;
		else
			hi = mid;
	}

	return lo;
}

/* Closed-form equivalent of delta_lsp_cb[i][k] / 25 (bit-exact across all 10x32 entries):
   rows 0..2 and 6..9 step by 25 Hz (k + 1); rows 3..5 step by 25 Hz up to k = 7, then 50 Hz. */
static inline int delta_lsp_step(int i, int k)
{
	return (i >= 3 && i <= 5 && k > 7) ? (2 * k - 6) : (k + 1);
}

void encode_lspds_scalar(int *indexes, const int32_t *lsp)
{
	int last_q = 0;

	for (int i = 0; i < LPC_ORD; i++)
	{
		/* All codebook values are multiples of 25 Hz, so the borders between them are
		   multiples of 12.5 Hz. It is enough to know between which two of them the LSP is.
		   That is found with a table of cosines, no acos() is needed. */
		int target = lsp_steps(lsp[i]) - last_q;

		// given the Poisson-like probability density function of the LSF indices
		// and strictly monotonic codebooks,
		// it seems reasonable to use binary search
		int lo = 0, hi = 32;
		while (lo + 1 < hi)
		{
			int mid = (lo + hi) >> 1;
			if (delta_lsp_step(i, mid - 1) + delta_lsp_step(i, mid) <= target)
				lo = mid;
			else
				hi = mid;
		}

		indexes[i] = lo;
		last_q += delta_lsp_step(i, lo) * 2;
	}
}

void decode_lspds_scalar(int *lsp_, const int *indexes)
{
	int lsp = 0;

	for (int i = 0; i < LPC_ORD; i++)
	{
		lsp += delta_lsp_step(i, indexes[i]) * 2;
		lsp_[i] = lsp;
	}
}
