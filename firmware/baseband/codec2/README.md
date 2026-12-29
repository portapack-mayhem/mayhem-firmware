# Codec2-mod (fixed-point)

Imported from [M17-Project/Codec2-mod](https://github.com/M17-Project/Codec2-mod)
(`fixed-point` branch), derived from David Rowe's (VK5DGR) Codec 2 3200 bps vocoder, under
the LGPL-2.1 license in `LICENSE`.

## Imported files

    inc/*.h            Fixed-point Codec 2 headers and public `codec2_mod.h` API
    src/analysis.c     Harmonic analysis and sinusoidal modeling
    src/codec2_mod.c   Top-level 3200 bps encoder/decoder state and frame codec
    src/delta_lsp_cb.c Delta-LSP quantization codebooks (not built into PM17)
    src/fft_fixed.c    512-point fixed-point real FFT
    src/interp.c       Frame parameter interpolation
    src/lpc.c          Autocorrelation, Levinson-Durbin LPC, and LSP conversion
    src/nlp.c          Non-linear pitch estimator
    src/quantise.c     LSP, pitch, energy, and voicing quantization
    src/synthesis.c    Sinusoidal speech synthesis
    src/tables.c       Fixed-point math and window lookup tables
    src/util.c         Fixed-point log2, exp2, atan2, LSP cosine, and division helpers

Imported from upstream `fixed-point` branch at commit
`63e7f6bbaf465ea9c2f803a39e92ece006137c27` (2026-12-24, "fixed-point implementation").

## Local changes

- `inc/codec2_internal.h`: added `#ifdef __cplusplus` compatibility shims for
  `_Static_assert` and `_Alignas` so `proc_m17.hpp` can embed `codec2_encoder_t` and
  `codec2_decoder_t` in a static half-duplex union with zero heap allocation.
- `inc/util.h`, `src/util.c`, `src/analysis.c`, `src/lpc.c`, `src/synthesis.c`: added
  `c2m_div64_32()` and replaced 64-by-32 integer divisions with it to avoid pulling libgcc's
  large `__aeabi_ldivmod` runtime helper into the 40 KiB external app image.
- `inc/tables.h`, `inc/util.h`, `src/tables.c`, `src/util.c`, `src/analysis.c`,
  `src/fft_fixed.c`, `src/lpc.c`, `src/synthesis.c`: compacted read-only lookup tables to
  fit within the PortaPack `m4_code` ceiling:
  - `c2m_window[140]` narrowed from `int32_t` to `uint8_t` (max value 142, bit-exact).
  - `c2m_cos_sin` (1024-entry full table) replaced by quarter-wave `c2m_cos_q15[129]` +
    `c2m_cos_sin_at()` (`<= 1 LSB` in Q15), also reused by `lsp_cos()` (removing
    `c2m_lsp_cos[161]`, max error `~5e-5` in Q30).
  - `c2m_atan`, `c2m_log2`, and `c2m_exp2` compacted to 33-entry linearly interpolated tables
    (max error `~8e-5 rad` / `0.6 Hz` at 48 kHz for `atan2`, `< 2e-4` for `log2`, `< 6e-5`
    relative for `exp2`).
  - `delta_lsp_cb[10][32]` (640 B) replaced in `src/quantise.c` by its bit-exact closed-form
    step formula `delta_lsp_step(i, k)` (rows 3..5 double step size above `k = 7`).

No other file differs from upstream. `.clang-format` disables reformatting in this
directory so future imports remain clean.

The PortaPack baseband integration lives one level up in `firmware/baseband/proc_m17.*`.
