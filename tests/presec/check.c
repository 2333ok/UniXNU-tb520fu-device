// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "presec.h"
#ifndef VIRT
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); abort(); } } while(0)
#else
static void serial(char c) { *(volatile uint32_t *)0x9000000=c; }
static void puts(const char *s) { while (*s) serial(*s++); serial('\n'); }
#define CHECK(x) do { if (!(x)) { puts("FAIL " #x); for (;;) {} } } while(0)
#endif

static struct { unsigned guard; PreRecord r; unsigned end; } buf;
static PreInput in;
static PreSlot slots[128];
static unsigned count,banks,calls,cb,flip,deny,ct,global,flags,pages,seen;

static int get(void *ctx, uint32_t off, uint32_t *out) {
    CHECK(ctx==slots && off+4<=in.span && !(off&3));
    calls++;
    if (off==deny) return 0;
    if (off==0) *out=flags;
    else if (off==0x20) *out=(1u<<27)|count;
    else if (off==0x24) *out=(pages<<28)|banks;
    else if (off==0x28) *out=0;
    else if (off==0x48) *out=global;
    else if (off>=0x800 && off<0x800+4*count) *out=slots[(off-0x800)/4].smr;
    else if (off>=0xc00 && off<0xc00+4*count) {
        CHECK(slots[(off-0xc00)/4].smr>>31);
        *out=slots[(off-0xc00)/4].route;
    } else {
        CHECK(in.access&PRE_CB);
        CHECK(off==((2u<<pages)+(slots[0].route&255))*4096);
        cb++;
        *out=ct;
    }
    if (off==flip && ++seen==2) *out^=1;
    return 1;
}
static void reset(void) {
    buf.guard=0x12345678;
    buf.end=0xaabbccdd;
    count=banks=16;
    calls=cb=global=flags=seen=0;
    pages=5;
    ct=1;
    flip=deny=UINT32_MAX;
    for (unsigned i=0;i<128;i++) slots[i]=(PreSlot){0,0};
    slots[0]=(PreSlot){0x80000060,3};
    in=(PreInput){get,slots,77,1,3,0xd0000};
#ifdef VIRT
    unsigned long el;
    __asm__ volatile("mrs %0, CurrentEL":"=r"(el));
    in.el=el>>2;
#endif
}
static void check(unsigned expected) {
    pre_capture(&buf.r,&in);
    CHECK(buf.guard==0x12345678 && buf.end==0xaabbccdd);
    CHECK(pre_valid(&buf.r) && buf.r.state==expected);
    buf.r.slot[125].route^=1;
    CHECK(!pre_valid(&buf.r));
    buf.r.slot[125].route^=1;
    CHECK(pre_valid(&buf.r));
}

// Mock register aperture in ordinary process or QEMU virt RAM only.
static uint32_t image[0x80000/4], saved[0x80000/4];
static int window(void *ctx, uint32_t off, uint32_t *v) {
    CHECK(ctx==image && off<sizeof(image) && !(off&3));
    CHECK(off==0 || off==0x20 || off==0x24 || off==0x28 || off==0x48 ||
          off==0x800 || off==0x804 || off==0xc00 || off==0xc04 || off==0x43000);
    if (off==0x43000) cb++;
    calls++;
    *v=((const volatile uint32_t *)ctx)[off/4];
#ifdef VIRT
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    return 1;
}
static void aperture(void) {
    reset();
    image[0x20/4]=(1u<<27)|2;
    image[0x24/4]=(5u<<28)|16;
    image[0x800/4]=0x80000060;
    image[0x804/4]=0x80001c01;
    image[0xc00/4]=image[0xc04/4]=3;
    image[0x43000/4]=1;
    for (unsigned i=0;i<sizeof(image)/4;i++) saved[i]=image[i];
    in.read=window;
    in.context=image;
    in.span=0x43000;
    check(PRE_ROUTE_ONLY);
    CHECK(calls==18 && !cb && buf.r.displayPeers==1);
    in.span+=4096;
    check(PRE_SHARED);
    CHECK(calls==38 && cb==2 && buf.r.displayPeers==1);
    for (unsigned i=0;i<sizeof(image)/4;i++) CHECK(image[i]==saved[i]);
}

#ifndef VIRT
int main(void) {
#else
void run(void) {
#endif
    aperture();
    reset();
    check(PRE_TRANSLATED);
    CHECK(cb==2 && buf.r.bank==3 && !buf.r.peers && buf.r.matches==1);
    reset();
    slots[1]=(PreSlot){0x80001c01,3};
    slots[2]=(PreSlot){0x80000200,3};
    slots[3]=(PreSlot){0x80001c06,0x10003};
    slots[4]=(PreSlot){0x80001c04,0x20003};
    slots[5]=(PreSlot){0x80001c00,4};
    slots[6]=(PreSlot){0x80001c03,3};
    check(PRE_SHARED);
    CHECK(buf.r.peers==3 && buf.r.displayPeers==1 && !buf.r.displayAlias);
#ifndef VIRT
    CHECK(fwrite(&buf.r,1,sizeof(buf.r),stdout)==sizeof(buf.r));
#endif
    reset(); slots[0].smr=0x9c600060; check(PRE_MASKED);
    CHECK(buf.r.displayAlias && !buf.r.peers);
    reset(); slots[0].smr=0x80010061; check(PRE_MASKED); CHECK(!buf.r.displayAlias);
    reset(); slots[1]=(PreSlot){0x80100070,2}; check(PRE_MULTIPLE);
    CHECK(buf.r.matches==2 && !cb);
    reset(); slots[0].smr=0x60; check(PRE_NONE); CHECK(!cb);
    reset(); slots[0].route=0x10003; check(PRE_BYPASS); CHECK(!cb);
    reset(); slots[0].route=0x20003; check(PRE_FAULT); CHECK(!cb);
    reset(); slots[0].route=0x30003; check(PRE_INVALID); CHECK(!cb);
    reset(); slots[0].route=16; check(PRE_INVALID); CHECK(!cb);
    reset(); slots[0].smr=UINT32_MAX; check(PRE_INVALID);
    reset(); ct=0; check(PRE_DISABLED);
    reset(); global=1; check(PRE_GLOBAL_FAULT);
    reset(); in.access=1; check(PRE_ROUTE_ONLY); CHECK(!cb && buf.r.bank==3);
    reset(); in.span=4096; check(PRE_ROUTE_ONLY); CHECK(!cb);
    reset(); in.span=4095; check(PRE_DENIED); CHECK(!calls);
    reset(); in.el=3; check(PRE_DENIED); CHECK(!calls);
    reset(); in.access=2; check(PRE_DENIED); CHECK(!calls);
    reset(); in.epoch=0; check(PRE_DENIED); CHECK(!calls);
    reset(); in.read=0; check(PRE_DENIED); CHECK(!calls);
    reset(); count=129; check(PRE_GEOMETRY); CHECK(calls==5);
    reset(); pages=8; check(PRE_GEOMETRY);
    reset(); flags=8; check(PRE_GEOMETRY);
    reset(); banks=1; check(PRE_GEOMETRY);
    reset(); pages=6; banks=81; check(PRE_GEOMETRY);
    reset(); pages=6; banks=80; count=128; slots[0].route=79;
    for (unsigned i=1;i<128;i++) slots[i]=(PreSlot){0x80001000+i,79};
    check(PRE_SHARED); CHECK(buf.r.peers==127 && calls==524);
    unsigned bad[]={0,0x20,0x24,0x28,0x48,0x800,0xc00,0x804,0xc04,0x43000};
    for (unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++) {
        reset(); slots[1]=(PreSlot){0x80001c01,3}; flip=bad[i]; check(PRE_CHANGED);
        reset(); slots[1]=(PreSlot){0x80001c01,3}; deny=bad[i]; check(PRE_DENIED);
    }
    reset(); pre_capture(&buf.r,0); CHECK(buf.r.state==PRE_DENIED && !calls);
#ifdef VIRT
    puts(in.el==2 ? "LPS1 EL2 PASS" : "LPS1 EL1 PASS");
    for (;;) __asm__ volatile("wfi");
#else
    return fflush(stdout)!=0;
#endif
}
