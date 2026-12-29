#ifndef CODEC2_MOD_NLP_H
#define CODEC2_MOD_NLP_H

#include "codec2_internal.h"

int nlp(
    nlp_t *restrict nlp,
    const int16_t *restrict Sn, /* new input speech, N_SAMP samples */
    int *restrict prev_f0_bin,  /* previous pitch, memory for pitch tracking */
    complex_t *restrict buf     /* scratch, FFT_ENC + 2 values */
);

void nlp_init(nlp_t *nlp);

#endif /* CODEC2_MOD_NLP_H */
