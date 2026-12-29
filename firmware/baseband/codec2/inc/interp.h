#ifndef CODEC2_MOD_INTERP_H
#define CODEC2_MOD_INTERP_H

#include "codec2_internal.h"

void interp_Wo(model_t *interp, const model_t *prev, const model_t *next);
int32_t interp_energy(int32_t prev_e, int32_t next_e);
void interpolate_lsp(int *interp, const int *prev, const int *next);

#endif /* CODEC2_MOD_INTERP_H */
