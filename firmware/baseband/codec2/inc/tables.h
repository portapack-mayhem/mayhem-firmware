#ifndef CODEC2_MOD_TABLES_H
#define CODEC2_MOD_TABLES_H

#include <stdint.h>

/* all tables are constant and are read directly from flash */

extern const uint8_t c2m_window[140];
extern const int16_t c2m_window_spectrum[16];
extern const int16_t c2m_nlp_window[32];
extern const int32_t c2m_nlp_fir[24];
extern const int32_t c2m_bw_gamma[11];
extern const int16_t c2m_cos_q15[129];
extern const uint32_t c2m_atan[33];
extern const int32_t c2m_log2[33];
extern const uint32_t c2m_exp2[33];

int32_t c2m_cos_sin_at(uint32_t idx);

/* cos and sin of i / 1024 of a turn, Q15 */
static inline int32_t cos_q15(int32_t cs)
{
    return (int16_t)cs;
}

static inline int32_t sin_q15(int32_t cs)
{
    return cs >> 16;
}

#endif /* CODEC2_MOD_TABLES_H */
