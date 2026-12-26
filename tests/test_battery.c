/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../package/Tb520fuPower/Battmgr.h"
#include <assert.h>
#include <stdio.h>

static int cycle(Battmgr *b, BatterySample *s, unsigned present, unsigned cap,
                 unsigned status, unsigned online, int fail)
{
    const unsigned values[] = {present, cap, status, online};
    const unsigned ids[] = {2, 4, 0, 0};
    uint8_t msg[24];
    b->pending = 1;
    for (int i = 0; i < BmFields; ++i) {
        assert(bmNext(b, msg) && !bmNext(b, msg));
        assert(le32(msg) == 32778 && le32(msg + 4) == 1);
        assert(le32(msg + 8) == (i == 3 ? 0x32u : 0x30u));
        assert(!le32(msg + 12) && le32(msg + 16) == ids[i] && !le32(msg + 20));
        const int expected = i == 3 ? BmCycleDone : BmAnswer;
        if (fail == i + 4) {
            assert(bmTimeout(b) == expected);
            continue;
        }
        put32(msg + 12, 99);
        assert(bmReceive(b, msg, 24) == BmIgnored);
        put32(msg + 12, ids[i]);
        put32(msg + 16, values[i]);
        put32(msg + 20, fail == i ? (uint32_t)-110 : 0);
        for (unsigned n = 0; n < 24; n++) assert(bmReceive(b, msg, n) == BmIgnored);
        assert(bmReceive(b, msg, 24) == expected);
    }
    return bmSample(b, s);
}

int main(void)
{
    Battmgr b = {0};
    BatterySample s = {0};
    uint8_t msg[28];
    bmSubscribe(msg);
    assert(le32(msg) == 32778 && le32(msg + 8) == 4 && le32(msg + 24) == 100);
    assert(!bmNext(&b, msg) && !bmSample(&b, &s));
    assert(cycle(&b, &s, 1, 2100, 1, 1, -1) && s.percent == 21 && s.external && s.charging);
    assert(cycle(&b, &s, 1, 9950, 1, 1, -1) && s.percent == 100 && !s.full && s.charging);
    assert(cycle(&b, &s, 1, 10000, 4, 1, -1) && s.full && !s.charging);
    assert(cycle(&b, &s, 1, 8000, 3, 1, -1) && s.external && !s.full && !s.charging);
    assert(cycle(&b, &s, 1, 7949, 1, 0, -1) && !s.external && !s.charging && s.percent == 79);
    for (int i = 0; i < 8; i++) {
        assert(!cycle(&b, &s, 1, 0, 2, 0, i));
        assert(s.percent == 79 && !s.critical);
    }
    assert(b.errors == 4 && b.timeouts == 4);
    assert(!cycle(&b, &s, 0, 1000, 1, 1, -1));
    assert(!cycle(&b, &s, 1, 10001, 1, 1, -1));
    assert(!cycle(&b, &s, 1, UINT32_MAX, 1, 1, -1));
    assert(!cycle(&b, &s, 1, 1000, 0, 1, -1));
    assert(!cycle(&b, &s, 1, 1000, 1, 2, -1));
    assert(cycle(&b, &s, 1, 0, 2, 0, -1) && s.critical && !s.charging);
    put32(msg + 8, 7);
    put32(msg, 32779);
    assert(bmReceive(&b, msg, 16) == BmIgnored && !b.pending);
    put32(msg, 32778);
    assert(bmReceive(&b, msg, 16) == BmNotified && bmNext(&b, msg));
    put32(msg + 8, 7);
    for (int i = 0; i < 10; i++) assert(bmReceive(&b, msg, 16) == BmNotified);
    assert(!bmNext(&b, msg) && b.pending == 1);
    for (int i = 0; i < 4; i++) {
        bmTimeout(&b);
        assert(bmNext(&b, msg));
    }
    assert(!b.pending && b.cursor == BmPresent);
    puts("Battery protocol and state tests passed");
}
