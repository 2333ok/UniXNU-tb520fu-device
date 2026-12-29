// SPDX-License-Identifier: BSD-2-Clause-Patent
// QEMU virt / host only. The only device in this test is the virt UART.
// No SEC library, UEFI dispatcher, reset routine, storage or physical SMMU.
#include "presec_log.h"
#ifndef VIRT
#include <stdio.h>
#include <stdlib.h>
#endif

static PreRecord handoff;
static DiagReport report;
static uint32_t storage[RECORD_TOTAL/4+3];
static unsigned calls;
static uint32_t regs[0x44000/4];

#ifdef VIRT
static void send(unsigned c) {
    while (*(volatile const uint32_t *)0x09000018 & 32) {}
    *(volatile uint32_t *)0x09000000=c;
}
#else
static void send(unsigned c) { if (putchar(c)==EOF) abort(); }
#endif
static void text(const char *s) { while (*s) send(*s++); }

static int read_model(void *p,uint32_t off,uint32_t *v) {
    if (p!=regs || (off&3) || off>=sizeof(regs)) return 0;
    calls++;
    *v=((volatile const uint32_t *)p)[off/4];
    return 1;
}

enum Outcome { COMPLETE, NO_ACCESS, BAD_RECORD, STALE, NO_SPACE, PARTIAL };
static enum Outcome finish(uint32_t epoch, unsigned capacity) {
    Console *c=(void *)storage;
    if (!pre_valid(&handoff)) return BAD_RECORD;
    if (handoff.state==PRE_DENIED) return NO_ACCESS;
    if (handoff.epoch!=epoch) return STALE;
    if (handoff.state<=PRE_CHANGED) return PARTIAL;
    if (!pre_format(&report,&handoff,epoch)) return BAD_RECORD;
    if (!retain(c,capacity,&report)) return NO_SPACE;
    return COMPLETE;
}

static int exercise(unsigned el) {
    regs[0x20/4]=(1u<<27)|2;
    regs[0x24/4]=(5u<<28)|16;
    regs[0x800/4]=0x80000060;
    regs[0x804/4]=0x80001c03;
    regs[0xc00/4]=regs[0xc04/4]=3;
    regs[0x43000/4]=1;
    // First stage trusts no mapping. A real board is never granted access here.
    PreInput in={read_model,regs,79,el,0,sizeof(regs)};
    pre_capture(&handoff,&in);
    if (calls || !pre_valid(&handoff) || handoff.state!=PRE_DENIED) return 0;
    if (finish(79,RECORD_TOTAL)!=NO_ACCESS) return 0;
    in.access=PRE_GR0;
    regs[0x20/4]=0;
    pre_capture(&handoff,&in);
    if (finish(79,RECORD_TOTAL)!=PARTIAL || calls!=5) return 0;
    regs[0x20/4]=(1u<<27)|2;
    calls=0;
    // Only the synthetic RAM array is eligible.
    in.access=PRE_GR0|PRE_CB;
    pre_capture(&handoff,&in);
    if (calls!=20 || handoff.state!=PRE_SHARED || handoff.displayPeers) return 0;
    if (finish(78,RECORD_TOTAL)!=STALE) return 0;
    handoff.slot[0].smr^=1;
    if (finish(79,RECORD_TOTAL)!=BAD_RECORD) return 0;
    handoff.slot[0].smr^=1;
    if (finish(79,RECORD_TOTAL-1)!=NO_SPACE || storage[0]) return 0;
    report.used=0;
    if (finish(79,RECORD_TOTAL)!=COMPLETE || calls!=20) return 0;
    Console *c=(void *)storage;
    if (c->size!=RECORD_TOTAL) return 0;
    for (unsigned i=0;i<c->size;i++) send(c->bytes[i]);
    return 1;
}

#ifdef VIRT
void run(void) {
    unsigned long level, sctlr;
    __asm__ volatile("mrs %0, CurrentEL":"=r"(level));
    level>>=2;
    if (level==1) __asm__ volatile("mrs %0, SCTLR_EL1":"=r"(sctlr));
    else if (level==2) __asm__ volatile("mrs %0, SCTLR_EL2":"=r"(sctlr));
    else for (;;) __asm__ volatile("wfi");
    if (!(sctlr&1) && exercise(level)) text("LPS1 STOP\n");
    else text("FAIL\n");
    for (;;) __asm__ volatile("wfi");
}
#else
int main(void) {
    if (!exercise(1)) return 1;
    text("LPS1 STOP\n");
    return fflush(stdout)!=0;
}
#endif
