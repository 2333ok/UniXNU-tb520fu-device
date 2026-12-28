// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include "../package/LapisScanout.h"

int main()
{
    // Observed at boot on HA2437CC, before the first flip.
    uint32_t mdp[0x16000/4] = {};
    mdp[0] = 0xa0000000;
    mdp[0x150f4/4] = 6;
    for (unsigned i = 0; i < 2; ++i) {
        auto p = mdp + (0x4000 + i*0x2000)/4;
        p[0] = 0x073005c0;
        p[2] = p[4] = i ? 0x5c0 : 0;
        p[5] = 0xd5100000;
        p[9] = 0x2e00;
        p[0x30/4] = 0x237ff;
    }
    assert(!lapis_scan::ready(nullptr));
    assert(lapis_scan::ready(mdp));
    const unsigned offsets[] = {0, 0x150f4, 0x4000, 0x4014, 0x4024, 0x4030,
                                0x4170, 0x6008, 0x6010, 0x6014, 0x6024, 0x6030, 0x6170};
    for (unsigned off : offsets) {
        mdp[off/4] ^= 1;
        assert(!lapis_scan::ready(mdp));
        mdp[off/4] ^= 1;
    }
}
