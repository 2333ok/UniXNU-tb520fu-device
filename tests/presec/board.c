// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "presec_board.h"
#include "presec_epoch.h"
uint32_t simPage[1024] __attribute__((aligned(4096)));
extern int LapisLoad(const volatile uint32_t *,uint32_t *);
extern void LapisBefore(LapisHandoff *);
static void text(const char *s) {
    while (*s) *(volatile uint32_t *)0x09000000=*s++;
}
void run(void) {
    LapisHandoff h;
    uint32_t out=123;
    if (LapisLoad((void *)((uintptr_t)simPage+1),&out) || out!=123) return;
    text("SYNC ABORT RECOVERED\n");
    simPage[8]=(1u<<27)|2;
    simPage[9]=(5u<<28)|16;
    simPage[0x800/4]=0x80000060;
    simPage[0x804/4]=0x80001c03;
    simPage[0xc00/4]=simPage[0xc04/4]=3;
    LapisBefore(&h);
    if (!pre_valid(&h.record) || h.sum!=pre_meta(&h) || h.record.epoch!=PRE_EPOCH ||
        h.record.state!=PRE_ROUTE_ONLY || h.record.bank!=3 || h.record.peers!=1 ||
        h.reads!=18 || h.failed!=UINT32_MAX || h.record.ctl!=UINT32_MAX) return;
    text(h.el==1?"EL1 ROUTE ONLY PASS\n":"EL2 ROUTE ONLY PASS\n");
}
