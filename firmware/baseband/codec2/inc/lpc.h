#ifndef CODEC2_MOD_LPC_H
#define CODEC2_MOD_LPC_H

#include "codec2_internal.h"

void aks_to_mag2(
    codec2_decoder_t *c2,
    const int32_t *restrict ak,
    const model_t *restrict model,
    int32_t E,
    int32_t *restrict A);

void speech_to_uq_lsps(
    codec2_encoder_t *c2,
    int32_t *restrict lsp,
    int32_t *restrict energy);

void lsp_to_lpc(
    const int *restrict lsp,
    int32_t *restrict ak);

void apply_lpc_correction(const model_t *restrict model, int32_t *restrict A);

#endif /* CODEC2_MOD_LPC_H */
