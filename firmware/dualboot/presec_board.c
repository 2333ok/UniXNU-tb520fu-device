// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only compiled by the isolated SEC diagnostic build.
#include "presec_board.h"
#include "presec_epoch.h"
extern int LapisLoad(const volatile uint32_t *, uint32_t *);
#ifndef LAPIS_SIM_RAM
#define LAPIS_GR0 ((const volatile uint32_t *)0x15000000ULL)
#else
extern uint32_t simPage[1024];
#define LAPIS_GR0 simPage
#endif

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
    h->version=1;
    h->el=(uint32_t)el;
    h->sctlr=(uint32_t)ctl;
    h->reads=0;
    h->failed=UINT32_MAX;
    // With translation enabled there is no verified stage-one mapping.
    // No context bank, translation base or UFS register reads in this profile.
    PreInput in={sample,h,PRE_EPOCH,h->el,(ctl&1)?0:PRE_GR0,4096};
    pre_capture(&h->record,&in);
    h->sum=pre_meta(h);
}
