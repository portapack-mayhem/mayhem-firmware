#ifndef CODEC2_MOD_FFT_FIXED_H
#define CODEC2_MOD_FFT_FIXED_H

#include "fixed.h"

/*
  Forward FFT of 512 real samples, not scaled.

  in:      512 samples, the sum of their magnitudes has to be below 2^31
  out:     bins 0 to 256, can be the same memory as the input
  scratch: 256 complex values, separate from the input and the output
  head:    only the first 64 samples can be other than zero
*/
void fft_real_512(const alias_i32 *in, complex_t *out, complex_t *scratch, int head);

#endif /* CODEC2_MOD_FFT_FIXED_H */
