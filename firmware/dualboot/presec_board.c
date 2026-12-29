// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only compiled by the isolated SEC diagnostic build.
#include "presec_board.h"
#include "presec_epoch.h"
extern int LapisLoad(const volatile uint32_t *, uint32_t *);
#ifndef LAPIS_SIM_RAM
#define LAPIS_GR0 ((const volatile uint32_t *)0x15000000ULL)
#else
extern uint32_t simPage[];
#define LAPIS_GR0 simPage
#endif

static int ufs_load(uint32_t address,uint32_t *value) {
#ifdef LAPIS_SIM_RAM
    extern int simUfs(uint32_t,uint32_t *);
    return simUfs(address,value);
#else
    return LapisLoad((const volatile uint32_t *)(uintptr_t)address,value);
#endif
}

static int sample(void *context, uint32_t off, uint32_t *value) {
    LapisHandoff *h=context;
    if (off&3 || !(off==0 || off==0x20 || off==0x24 || off==0x28 || off==0x48 ||
                   (off>=0x800 && off<0xa00) || (off>=0xc00 && off<0xe00))) return 0;
    h->reads++;
    if (LapisLoad(LAPIS_GR0+off/4,value)) return 1;
    h->failed=off;
    return 0;
}

void LapisBefore(LapisHandoff *h) {
    unsigned long long el, ctl=~0ULL;
    __asm__ volatile("mrs %0, CurrentEL":"=r"(el));
    el>>=2;
    if (el==1) __asm__ volatile("mrs %0, sctlr_el1":"=r"(ctl));
    if (el==2) __asm__ volatile("mrs %0, sctlr_el2":"=r"(ctl));
    h->version=2;
    h->el=(uint32_t)el;
    h->sctlr=(uint32_t)ctl;
    h->reads=0;
    h->failed=UINT32_MAX;
    // With translation enabled there is no verified stage-one mapping.
    // First establish stable ownership candidates from GR0 alone.
    PreInput in={sample,h,PRE_EPOCH,h->el,(ctl&1)?0:PRE_GR0,4096};
    pre_capture(&h->record,&in);
    PreRecord *r=&h->record;
    // B-138: both exact sCR0 values have MTCFG=0. Bit 18 belongs to
    // MemAttr. Never mask it in either capture or in the stability check.
    // B-134 geometry only. No CB access on masked, shared or changed routes.
    if (r->state==PRE_ROUTE_ONLY && r->el==1 && r->first==0 && r->bank==0 &&
        !r->peers && r->slot[0].smr==0x80000060 && !r->slot[0].route &&
        r->id1==0x60000047 && r->id0==0x4c017e6b && r->id2==0x5111 &&
        (r->cr==0x00290406 || r->cr==0x002d0406)) {
        uint32_t a=0,b=0;
        const volatile uint32_t *cb=LAPIS_GR0+0x80000/4;
        h->reads++;
        if (!LapisLoad(cb,&a) || a==UINT32_MAX) {
            h->failed=0x80000;
        } else {
            PreRecord again;
            pre_capture(&again,&in);
            if (again.state!=PRE_ROUTE_ONLY || again.checksum!=r->checksum) {
                r->state=PRE_CHANGED;
            } else {
                h->reads++;
                if (!LapisLoad(cb,&b) || b==UINT32_MAX) h->failed=0x80000;
                else if (a!=b) r->state=PRE_CHANGED;
                else {
                    r->ctl=a;
                    r->state=(a&1)?PRE_TRANSLATED:PRE_DISABLED;
                }
            }
            r->checksum=crc((const uint8_t *)r,sizeof(*r)-4);
        }
    }
    ufs_trace(&h->ufs,ufs_load,r->state==PRE_DISABLED && r->ctl==0x0a9f00e0);
    h->ufs.sum=crc((const uint8_t *)&h->ufs,sizeof(h->ufs)-4);
    h->sum=pre_meta(h);
}
