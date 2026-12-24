#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../package/Tb520fuDisplayTiming.h"

int main(void)
{
    uint8_t edid[128];
    tb520fu_build_edid_60hz(edid);

    /* EDID header */
    assert(edid[0] == 0x00 && edid[1] == 0xFF && edid[6] == 0xFF && edid[7] == 0x00);
    /* Version 1.4 */
    assert(edid[18] == 1 && edid[19] == 4);
    /* Checksum must sum to 0 mod 256 */
    uint32_t sum = 0;
    for (unsigned i = 0; i < 128; ++i) sum += edid[i];
    assert((sum & 0xFFu) == 0);

    /* Decode DTD 1 and verify exact TB520FU geometry */
    uint32_t clk = (uint32_t)edid[54] | ((uint32_t)edid[55] << 8);
    uint32_t hactive = (uint32_t)edid[56] | (((uint32_t)edid[58] & 0xF0u) << 4);
    uint32_t hblank = (uint32_t)edid[57] | (((uint32_t)edid[58] & 0x0Fu) << 8);
    uint32_t vactive = (uint32_t)edid[59] | (((uint32_t)edid[61] & 0xF0u) << 4);
    uint32_t vblank = (uint32_t)edid[60] | (((uint32_t)edid[61] & 0x0Fu) << 8);
    assert(hactive == 2944u);
    assert(vactive == 1840u);
    assert(hblank == 438u);
    assert(vblank == 210u);
    assert(clk == 41599u);
    assert(clk <= 65535u);

    puts("PASS: Tb520fuDisplayTiming (2944x1840@60Hz EDID 1.4, clk=415.99MHz, checksum=0)");
    return 0;
}
