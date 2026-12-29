#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Bundle a Cortex-M0 standalone .ppmp and Cortex-M4 .ppbb into a single
128-byte-aligned .ppmp file with a 16-byte PPBB trailer (SD + I2C compatible).

Layout:
  [0 .. app_size)                       M0 .ppmp image
  [app_size .. bb_offset)               zero pad to 128-byte boundary
  [bb_offset .. bb_offset + bb_size)    M4 .ppbb raw binary
  [bb_offset + bb_size .. total - 16)   zero pad so total is 128-byte aligned
  [total - 16 .. total)                 struct { app_size, bb_offset, bb_size, 0x50504242 }
"""

import struct
import sys
from pathlib import Path

TRAILER_MAGIC = 0x50504242  # "PPBB"
TRAILER_SIZE = 16


def align_up(value: int, align: int) -> int:
    return (value + align - 1) & ~(align - 1)


def main() -> int:
    if len(sys.argv) != 4:
        print(f"Usage: {sys.argv[0]} <app.ppmp> <baseband.ppbb> <output.ppmp>", file=sys.stderr)
        return 1

    app_bytes = Path(sys.argv[1]).read_bytes()
    bb_bytes = Path(sys.argv[2]).read_bytes()
    out_path = Path(sys.argv[3])

    app_size = len(app_bytes)
    bb_size = len(bb_bytes)
    if bb_size < 0x40:
        print(f"error: baseband image too small ({bb_size} bytes)", file=sys.stderr)
        return 1

    bb_magic = struct.unpack_from("<I", bb_bytes, 0x1C)[0]
    if bb_magic != TRAILER_MAGIC:
        print(f"error: invalid PPBB magic 0x{bb_magic:08x} in {sys.argv[2]}", file=sys.stderr)
        return 1

    bb_offset = align_up(app_size, 128)
    total_size = align_up(bb_offset + bb_size + TRAILER_SIZE, 128)
    tail_pad = total_size - (bb_offset + bb_size + TRAILER_SIZE)

    trailer = struct.pack("<IIII", app_size, bb_offset, bb_size, TRAILER_MAGIC)
    bundled = (
        app_bytes
        + bytes(bb_offset - app_size)
        + bb_bytes
        + bytes(tail_pad)
        + trailer
    )
    assert len(bundled) == total_size and (total_size % 128) == 0

    out_path.write_bytes(bundled)
    print(
        f"Bundled {out_path.name}: app={app_size}B + bb={bb_size}B -> {total_size}B "
        f"(bb_offset=0x{bb_offset:x})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
