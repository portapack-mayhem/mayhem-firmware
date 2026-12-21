#!/usr/bin/env bash
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
firmware="$(cd "$here/../.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"; mkdir tests
for test in test_core test_group_filter test_trunk test_p2_plan test_p2; do
  "${CXX:-g++}" -O2 -I "$firmware/common" "$here/$test.cpp" -o "$test"
  "./$test"
done
codec="$firmware/baseband/p25_codec"
for f in mbelib ambe3600x2450 ecc; do
  "${CC:-gcc}" -O2 -I "$codec" -c "$codec/$f.c" -o "$f.o"
done
"${CXX:-g++}" -O2 -I "$firmware/common" -I "$codec" "$here/test_p2_audio.cpp" mbelib.o ambe3600x2450.o ecc.o -lm -o test_p2_audio
./test_p2_audio synthetic_audio.pcm
