/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../package/Tb520fuPower/Battmgr.h"
#include <assert.h>
#include <stdio.h>

static int cycle(Battmgr *b, BatterySample *s, unsigned present, unsigned cap,
                 unsigned status, unsigned online, int fail)
{
    const unsigned values[] = {present, cap, status, online, 3900000, (unsigned)-100000, 4500000, 10200000,
                               (unsigned)-150, 2, 2000000, 4000000, 5, 7, 8560000, 0, 3000000, 1500000};
    const unsigned ids[] = {2, 4, 0, 0, 7, 9, 14, 17, 12, 3, 10, 11, 6, 7, 1, 3, 4, 5};
    _Static_assert(sizeof(ids) / sizeof(ids[0]) == BmFields, "property count");
    _Static_assert(sizeof(values) / sizeof(values[0]) == BmFields, "value count");
    uint8_t msg[24];
    b->pending = 1;
    for (int i = 0; i < BmFields; ++i) {
        assert(bmNext(b, msg) && !bmNext(b, msg));
        assert(le32(msg) == 32778 && le32(msg + 4) == 1);
        assert(le32(msg + 8) == (i == 3 || i >= 12 ? 0x32u : 0x30u));
        assert(!le32(msg + 12) && le32(msg + 16) == ids[i] && !le32(msg + 20));
        const int expected = i == BmFields-1 ? BmCycleDone : BmAnswer;
        if (fail == i + BmFields || (fail == 2 * BmFields && i >= BmTemperature)) {
            assert(bmTimeout(b) == expected);
            continue;
        }
        put32(msg + 12, 99);
        assert(bmReceive(b, msg, 24) == BmIgnored);
        put32(msg + 12, ids[i]);
        put32(msg + 16, values[i]);
        const uint32_t opcode = le32(msg + 8);
        put32(msg + 8, opcode == 0x30 ? 0x32 : 0x30);
        assert(bmReceive(b, msg, 24) == BmIgnored && b->inFlight);
        put32(msg + 8, opcode);
        put32(msg + 20, fail == i ? (uint32_t)-110 : 0);
        for (unsigned n = 0; n < 24; n++) assert(bmReceive(b, msg, n) == BmIgnored);
        assert(bmReceive(b, msg, 24) == expected);
        if (fail != i) assert(b->value[i] == values[i] && (b->valid & (1u << i)));
    }
    return bmSample(b, s);
}

static void telemetry(void)
{
    Battmgr b = {0};
    BatterySample s = {0};
    uint8_t msg[24];
    assert(cycle(&b, &s, 1, 5600, 1, 1, -1));
    assert(bmTelemetry(&b, BmCycleDone, 1, &s) == BmPublish);
    assert(bmTelemetry(&b, BmNotified, 1, &s) == BmKeep);
    Battmgr partial = b;
    partial.cursor = BmVoltage;
    partial.inFlight = 1;
    partial.valid = (1u << BmVoltage) - 1;
    assert(bmTelemetry(&partial, BmAnswer, 1, &s) == BmKeep);
    assert(bmTelemetry(&partial, bmTimeout(&partial), 1, &s) == BmDropOptional);
    assert(partial.timeouts == 1 && partial.cursor == BmVoltage + 1);
    assert(bmTelemetry(&b, BmCycleDone, 0, &s) == BmInvalidate);
    b.pending = 1;
    assert(bmNext(&b, msg));
    assert(bmTelemetry(&b, bmTimeout(&b), 1, &s) == BmInvalidate);
    assert(b.timeouts == 1 && b.cycles == 1);
    assert(bmNext(&b, msg));
    bmDisconnect(&b);
    assert(!b.pending && !b.inFlight && !b.cursor && !b.valid);
    assert(bmReceive(&b, msg, sizeof msg) == BmIgnored);
    assert(bmTelemetry(&b, BmIgnored, 0, &s) == BmInvalidate);
    assert(!cycle(&b, &s, 1, 5600, 1, 1, BmStatus));
    assert(bmTelemetry(&b, BmCycleDone, 1, &s) == BmInvalidate);
    assert(b.errors == 1 && b.timeouts == 1 && b.cycles == 2);
    assert(!cycle(&b, &s, 1, 10001, 1, 1, -1));
    assert(bmTelemetry(&b, BmCycleDone, 1, &s) == BmInvalidate);
    assert(cycle(&b, &s, 1, 5700, 1, 1, BmUsbCurrent));
    assert(bmTelemetry(&b, BmCycleDone, 1, &s) == BmPublish);
    assert(s.percent == 57 && s.charging && !(b.valid & (1u << BmUsbCurrent)));
    assert(b.errors == 2 && b.timeouts == 1 && b.cycles == 4);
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
    assert(b.value[BmTemperature] == (uint32_t)-150 && b.value[BmChargeType] == 2);
    assert(b.value[BmCtrlLimit] == 2000000 && b.value[BmCtrlMax] == 4000000);
    assert(b.value[BmUsbType] == 5 && b.value[BmUsbAdapter] == 7);
    assert(b.value[BmUsbVoltage] == 8560000 && b.value[BmUsbCurrent] == 0);
    assert(b.value[BmUsbMax] == 3000000 && b.value[BmUsbLimit] == 1500000);
    assert(cycle(&b, &s, 1, 9950, 1, 1, -1) && s.percent == 100 && !s.full && s.charging);
    assert(cycle(&b, &s, 1, 10000, 4, 1, -1) && s.full && !s.charging);
    assert(cycle(&b, &s, 1, 8000, 3, 1, -1) && s.external && !s.full && !s.charging);
    assert(cycle(&b, &s, 1, 7949, 1, 0, -1) && !s.external && !s.charging && s.percent == 79);
    for (int i = 0; i < 2*BmFields; i++) {
        if (i % BmFields >= BmVoltage) continue;
        assert(!cycle(&b, &s, 1, 0, 2, 0, i));
        assert(s.percent == 79 && !s.critical);
    }
    assert(b.errors == 4 && b.timeouts == 4);
    for (int i = BmVoltage; i < BmFields; i++) {
        assert(cycle(&b, &s, 1, 4500, 2, 0, i) && s.percent == 45);
        assert(!(b.valid & (1u << i)));
        assert(cycle(&b, &s, 1, 4500, 2, 0, i + BmFields));
        assert(!(b.valid & (1u << i)));
    }
    // A firmware without any of the extra properties must still report the pack.
    assert(cycle(&b, &s, 1, 3200, 1, 1, 2 * BmFields));
    assert(b.valid == (1u << BmTemperature) - 1 && s.percent == 32 && s.charging);
    assert(cycle(&b, &s, 1, 3200, 2, 0, -1));
    assert(b.valid == (1u << BmFields) - 1 && !s.external && !s.charging);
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
    for (int i = 0; i < BmFields; i++) {
        bmTimeout(&b);
        assert(bmNext(&b, msg));
    }
    assert(!b.pending && b.cursor == BmPresent);
    telemetry();
    puts("Battery protocol and state tests passed");
}
