// SPDX-License-Identifier: BSD-2-Clause-Patent
// Execute only the pure selection loops against memory, never the I/O library.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define IN
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
typedef uint32_t UINT32;
typedef uint16_t UINT16;
typedef uint8_t UINT8;
typedef unsigned UINTN, BOOLEAN;
static struct { unsigned NumContextBanks; } SmmuDevice = {32};
static unsigned words[1024], freed[32], writes, invalidations;
static unsigned ArmSmmuGr0Read(void *dev, unsigned off) {
    assert(dev==&SmmuDevice && !(off&3) && off<sizeof(words));
    return words[off/4];
}
static void ArmSmmuGr0Write(void *dev, unsigned off, unsigned data) {
    assert(dev==&SmmuDevice && off>=0x800 && !(off&3) && off<sizeof(words));
    words[off/4]=data;
    writes++;
}
static void ArmSmmuFreeContextBank(unsigned cb) {
    assert(cb<32 && !freed[cb]);
    freed[cb]=1;
}
static void ArmInvalidateTlb(void) { invalidations++; }
#include "selection.inc"

static void reset(unsigned count) {
    memset(words,0,sizeof(words));
    memset(freed,0,sizeof(freed));
    writes=invalidations=0;
    words[ARM_SMMU_GR0_ID0/4]=count;
}
static void slot(unsigned index, unsigned sid, unsigned mask, unsigned cb) {
    words[ARM_SMMU_GR0_SMR(index)/4]=SMR_VALID|(mask<<16)|sid;
    words[ARM_SMMU_GR0_S2CR(index)/4]=cb;
}
#ifdef VERIFY_PRESEC
#include "presec.h"
static int read_model(void *context, unsigned off, uint32_t *v) {
    assert(context==words);
    if (off==0x20) *v=(1u<<27)|words[8];
    else if (off==0x24) *v=(5u<<28)|32;
    else if (off>=4096) {
        assert(off==67*4096);
        *v=1;
    } else *v=ArmSmmuGr0Read(&SmmuDevice,off);
    return 1;
}
static PreRecord before, after;
static void capture(PreRecord *r) {
    unsigned original[1024];
    memcpy(original,words,sizeof(words));
    PreInput input={read_model,words,42,1,3,0x80000};
    pre_capture(r,&input);
    assert(pre_valid(r) && !memcmp(original,words,sizeof(words)));
}
#endif

static void simulate(void) {
#ifdef VERIFY_PRESEC
    capture(&before);
    assert(!writes && !invalidations);
#endif
    ArmSmmuDetachAll(MdpStreams,sizeof(MdpStreams)/sizeof(*MdpStreams));
    assert(invalidations==1);
#ifdef VERIFY_PRESEC
    capture(&after);
    assert(pre_valid(&before));
#endif
}
int main(void) {
    reset(2);
    slot(0,0x60,0,3);
    slot(1,0x1c00,0,4);
    simulate();
#ifdef VERIFY_PRESEC
    assert(before.state==PRE_TRANSLATED && after.state==PRE_NONE);
#endif
    assert(writes==2 && words[0x800/4]==0x60 && words[0xc00/4]==0x20003);
    assert(freed[3] && !freed[4] && words[0x804/4]==0x80001c00);
    reset(2);
    slot(0,0x60,0,3);
    slot(1,0x1c01,0,3);
    simulate();
#ifdef VERIFY_PRESEC
    assert(before.state==PRE_SHARED && before.displayPeers==1 && after.state==PRE_NONE);
#endif
    assert(writes==2 && !freed[3] && words[0x800/4]==0x60);
#ifdef VERIFY_PRESEC
    // IORT declares Display 1c03, but the Lanai skip list omits this exact ID.
    reset(2);
    slot(0,0x60,0,3);
    slot(1,0x1c03,0,3);
    simulate();
    assert(before.state==PRE_SHARED && before.peers==1 && !before.displayPeers);
    assert(after.state==PRE_NONE && freed[3] && writes==4);
    reset(2);
    slot(0,0x60,0,3);
    slot(1,0x1c00,2,3);
    simulate();
    assert(before.state==PRE_SHARED && before.displayPeers==1);
    assert(after.state==PRE_NONE && !freed[3] && writes==2);
#endif
    reset(1);
    slot(0,0x60,0x1c60,3);
    simulate();
#ifdef VERIFY_PRESEC
    assert(before.state==PRE_MASKED && before.displayAlias && after.state==PRE_MASKED);
#endif
    assert(!writes && !freed[3]);
    reset(0);
    simulate();
    assert(!writes && freed[3]);
    reset(17);
    for (unsigned i=0;i<17;i++) slot(i,0x1c04,0,i);
    simulate();
    assert(!writes && !freed[15] && freed[16]);
    puts("SEC selection PASS: exact SID removed, shared bank retained, broad alias retained, empty and capacity controls");
}
