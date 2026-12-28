// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic FIFOs following OnePlus Sm8750Power/tests/glink_return_host.c.
#include "../package/Tb520fuPower/GlinkTrace.h"
#include "../package/Tb520fuPower/ChargeTrace.h"
#include "../package/Tb520fuPower/TypecSleep.h"
#include <cassert>
#include <cstring>
using lapis_power::GlinkTrace;
using lapis_power::GlinkSnapshot;
using lapis_power::SleepUsb;
using lapis_power::pmicChannel;
using lapis_power::Trace;
using lapis_power::BatteryNotify;
using lapis_power::UsbNotify;

static GlinkTrace trace;
static uint64_t now;
static unsigned callbacks, kicks;
static void observe(const QcomGlinkChannel *c, uint32_t id, int reuse, int rc) {
    ++callbacks;
    trace.done(*c, id, reuse, rc, ++now);
}

struct Fixture {
    uint32_t th{}, tt{}, rh{}, rt{};
    uint8_t tx[256]{}, rx[2048]{}, storage[4*560]{};
    QcomGlink g{};
    QcomGlinkChannel *pmic;
    Fixture() {
        trace = {};
        callbacks = kicks = 0;
        now = 100;
        qcom_glink_init(&g, {&th,&tt,tx,sizeof tx}, {&rh,&rt,rx,sizeof rx},
                        [](void *) { ++kicks; }, nullptr);
        g.version_sent = g.version_agreed = 1;
        g.observe_done = observe;
        QcomGlinkClient client{};
        pmic = qcom_glink_channel(&g,pmicChannel,560,4,storage,&client,nullptr,1);
        assert(pmic);
        pmic->rcid = 7;
        pmic->open_sent = pmic->open_acked = pmic->remote_open = pmic->up = 1;
        for (unsigned i=0; i<4; ++i) pmic->local[i].advertised = 1;
    }
    void word(uint32_t v) {
        for (unsigned i=0; i<4; ++i) {
            rx[rh] = v >> (8*i);
            rh = (rh+1) % sizeof rx;
        }
    }
    void header(unsigned cmd, unsigned id, unsigned channel=7) {
        word(cmd | (channel<<16)); word(id);
    }
    void data(unsigned id, unsigned left=0, unsigned cmd=QCOM_GLINK_TX_DATA) {
        header(cmd,id); word(4); word(left); word(123); word(0);
    }
    void notify(unsigned id, unsigned family, unsigned channel=7, unsigned left=0) {
        header(QCOM_GLINK_TX_DATA,id,channel);
        word(16); word(left);
        word(family ? unsigned(BmOwner) : QCOM_UCSI_OWNER); word(2);
        word(family ? unsigned(BmNotification) : unsigned(kUcsiOpNotify)); word(family);
    }
    GlinkSnapshot snapshot(int pending=1) {
        const auto orig = g;
        const auto h = rh, t = rt, txh = th, txt = tt, k = kicks;
        uint8_t copy[sizeof rx];
        memcpy(copy,rx,sizeof rx);
        GlinkSnapshot s{};
        s.capture(g,pending,now);
        assert(s.pending==pending && s.tick==now);
        assert(!memcmp(&orig,&g,sizeof g) && !memcmp(rx,copy,sizeof rx));
        assert(h==rh && t==rt && txh==th && txt==tt && k==kicks);
        return s;
    }
};

static void testSleepUsb() {
    Fixture f;
    f.rh = f.rt = sizeof f.rx - 24; // notification crosses wrap
    const auto b = f.snapshot();
    SleepUsb u{};
    u.begin(b, 99);
    assert(!u.stop && u.offline);
    for (int i=1; i<=10; ++i) assert(u.due() == (i%5 == 0));
    f.notify(1,0);
    u.poll(f.g,b,110);
    assert(u.ucsi==110 && !u.usb && !u.full);
    f.notify(2,0x100 | BmUsbGet);
    f.notify(3,BmBatteryGet);
    f.notify(4,BmBatteryGet);
    f.header(QCOM_GLINK_RX_INTENT_REQ,560);
    const auto orig = f.g;
    uint8_t copy[sizeof f.rx];
    memcpy(copy,f.rx,sizeof copy);
    u.poll(f.g,b,120);
    u.poll(f.g,b,130);
    assert(!u.stop && u.scans==2 && u.polls==3 && u.usb==120 && u.ucsi==110);
    assert(u.full==120 && u.request==120 && u.last==120);
    assert(!memcmp(&orig,&f.g,sizeof orig) && !memcmp(copy,f.rx,sizeof copy));
    assert(f.rt==b.tail && f.rh==u.head && !f.th && !f.tt && !kicks && !callbacks);

    // Model a sender that has exhausted all advertised receive intents.
    // Both "no USB" and "USB waiting remotely" expose the very same bytes.
    Fixture late;
    Trace delivered{};
    late.pmic->context=&delivered;
    late.pmic->client.receive=[](void *ctx,QcomGlinkChannel *,const uint8_t *p,uint32_t n) {
        receive(*static_cast<Trace *>(ctx),le32(p),p,n,500);
    };
    const auto empty = late.snapshot();
    u.begin(empty,0);
    assert(!u.offline && !u.usb && !u.full);
    for (unsigned id=1; id<=4; ++id) late.notify(id,BmBatteryGet);
    u.poll(late.g,empty,200);
    assert(u.full==200 && !u.usb && !u.request);
    // B-085: all four battery intents occupied before USB insertion.
    // The AP can only see the request, not the eventual USB notification.
    lapis_power::TypecSleep hw{};
    hw.begin(3);
    hw.observe(0x02,210,u.full);
    hw.observe(0x42,220,u.full);
    hw.observe(0x02,230,u.full);
    late.header(QCOM_GLINK_RX_INTENT_REQ,560);
    for (unsigned i=0;i<3000;++i) u.poll(late.g,empty,300+i);
    assert(u.request==300 && u.scans==2 && !u.usb && !u.ucsi && !u.stop);
    hw.observe(0x29,3301,u.full);
    hw.observe(0x29,3302,u.full);
    assert(!hw.stable && !hw.late);
    hw.observe(0x29,3303,u.full);
    assert(hw.full == 200 && hw.clearAfterFull == 230 && hw.first == 3301);
    assert(hw.stable == 3303 && hw.late == 3303 && hw.inserts == 1);
    assert(!u.usb && !u.ucsi && u.scans == 2);
    assert(late.rh==136 && !late.rt && !late.th && !callbacks && !kicks);
    assert(qcom_glink_poll(&late.g)==5 && callbacks==4);
    assert(delivered.events[BatteryNotify].total==4 && !delivered.events[UsbNotify].total);
    late.notify(1,BmUsbGet); // only after RX_DONE_W_REUSE
    assert(qcom_glink_poll(&late.g)==1 && delivered.events[UsbNotify].total==1 && !u.usb);

    // A USB notification in the fourth slot is visible even if the first
    // inspection happens at the restore boundary. Check every aligned wrap.
    for (unsigned pos=0; pos<sizeof f.rx; pos+=8) {
        Fixture x;
        x.rh=x.rt=pos;
        auto initial=x.snapshot();
        u.begin(initial,99);
        for (unsigned i=1;i<=3;++i) x.notify(i,BmBatteryGet);
        x.notify(4,BmUsbGet);
        lapis_power::SleepHeaders h{};
        GlinkSnapshot end{};
        end.capture(x.g,0,999,&h);
        u.accept(initial,end,h,true);
        assert(!u.stop && u.usb==999 && u.full==999 && !u.ucsi && !u.request && !u.polls);
    }

    Fixture bad;
    auto base=bad.snapshot();
    base.tick=400000000;
    u.begin(base,1);
    assert(!u.offline);
    bad.notify(1,BmUsbGet,12);
    u.poll(bad.g,base,401000000);
    assert(!u.usb && !u.stop);
    bad.notify(1,BmUsbGet);
    auto moved=bad.snapshot();
    moved.moved=true;
    u.accept(base,moved,{true,false,false});
    assert(!u.usb && u.moved==1 && !u.stop);
    u.poll(bad.g,base,402000000);
    assert(u.usb==402000000);
    u.begin(base,0);
    u.accept(base,moved,{true,false,false},true);
    assert(u.stop==SleepUsb::UnstableRestore && !u.usb);
    u.begin(bad.snapshot(),99);
    assert(u.stop==SleepUsb::Baseline && !u.usb);
    for (unsigned i=0; i<8; ++i) {
        Fixture x;
        base=x.snapshot();
        u.begin(base,99);
        x.notify(1,BmUsbGet,7,i==0 ? 8 : 0);
        if (i==1) x.notify(1,BmBatteryGet);
        if (i==2) x.header(QCOM_GLINK_CLOSE,0);
        if (i==3) x.pmic->rcid++;
        if (i==4) x.pmic->local[0].advertised=0;
        if (i==5) x.rh-=8;
        if (i==6) x.rx[8]=12;
        if (i==7) x.rt=8;
        u.poll(x.g,base,200);
        assert(u.stop && !u.usb && !u.due());
    }
}

int main() {
    testSleepUsb();
    Fixture f;
    auto s = f.snapshot(0);
    assert(s.complete && s.valid && s.online && !s.occupied() && !s.bytes && s.advertised==15);
    f.rh = f.rt = sizeof f.rx - 8;
    f.data(1,4);
    f.data(1,0,QCOM_GLINK_TX_DATA_CONT);
    f.data(2); f.data(3); f.data(4);
    f.header(QCOM_GLINK_RX_INTENT_REQ,560);
    s = f.snapshot();
    assert(s.complete && s.bytes==128 && s.scanned==128 && s.frames==6);
    assert(s.queued==15 && s.occupied()==4 && s.requests==1);
    trace.restore=s;
    assert(qcom_glink_poll(&f.g)==6 && callbacks==4 && kicks==1);
    assert(f.tx[0]==QCOM_GLINK_RX_DONE_W_REUSE && f.tx[4]==1);
    assert(trace.any.tick==101 && trace.pmic.tick==101 && trace.pmic.intent==1 && trace.pmic.reuse);
    assert(!f.snapshot().occupied() && !f.snapshot().bytes);
    f.pmic->local[0].busy=1;
    f.pmic->local[1].fill=4;
    f.data(2); f.data(3);
    s=f.snapshot();
    assert(s.busy==1 && s.partial==2 && s.queued==6 && s.occupied()==3);

    Fixture mixed;
    mixed.header(QCOM_GLINK_OPEN,3,12); mixed.word(42); mixed.word(0);
    mixed.header(QCOM_GLINK_INTENT,1,12); mixed.word(100); mixed.word(5);
    mixed.header(QCOM_GLINK_TX_DATA,23,12); mixed.word(0); mixed.word(0);
    mixed.data(4);
    s=mixed.snapshot(-1);
    assert(s.complete && s.queued==8 && s.frames==4);
    QcomGlinkChannel other{};
    other.rcid=12;
    trace.done(other,23,true,0,97);
    assert(!trace.any.tick);
    trace.restore=s;
    trace.done(other,23,true,0,99);
    assert(!trace.any.tick);
    trace.done(other,23,true,0,101);
    trace.done(*mixed.pmic,4,false,0,102);
    assert(trace.any.tick==101 && trace.any.rcid==12 && trace.pmic.tick==102 && !trace.pmic.reuse);

    Fixture full;
    full.g.features=0;
    full.th=232; // no TX space after the GLINK reserve
    full.data(2);
    trace.restore=full.snapshot();
    assert(qcom_glink_poll(&full.g)==1 && !trace.pmic.tick && trace.pmic.failures==1);
    assert(full.snapshot().failed==2 && full.snapshot().occupied()==1 && full.th==232);
    full.tt=232;
    full.data(3);
    assert(qcom_glink_poll(&full.g)==1 && trace.pmic.intent==3 && trace.pmic.tick==102);
    assert(full.tx[232]==QCOM_GLINK_RX_DONE && !trace.pmic.reuse);
    full.header(QCOM_GLINK_CLOSE,0);
    assert(qcom_glink_poll(&full.g)==1 && !full.snapshot().online && !full.pmic->done_failed);

    Fixture bad;
    bad.rh=3; assert(!bad.snapshot().valid);
    bad.rh=sizeof bad.rx; assert(!bad.snapshot().valid);
    bad.rh=0;
    bad.header(QCOM_GLINK_TX_DATA,1);
    assert(!bad.snapshot().complete);
    bad.word(~0u); bad.word(0);
    assert(!bad.snapshot().complete);
    bad.rh=0; bad.header(QCOM_GLINK_INTENT,~0u);
    assert(!bad.snapshot().complete);
    bad.rh=0; bad.data(0); assert(!bad.snapshot().complete);
    bad.rh=0; bad.data(5); assert(!bad.snapshot().complete);
    bad.rh=0; bad.header(99,0); assert(!bad.snapshot().complete);
    bad.rh=0;
    for (unsigned i=0;i<129;++i) bad.header(QCOM_GLINK_SIGNALS,0);
    s=bad.snapshot();
    assert(s.valid && !s.complete && s.frames==128 && s.scanned==1024 && s.bytes==1032);
    bad.g.broken=1; assert(!bad.snapshot().valid);
    bad.g.broken=0; bad.g.rx.head=nullptr; assert(!bad.snapshot().valid);
}
