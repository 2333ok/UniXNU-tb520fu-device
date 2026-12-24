#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../package/Tb520fuBacklightSpec.h"

int main(void)
{
    uint8_t lsb = 0, msb = 0;

    tb520fu_ktz8866_encode_level(0u, &lsb, &msb);
    assert(lsb == 0 && msb == 0);
    assert(tb520fu_ktz8866_decode_level(lsb, msb) == 0u);

    tb520fu_ktz8866_encode_level(586u, &lsb, &msb);
    assert(tb520fu_ktz8866_decode_level(lsb, msb) == 586u);

    tb520fu_ktz8866_encode_level(2047u, &lsb, &msb);
    assert(lsb == 0x07u && msb == 0xFFu);
    assert(tb520fu_ktz8866_decode_level(lsb, msb) == 2047u);

    /* Clamp above 11-bit DAC ceiling */
    tb520fu_ktz8866_encode_level(9999u, &lsb, &msb);
    assert(tb520fu_ktz8866_decode_level(lsb, msb) == 2047u);

    /* Ensure master bias init precedes BL enable and pins are non-overlapping */
    assert(kTb520fuKtz0InitSeq[sizeof(kTb520fuKtz0InitSeq)/sizeof(kTb520fuKtz0InitSeq[0]) - 1].reg == TB520FU_KTZ8866_REG_BL_EN);
    assert(kTb520fuKtz1InitSeq[sizeof(kTb520fuKtz1InitSeq)/sizeof(kTb520fuKtz1InitSeq[0]) - 1].reg == TB520FU_KTZ8866_REG_BL_EN);
    assert(TB520FU_KTZ8866_GPIO_ENP == 72u && TB520FU_KTZ8866_GPIO_ENN == 73u && TB520FU_KTZ8866_GPIO_HWEN == 82u);

    puts("PASS: Tb520fuBacklightSpec (dual KTZ8866 live.dts seq, 11-bit DAC clamp & round-trip)");
    return 0;
}
