// SPDX-License-Identifier: GPL-3.0-or-later
// ISCH generator basis, DUID codewords and AMBE interleave derived from
// OP25 (Max H. Parke KA1RBI; see p25p2_isch, p25p2_duid, p25p2_vf).
#pragma once
#include <stdint.h>
namespace p25mon {
constexpr uint64_t isch_base=0x184229d461ULL;
constexpr uint64_t isch_basis[7]={0x343d8597ULL,0x58cbaa4eULL,0x9da3a171ULL,0x9048d9b72ULL,0x20807f7ffULL,0xc00ded18eULL,0x100f4b1758ULL};
constexpr uint8_t duid_code[16]={0x0,0x17,0x2e,0x39,0x4b,0x5c,0x65,0x72,0x8d,0x9a,0xa3,0xb4,0xc6,0xd1,0xe8,0xff};
constexpr uint8_t ambe_map[72]={23,5,34,51,22,4,33,50,21,3,32,49,20,2,31,48,19,1,30,85,18,0,29,84,17,46,28,83,16,45,27,82,15,44,26,81,14,43,25,80,13,42,24,79,12,41,58,78,11,40,57,77,10,39,56,76,9,38,55,75,8,37,54,74,7,36,53,73,6,35,52,72};
}
