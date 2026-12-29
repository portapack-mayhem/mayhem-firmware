# libm17

Imported from [M17-Project/libm17](https://github.com/M17-Project/libm17) by Wojciech
Kaczmarski, SP5WWP (M17 Foundation), under the GPL-2.0-or-later license in `LICENSE`.
Only the M4 PHY/FEC/framing sources are imported; build scripts, documentation, unit tests,
`payload/call.c` (implemented in `firmware/application/external/m17/ui_m17.cpp`), and
`payload/lsf.c` (handled in `firmware/common/m17_common.hpp`) are omitted.

## Imported files

    m17.c, m17.h       Frame generation and LSF/Stream/Packet Viterbi wrappers
    decode/symbols.c   RX syncword symbol patterns (not built into PM17)
    decode/viterbi.c   Reentrant Viterbi decoder (`*_ctx` API)
    encode/convol.c    Convolutional encoders and puncture patterns
    encode/symbols.c   TX dibit-to-4FSK symbol maps
    math/golay.c       Golay(24,12) encoder/decoder and LICH codec
    math/math.c        Soft-bit arithmetic helpers (not built into PM17)
    math/rrc.c         Root-raised-cosine filter taps (not built into PM17)
    payload/crc.c      CRC-16/M17 calculation
    payload/lich.c     LICH chunk extraction and unpacking
    phy/interleave.c   Bit/soft-bit QPP interleaver (not built into PM17)
    phy/randomize.c    Decorrelating randomizer sequence
    phy/slice.c        Soft symbol slicing, derandomizing, and deinterleaving (not built into PM17)
    phy/sync.c         M17 syncword constants

Imported at upstream tag `v1.4.5`, commit `c749bb409c624baf3c189156c1c930630e981db1`
(2026-12-09, "Bump version to 1.4.5").

## Local changes

To fit both Codec 2 (encode + decode) and M17 TX/RX within PortaPack Mayhem's 40 KiB
external app (`m4_code`) ceiling, one read-only table was compacted with bit-exact results:

- `m17.h`, `m17.c`, `phy/interleave.c`, `phy/slice.c`: replaced the 736-byte
  `intrl_seq[368]` lookup table with the closed-form M17 QPP interleaver formula
  `m17_intrl_idx(i) = (45 * i + ((i & 1) ? 92 : 0)) % 368`.

No other file differs from upstream. `.clang-format` disables reformatting in this
directory so future imports remain clean.

The PortaPack DSP and baseband glue live one level up in `firmware/baseband/m17_dsp.*` and
`firmware/baseband/proc_m17.*`.
