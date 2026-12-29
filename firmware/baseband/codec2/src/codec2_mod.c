#include "codec2_mod.h"
#include "codec2_internal.h"
#include "analysis.h"
#include "synthesis.h"
#include "nlp.h"
#include "lpc.h"
#include "interp.h"
#include "quantise.h"
#include "util.h"

void codec2_init(codec2_t *c2)
{
	codec2_encoder_init(&c2->encoder);
	codec2_decoder_init(&c2->decoder);
}

void codec2_encoder_init(codec2_encoder_t *c2)
{
	for (int i = 0; i < M_PITCH; i++)
		c2->Sn[i] = 1;

	c2->prev_f0_bin = 16; /* 50 Hz */

	nlp_init(&c2->nlp);
}

void codec2_decoder_init(codec2_decoder_t *c2)
{
	c2->next_rn = 1;

	memset(c2->Sn_, 0, sizeof(c2->Sn_));

	c2->bg_est = 0;
	c2->ex_phase = 0;

	c2->prev_model_dec.Wo = W0_MIN;
	c2->prev_model_dec.L = PI_Q24 / c2->prev_model_dec.Wo;
	c2->prev_model_dec.voiced = 0;

	for (int i = 0; i < LPC_ORD; i++)
		c2->prev_lsps_dec[i] = i * 320 / (LPC_ORD + 1);

	c2->prev_e_dec = 0;
}

void codec2_encode(codec2_encoder_t *c2, uint8_t *bits, const int16_t *speech)
{
	model_t model = {0};
	int32_t lsps[LPC_ORD];
	int32_t e;
	int Wo_index, e_index;
	int lspd_indexes[LPC_ORD];
	unsigned int nbit = 0;

	memset(bits, 0, BYTES_PER_FRAME); // 64 bits

	/* first 10ms analysis frame - we just want voicing */
	analyse_one_frame(c2, &model, speech);
	pack(bits, &nbit, model.voiced, 1);

	/* second 10ms analysis frame */
	analyse_one_frame(c2, &model, &speech[N_SAMP]);
	pack(bits, &nbit, model.voiced, 1);
	Wo_index = encode_Wo(model.Wo, WO_BITS);
	pack(bits, &nbit, Wo_index, WO_BITS);

	speech_to_uq_lsps(c2, lsps, &e);
	e_index = encode_energy(e, E_BITS);

	pack(bits, &nbit, e_index, E_BITS);

	encode_lspds_scalar(lspd_indexes, lsps);
	for (int i = 0; i < LSPD_SCALAR_INDEXES; i++)
	{
		pack(bits, &nbit, lspd_indexes[i], 5); // codebook indices are 5 bits
	}
}

void codec2_decode(codec2_decoder_t *c2, int16_t *speech, const uint8_t *bits)
{
	model_t model[2] = {0};
	int lspd_indexes[LPC_ORD];
	int lsps[2][LPC_ORD];
	int Wo_index, e_index;
	int32_t e[2];
	int32_t ak[LPC_ORD + 1];
	int32_t A[MAX_AMP + 1]; /* amplitudes of the harmonics */

	/* unpack bits from channel ------------------------------------*/
	unsigned int nbit = 0;
	/* this will partially fill the model params for the 2 x 10ms
	   frames */
	model[0].voiced = unpack(bits, &nbit, 1);
	model[1].voiced = unpack(bits, &nbit, 1);

	Wo_index = unpack(bits, &nbit, WO_BITS);
	model[1].Wo = decode_Wo(Wo_index, WO_BITS);
	model[1].L = PI_Q24 / model[1].Wo;

	e_index = unpack(bits, &nbit, E_BITS);
	e[1] = decode_energy(e_index, E_BITS);

	for (int i = 0; i < LSPD_SCALAR_INDEXES; i++)
	{
		lspd_indexes[i] = unpack(bits, &nbit, 5); // codebook indices are 5 bits
	}
	decode_lspds_scalar(&lsps[1][0], lspd_indexes);

	/* interpolate ------------------------------------------------*/
	/* Wo and energy are sampled every 20ms, so we interpolate just 1
	   10ms frame between 20ms samples */
	interp_Wo(&model[0], &c2->prev_model_dec, &model[1]);
	e[0] = interp_energy(c2->prev_e_dec, e[1]);

	/* LSPs are sampled every 20ms so we interpolate the frame in
	   between, then recover spectral amplitudes */
	interpolate_lsp(&lsps[0][0], c2->prev_lsps_dec, &lsps[1][0]);

	for (int i = 0; i < 2; i++)
	{
		lsp_to_lpc(&lsps[i][0], ak);
		aks_to_mag2(c2, ak, &model[i], e[i], A);
		apply_lpc_correction(&model[i], A);
		synthesise_one_frame(c2, &speech[N_SAMP * i], &model[i], A);
	}

	/* update memories for next frame ----------------------------*/
	c2->prev_model_dec = model[1];
	c2->prev_e_dec = e[1];
	for (int i = 0; i < LPC_ORD; i++)
		c2->prev_lsps_dec[i] = lsps[1][i];
}
