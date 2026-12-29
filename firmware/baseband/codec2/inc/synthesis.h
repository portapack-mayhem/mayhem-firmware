#ifndef CODEC2_MOD_SYNTHESIS_H
#define CODEC2_MOD_SYNTHESIS_H

#include <stdint.h>
#include "codec2_internal.h"

void synthesise_one_frame(
    codec2_decoder_t *c2,
    int16_t *speech,
    const model_t *model,
    const int32_t *A
);

#endif /* CODEC2_MOD_SYNTHESIS_H */
