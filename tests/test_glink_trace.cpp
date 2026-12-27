// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic FIFOs following OnePlus Sm8750Power/tests/glink_return_host.c.
#include "../package/Tb520fuPower/GlinkTrace.h"
#include <cassert>
#include <cstring>
using namespace lapis_power;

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

int main() {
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
