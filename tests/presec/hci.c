// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include "sim_hci.h"
static unsigned values[U_WORDS],seen[U_WORDS],bad,flip;
static int fetch(uint32_t a,uint32_t *v) {
    unsigned i=0;
    while (i<U_WORDS && ufs_address[i]!=a) i++;
    assert(i<U_WORDS);
    seen[i]++;
    if (i==bad) return 0;
    *v=values[i]^(i==flip && seen[i]==2);
    return 1;
}
static void init(void) {
    bad=flip=U_WORDS;
    for (unsigned i=0;i<U_WORDS;i++) seen[i]=values[i]=0;
    values[GDSC]=1u<<31;
    values[AXI]=values[AHB]=values[AGGR]=values[HCE]=1;
    values[VER]=0x400;
    values[HCS]=15;
    values[CAP]=1u<<30;
}
static void expect(unsigned state) {
    UfsTrace t;
    ufs_trace(&t,fetch,1);
    assert(t.point[0].state==state);
}
static void hwcg(void) {
    init();
    values[GDSC]=0xf822f800;
    values[AHB]=AHB_AUTO_OFF;
}
int main(void) {
    UfsTrace t;
    init(); ufs_trace(&t,fetch,0); assert(!seen[GDSC]);
    for (unsigned i=0;i<U_WORDS;i++) {
        init(); bad=i; expect(U_DENIED); assert(seen[i]==1);
        init(); values[i]=UINT32_MAX; expect(U_INVALID); assert(seen[i]==1);
    }
    for (unsigned i=0;i<=AGGR;i++) {
        init(); values[i]=0; expect(U_CLOCK); assert(!seen[CAP]);
    }
    init(); values[AXI]=0x80000003; expect(U_CLOCK); assert(!seen[CAP]);
    hwcg(); expect(U_STOPPED); assert(seen[VER]==2 && seen[AHB]==4);
    hwcg(); bad=VER; expect(U_DENIED); assert(!seen[CAP] && seen[VER]==1);
    hwcg(); values[VER]=0x310; expect(U_INVALID); assert(!seen[CAP]);
    hwcg(); values[VER]=0x410; values[DB]=2; expect(U_PENDING);
    hwcg(); values[GDSC]^=1; expect(U_CLOCK); assert(!seen[VER]);
    hwcg(); values[AXI]=3; expect(U_CLOCK); assert(!seen[VER]);
    for (unsigned i=GDSC;i<=AGGR;i++) {
        hwcg(); flip=i; expect(U_CHANGE); assert(!seen[VER]);
        hwcg(); values[i]=0x80000002; expect(U_CLOCK); assert(!seen[VER]);
    }
    hwcg(); values[AHB]=0x80000001; expect(U_CLOCK); assert(!seen[VER]);
    hwcg(); values[AGGR]=AHB_AUTO_OFF; expect(U_CLOCK); assert(!seen[VER]);
    hwcg(); values[AGGR]=2; expect(U_CLOCK); assert(!seen[VER]);
    init(); values[HCE]=0; expect(U_OFF); assert(!seen[HCS]);
    init(); values[CFG]=1; expect(U_MCQ); assert(!seen[DB]);
    init(); values[IRQ]=0x800; expect(U_FATAL); assert(!seen[CFG]);
    init(); values[IE]=1; expect(U_STOPPED);
    init(); values[HCS]=1; expect(U_NOT_READY);
    init(); flip=HCE; expect(U_CHANGE);
    for (unsigned i=DB;i<=TMRUN;i++) {
        init(); values[i]=1; expect(i<=TM?U_PENDING:U_RUNNING);
    }
    init(); values[UTRLBA]=0x88001000; flip=UTRLBA;
    ufs_trace(&t,fetch,1);
    assert(t.point[0].state==U_STOPPED && t.point[1].state==U_STOPPED && t.changed==(1u<<UTRLBA));
    ufs_trace(&t,fakeHci,1);
    assert(t.changed==(1u<<DB) && t.point[0].state==U_PENDING && t.point[1].state==U_STOPPED);
    puts("HCI gates, fault injection, MCQ, queue activity and transition PASS");
}
