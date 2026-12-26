// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650 DSI video totals use compressed pixels per link, not EDID pixels.
#pragma once
#include <stdint.h>
namespace lapis_refresh {
constexpr uint32_t nativeHz = 120, fastHz = 144;
constexpr uint32_t commandBytes = 9 * 8;
inline void commands(volatile uint32_t *word, bool fast)
{
    // Tianma timing@0, pen-144hz-90hz-power-on and pen-others-switch.
    // Retain the vendor unlock and relock commands on both links.
    const uint32_t pairs[] = {0x10ff,0xaaf0,0x55f1,0x99f2,
        fast ? 0x80b2u : 0x91b2u, fast ? 0x00b3u : 0x40b3u,0x55f0,0xaaf1,0x66f2};
    for (unsigned i=0;i<9;++i) {
        word[2*i] = i==8 ? 0xc0390002u : 0x40390002u;
        word[2*i+1] = 0xffff0000u | pairs[i];
    }
}
inline unsigned rate(unsigned frames,uint64_t ns)
{
    if (frames < 8 || frames > 64 || ns < 40000000 || ns > 600000000) return 0;
    const uint64_t hz=(1000000000ull*frames+ns/2)/ns;
    if (hz>=118 && hz<=122) return nativeHz;
    if (hz>=142 && hz<=146) return fastHz;
    return 0;
}
}
