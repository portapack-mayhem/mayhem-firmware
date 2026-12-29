#ifndef CODEC2_MOD_QUANTISE_H
#define CODEC2_MOD_QUANTISE_H

#include <stdint.h>

void pack(uint8_t *bitArray, unsigned int *bitIndex,
          unsigned int field, unsigned int fieldWidth);

int unpack(const uint8_t *bitArray, unsigned int *bitIndex,
           unsigned int fieldWidth);

int encode_Wo(int32_t Wo, uint8_t bits);
int32_t decode_Wo(int index, int bits);
int encode_energy(int32_t e, int bits);
int32_t decode_energy(int index, int bits);
void encode_lspds_scalar(int *indexes, const int32_t *lsp);
void decode_lspds_scalar(int *lsp_, const int *indexes);

#endif /* CODEC2_MOD_QUANTISE_H */
