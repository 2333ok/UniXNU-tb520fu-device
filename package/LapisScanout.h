// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU 2944x1840 GOP handoff. Qualify the linear path before the first
// register write. Both VIGs use the same base, with a source-X split.
#pragma once
#include <stdint.h>
namespace lapis_scan {
constexpr uint32_t base = 0xd5100000, stride = 2944 * 4;
inline bool ready(const volatile uint32_t *mdp)
{
    if (!mdp || mdp[0] != 0xa0000000 || mdp[0x150f4/4] != 6) return false;
    for (unsigned i = 0; i < 2; ++i) {
        auto p = mdp + (0x4000 + i * 0x2000)/4;
        if (p[0] != ((1840u << 16) | 1472u) || p[2] != i * 1472 ||
            p[4] != i * 1472 || p[5] != base || p[9] != stride ||
            p[0x30/4] != 0x237ff || p[0x170/4]) return false;
    }
    return true;
}
}
