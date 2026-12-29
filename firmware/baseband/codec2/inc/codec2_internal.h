#ifndef CODEC2_MOD_INTERNAL_H
#define CODEC2_MOD_INTERNAL_H

/*
  This work uses code written by David Rowe VK5DGR et al.
  https://github.com/drowe67/codec2

  Fixed-point version. All signals and parameters are integers:

    speech                  Q0
    analysis window         Q28
    windowed speech, FFT    Q16
    pitch period            Q12 samples
    Wo                      Q24 radians
    LPCs                    Q24
    energies                log2, Q16
    decoder LSPs            steps of 12.5 Hz
    decoder amplitudes      Q8
    decoder phases          2^32 is a full turn
    synthesized speech      Q8
*/

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
#ifndef _Static_assert
#define _Static_assert static_assert
#endif
#ifndef _Alignas
#define _Alignas alignas
#endif
#endif

#include "fixed.h"

#define PI_Q24 52707179
#define TWO_PI_Q24 105414357

#define BYTES_PER_FRAME 8
#define SAMPLES_PER_FRAME (2 * N_SAMP)

#define MAX_AMP 80

#define FFT_ENC 512
#define FFT_DEC 512
#define LPC_ORD 10

#define N_SAMP 80
#define M_PITCH 320
#define P_MIN 20
#define P_MAX 160
#define W0_MIN 658840  /* 2 * pi / 160, Q24 */
#define W0_MAX 5270718 /* 2 * pi / 20, Q24 */
#define NW 279
#define TW 40

#define PE_FFT_SIZE 512
#define DEC 5
#define NDEC (M_PITCH / DEC)
#define NLP_NTAP 48
#define WO_TO_BINS 1367130551 /* 512 / (2 * pi), Q24 */
#define WO_TO_PHASE 683565276  /* 2^32 / (2 * pi) */
#define WO_150HZ 1976519       /* 2 * pi * 150 / 8000, Q24 */

#define COEFF 2040109466 /* 0.95, Q31 */
#define CNLP 314573      /* 0.3, Q20 */

/* voicing decision */
#define V_THRESH 65226        /* 6 dB, Q14 */
#define ERATIO_LOW_WO 26091   /* -4 dB, Q16 */
#define WO_60HZ 790608        /* 2 * pi * 60 / 8000, Q24 */

#define WO_BITS 7
#define E_BITS 5
#define E_MIN_DB -10
#define E_MAX_DB 40
#define LSPD_SCALAR_INDEXES 10

/* the postfilter weight, (|A(z/gamma)|^2 / |A(z)|^2)^beta, uses gamma = 0.5 and beta = 0.2 */
#define LPCPF_BETA 13107         /* 0.2, Q16 */
#define LSP_DELTA1 10737418      /* 0.01, Q30 */
#define BG_THRESH 870823         /* 40 dB, log2 of power, Q16 */
#define BG_MARGIN 65312          /* 6 dB, log2 of amplitude, Q16 */
#define DB_TO_LOG2 21771         /* log2(10) / 10, Q16 */
#define LOG2_TO_DB 197283        /* 10 * log10(2), Q16 */
#define ENERGY_ZERO (-40 * 65536) /* log2 of the energy of a silent frame */

#define CODEC2_RAND_MAX 32767

/* asserts */
/* this is the exact Codec2 3200 bps configuration */
/* changing any of these parameters requires DSP math modification and buffer resizing */
_Static_assert(BYTES_PER_FRAME == 8, "Codec2 3200 only");
_Static_assert(LPC_ORD == 10, "Codec2 3200 assumes LPC_ORD == 10");
_Static_assert(MAX_AMP >= 80, "MAX_AMP must be >= 80 for Codec2 3200");
_Static_assert(FFT_ENC == 512, "Codec2 3200 assumes FFT_ENC == 512");
_Static_assert(FFT_DEC == FFT_ENC, "Encoder/decoder FFT sizes must match");
_Static_assert(PE_FFT_SIZE == 512, "Pitch estimator FFT size must be 512");
_Static_assert((M_PITCH % DEC) == 0, "M_PITCH must be divisible by DEC");
_Static_assert(NDEC == (M_PITCH / DEC), "NDEC must equal M_PITCH / DEC");
_Static_assert(NLP_NTAP == 48, "NLP FIR unrolling assumes NLP_NTAP == 48");
_Static_assert(WO_BITS <= 8, "encode_Wo() assumes <= 8-bit fields");
_Static_assert(E_BITS <= 8, "encode_energy() assumes <= 8-bit fields");
_Static_assert(TW == N_SAMP / 2, "the synthesis window is a triangle");

/* consts */
extern const uint16_t delta_lsp_cb[LPC_ORD][32];

typedef struct model_t
{
    int32_t Wo;
    int L;
    int voiced;
} model_t;

typedef struct nlp_t
{
    int32_t sq[NLP_NTAP - 1]; /* filter memory */
    int32_t sq_fir[NDEC];
    int32_t mem_x, mem_y;
    int32_t mem_r; /* rounding error of the notch filter */
} nlp_t;

typedef struct codec2_encoder_t
{
    int16_t Sn[M_PITCH];
    nlp_t nlp;

    int prev_f0_bin;

    _Alignas(8) complex_t fft_buffer[FFT_ENC + 2]; /* spectrum of 257 bins and 257 more values of scratch */
} codec2_encoder_t;

typedef struct codec2_decoder_t
{
    uint32_t next_rn;

    int32_t Sn_[N_SAMP - 1]; /* second half of the previous frame */

    uint32_t ex_phase;
    int32_t bg_est;

    model_t prev_model_dec;
    int prev_lsps_dec[LPC_ORD];
    int32_t prev_e_dec;

    _Alignas(8) complex_t fft_buffer[FFT_DEC / 2 + 1 + FFT_DEC / 4]; /* spectrum of 257 bins and 256 32-bit values */
} codec2_decoder_t;

typedef struct codec2_t
{
    codec2_encoder_t encoder;
    codec2_decoder_t decoder;
} codec2_t;

#endif /* CODEC2_MOD_INTERNAL_H */
