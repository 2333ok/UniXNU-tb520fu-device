// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuPower/ChargeTrace.h"
#include <cassert>
#include <cstdio>

using namespace lapis_power;

static void boundaries()
{
    Trace t{};
    t.hit(Ipcc, 10);
    t.prepare(1, 20);
    t.restore(100);
    t.hit(Ipcc, 101);
    t.hit(Ipcc, 102);
    const auto &irq = t.events[Ipcc];
    assert(irq.before == 1 && irq.restored == 1 && irq.total == 3);
    assert(irq.first == 101 && irq.last == 102 && !t.events[PmicRx].first);
    t.hit(RingDrop, 103, 4);
    t.hit(LinkDown, 104);
    assert(t.events[RingDrop].total == 4 && t.events[LinkDown].total == 1);
    t.prepare(2, 200);
    t.restore(300);
    assert(irq.before == 3 && irq.restored == 3 && irq.first == 0 && irq.last == 102);
    assert(t.entry == 2 && t.wake == 300 && t.sleep == 200);
    t.hit(Refresh, 301);
    assert(!t.events[BatteryNotify].total && t.events[Refresh].first == 301);
}

static void insertion()
{
    Trace t{};
    Connector first{};
    QcomUcsi u{};
    u.state = kUcsiReady;
    u.status_valid = 1;
    uint8_t data[64] = {}, out[QCOM_UCSI_MAX_MESSAGE] = {};
    t.prepare(1, 10);
    t.restore(100);
    put32(data, BmOwner);
    put32(data + 8, BmNotification);
    receive(t, BmOwner, data, 12, 101); // truncated, not a battery notification
    put32(data + 12, 0x10032);
    receive(t, BmOwner, data, 16, 102);
    assert(t.events[UsbNotify].first == 102);
    put32(data, QCOM_UCSI_OWNER);
    put32(data + 8, kUcsiOpNotify);
    receive(t, QCOM_UCSI_OWNER, data, 12, 103);
    assert(t.events[PmicRx].total == 3 && t.events[BatteryNotify].first == 102);
    assert(t.events[UcsiNotify].first == 103 && !t.events[Attach].total);
    assert(ucsi_receive(&u, data, 12, out) > 0);
    put32(data + 8, kUcsiOpRead);
    auto answer = [&](uint32_t cci, uint64_t now) {
        put32(data + 12 + kUcsiOffCci, cci);
        const auto old = u;
        ucsi_receive(&u, data, sizeof data, out);
        first.observe(t, u, true, old.status_reads, old.status_valid, old.connected, now);
    };
    answer(kUcsiCciBusy | 2, 104);
    assert(t.events[ConnectorCci].total == 0);
    assert(ucsi_tick(&u, out) > 0);
    for (unsigned i = 0; i < 3; ++i) {
        answer(2, 105 + i * 3);
        assert(u.state == kUcsiAskStatus);
        put32(data + 12 + kUcsiOffMessageIn, i == 2 ? 0 : 0x400b0800);
        put32(data + 16 + kUcsiOffMessageIn, i == 2 ? 0 : 0x5301f432);
        answer(kUcsiCciCommandComplete | (8u << 8), 106 + i * 3);
        answer(kUcsiCciAckComplete, 107 + i * 3);
        assert(u.state == kUcsiReady && u.changes == i + 1);
    }
    assert(t.events[ConnectorCci].total == 3 && t.events[Status].total == 3);
    assert(t.events[Attach].total == 1 && t.events[Detach].total == 1);
    assert(first.tick == 106 && first.rdo == 0x5301f432 && first.status == 0x400b0800);
    t.prepare(2, 200);
    t.restore(300);
    u.state = kUcsiReadingInitialStatus;
    u.status_valid = 0;
    put32(data + 12 + kUcsiOffMessageIn, 0x400b0800);
    answer(kUcsiCciCommandComplete | (4u << 8), 301);
    assert(first.entry == 2 && first.tick == 301 && first.rdo == 0);
    assert(t.events[Attach].total == 1 && !t.events[Attach].first);
}

static void temperature()
{
    History h{};
    Trace t{};
    h.begin(t, 1);
    t.prepare(1, 2);
    t.restore(3);
    assert(h.startEntry != t.entry && !t.events[StartGet].first);
    assert(!h.complete(t, 4) && t.events[CrossSleep].first == 4);
    h.begin(t, 5);
    assert(h.startEntry == t.entry && t.events[StartGet].first == 5);
    assert(h.complete(t, 6) && t.events[Sample].first == 6);
    h = {};
    Battmgr b{};
    QcomUcsi u{};
    b.valid = (1u << BmFields) - 1;
    b.value[BmTemperature] = 1630;
    b.value[BmCtrlLimit] = 11800000;
    assert(!h.record(b, u, 0, 10));
    b.value[BmTemperature] = 1410;
    b.value[BmCtrlLimit] = 3000000;
    b.value[BmUsbOnline] = 1;
    assert(h.record(b, u, 1, 100));
    assert(h.before.temperature == 1630 && h.after.limit == 3000000);
    assert(!h.record(b, u, 1, 101));
    b.value[BmTemperature] = 1590;
    assert(h.record(b, u, 1, 102));
    b.value[BmTemperature] = 1610;
    b.value[BmCtrlLimit] = 11800000;
    assert(h.record(b, u, 1, 103));
    b.value[BmCtrlLimit] = 9000000;
    assert(h.record(b, u, 1, 104));
    assert(h.changes == 4 && h.after.temperature == 1410 && h.before.limit == 11800000);
    b.valid &= ~(1u << BmCtrlLimit);
    assert(!h.record(b, u, 1, 105) && !h.last.limit);
    b.value[BmUsbLimit] = 5000000;
    assert(h.record(b, u, 1, 106));
    h.last = {}; // invalidation or disconnect
    assert(!h.record(b, u, 2, 200) && !h.before.tick && h.after.tick == 200);
    assert(!h.record(b, u, 4, 400) && !h.before.tick);
}

int main()
{
    boundaries();
    insertion();
    temperature();
    puts("power trace tests passed");
}
