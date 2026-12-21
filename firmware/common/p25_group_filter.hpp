// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace p25mon {
// A zero entry is unused; both zero enables any nonzero talkgroup.
// Call protection is evaluated separately by the voice gate.
inline bool group_allowed(unsigned tg, uint32_t filter) {
    return tg && (!filter || tg == (filter & 0xffffu) || tg == (filter >> 16));
}
}
