// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "presec_board.h"
#include "sim_hci.h"
int simUfs(uint32_t addr,uint32_t *v) { return fakeHci(addr,v); }
#include "presec_epoch.h"
uint32_t simPage[0x81000/4] __attribute__((aligned(4096)));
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
    simPage[0]=0x00290406;
    simPage[8]=0x4c017e6b;
    simPage[9]=0x60000047;
    simPage[10]=0x5111;
    simPage[0xc00/4]=0;
    for (unsigned i=2;i<6;i++) {
        simPage[0x800/4+i]=0x80001000+i;
        simPage[0xc00/4+i]=i;
    }
    for (unsigned m=0;m<=1;m++) {
        simPage[0x80000/4]=m;
        LapisBefore(&h);
        if (!pre_valid(&h.record) || h.sum!=pre_meta(&h)) return;
        if (h.el==1) {
            if (h.record.state!=(m?PRE_TRANSLATED:PRE_DISABLED) ||
                h.record.ctl!=m || h.reads!=474) return;
        } else if (h.record.state!=PRE_ROUTE_ONLY || h.reads!=236) return;
    }
    if (hciReads) return;
    simPage[0]=0x002d0406;
    simPage[0x80000/4]=0xa9f00e0;
    LapisBefore(&h);
    if (h.el==1 && (h.ufs.point[0].state!=U_PENDING || h.ufs.point[1].state!=U_STOPPED ||
                    h.ufs.changed!=(1u<<DB) || hciReads!=2)) return;
    if (h.el==2 && hciReads) return;
    text("HCI POLICY PASS\n");
    simPage[0x80000/4]=UINT32_MAX;
    LapisBefore(&h);
    if (h.el==1 && (h.failed!=0x80000 || h.reads!=237 ||
        h.record.state!=PRE_ROUTE_ONLY || !pre_valid(&h.record))) return;
    simPage[0xc04/4]=0;
    LapisBefore(&h);
    if (h.record.peers!=1 || h.reads!=236 || h.failed!=UINT32_MAX) return;
    text("CB0 GATES PASS\n");
    text(h.el==1?"EL1 ROUTE ONLY PASS\n":"EL2 ROUTE ONLY PASS\n");
}
