// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// Linux gcc-sm8650.c and include/ufs/ufshci.h. No command, descriptor,
// queue address, clear-on-write, PHY, ICE or vendor register writes.
enum { U_SKIP, U_CLOCK, U_DENIED, U_INVALID, U_OFF, U_FATAL, U_MCQ,
       U_PENDING, U_RUNNING, U_STOPPED, U_NOT_READY, U_CHANGE };
enum { GDSC, AXI, AHB, AGGR, ICE_CLK, CAP, VER, HCE, HCS, IRQ, IE, CFG,
       DB, TM, RUN, TMRUN, U_WORDS };
typedef struct { uint32_t state, failed, word[U_WORDS]; } UfsPoint;
typedef struct { UfsPoint point[2]; uint32_t changed, sum; } UfsTrace;
typedef int (*UfsFetch)(uint32_t,uint32_t *);
static const uint32_t ufs_address[U_WORDS]={
    0x177004,0x177018,0x177024,0x1770e4,0x177074,
    0x1d84000,0x1d84008,0x1d84034,0x1d84030,0x1d84020,0x1d84024,
    0x1d84300,0x1d84058,0x1d84078,0x1d84060,0x1d84080
};
static inline int ufs_get(UfsPoint *p,UfsFetch read,unsigned i) {
    if (!read(ufs_address[i],&p->word[i])) p->state=U_DENIED;
    else if (p->word[i]==UINT32_MAX) p->state=U_INVALID;
    else return 1;
    p->failed=ufs_address[i];
    return 0;
}
static inline int ufs_clocks(UfsPoint *p,UfsFetch read) {
    for (unsigned i=GDSC;i<=ICE_CLK;i++) {
        if (!ufs_get(p,read,i)) return 0;
        uint32_t v=p->word[i];
        if (i==ICE_CLK) continue;
        if (i==GDSC ? !(v>>31) : (!(v&3) || (v>>31))) {
            p->state=U_CLOCK;
            return 0;
        }
    }
    return 1;
}
static inline void ufs_point(UfsPoint *p,UfsFetch read) {
    if (!ufs_clocks(p,read)) return;
    for (unsigned i=CAP;i<=HCE;i++) if (!ufs_get(p,read,i)) return;
    uint32_t *w=p->word;
    if (!w[VER]) { p->state=U_INVALID; return; }
    if (!(w[HCE]&1)) { p->state=U_OFF; return; }
    for (unsigned i=HCS;i<=IE;i++) if (!ufs_get(p,read,i)) return;
    if (w[IRQ]&0x71880) { p->state=U_FATAL; return; }
    if (w[CAP]&(1u<<30)) {
        if (!ufs_get(p,read,CFG)) return;
        if (w[CFG]&1) { p->state=U_MCQ; return; }
    }
    for (unsigned i=DB;i<=TMRUN;i++) if (!ufs_get(p,read,i)) return;
    uint32_t end;
    if (!read(ufs_address[HCE],&end)) { p->failed=ufs_address[HCE]; p->state=U_DENIED; return; }
    if (end!=w[HCE]) { p->state=U_CHANGE; return; }
    if (w[DB] || w[TM]) p->state=U_PENDING;
    else if ((w[RUN]|w[TMRUN])&1) p->state=U_RUNNING;
    else p->state=(w[HCS]&15)==15?U_STOPPED:U_NOT_READY;
}
static inline void ufs_trace(UfsTrace *t,UfsFetch read,int eligible) {
    for (unsigned i=0;i<2;i++) {
        UfsPoint *p=&t->point[i];
        p->state=U_SKIP;
        p->failed=0;
        for (unsigned j=0;j<U_WORDS;j++) p->word[j]=UINT32_MAX;
    }
    t->changed=0;
    if (!eligible) return;
    UfsPoint *a=t->point,*b=a+1;
    ufs_point(a,read);
    if (a->state==U_DENIED || a->state==U_INVALID || a->state==U_CHANGE ||
        a->state==U_FATAL) return;
    ufs_point(b,read);
    for (unsigned i=0;i<U_WORDS;i++)
        if (a->word[i]!=b->word[i]) t->changed|=1u<<i;
}
