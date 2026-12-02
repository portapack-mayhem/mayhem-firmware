# wspr_lib

WSPR protocol decoding for PortaPack Mayhem. Protocol references:

- **"The WSPR Coding Process"**, Andy Talbot (G4JNT), 2009. HTML translation:
  <https://swharden.com/software/FSKview/wspr> (original PDF:
  `wspr_coding_process.pdf` at the same site). Source of the packing formulas,
  the convolutional polynomials, the bit-reversal interleave description and
  the sync vector table.
- **ganymedeham.blogspot.com**, "Arduino WSPR symbol generator" (2015-04):
  <http://ganymedeham.blogspot.com/2015/04/arduino-wspr-symbol-generator.html>
  — an independent copy of the sync vector, used to cross-check the G4JNT
  table bit for bit (they agree on all 162 entries; the swharden rendering has
  one typo, `0.0` for `0,0`, in the last row).
- **Hackaday.io "Careless WSPR"**, log "Encoding WSPRs":
  <https://hackaday.io/project/166875-careless-wspr/log/167301-encoding-wsprs>
  — confirms the polynomial values `0xF2D05351` / `0xE4613C47`, K=32, r=1/2.
- **Wikipedia, "WSPR (amateur radio software)"** — timing, bit allocation
  (28 + 15 + 5 + 2 = 50), decode threshold, start-of-transmission rule
  (1 s into even UTC minutes).

## Files

- `wspr_constants.h` contains the protocol constants.
- `wspr_decode.cpp` contains the sync vector, scanner, and decoder. It
  re-encodes candidate payloads internally for RX agreement checks.
- `wspr_unpack.cpp` validates and unpacks standard WSPR payloads.

## Validation

- Sync vector: two independent published copies compared bit by bit (162
  entries, 63 ones).
- One protocol detail the documentation leaves ambiguous: the convolutional
  shift registers start at zero, so the polynomial values are tap masks and
  not initial register states (the G4JNT wording "Register 0: 0xF2D05351"
  reads both ways; the preloaded variant does not decode).

## License

All files carry the standard GPL-2.0-or-later PortaPack header.
