// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../firmware/dualboot/ufs_diag.h"

static uint32_t regs[0xd0000/4], clk[64], calls, unstable;
static uint32_t get(unsigned off) {
    assert(!(off&3) && off < sizeof(regs));
    calls++;
    if (off == 0x800 && unstable && !--unstable) return 0;
    return regs[off/4];
}
static uint32_t gcc(unsigned off) { assert(off < sizeof(clk)); return clk[off/4]; }
static void put(unsigned off, uint32_t v) { regs[off/4] = v; }
static void value(uint8_t *p,uint32_t v) {
    for (unsigned i=0; i<4; i++,v>>=8) p[i] = v;
}

int main(void) {
    Hci h;
#define HCI(name) assert(!strcmp(controller(gcc,get,&h),name))
    HCI("CLOCK_OFF");
    clk[1] = 0x80000000;
    clk[6] = clk[9] = 3;
    HCI("CLOCK_OFF");
    assert(!calls && h.hce == UINT32_MAX);
    clk[57] = 3;
    HCI("DISABLED");
    put(0x34,1);
    HCI("NOT_READY");
    put(0x30,15);
    HCI("STOPPED_READY");
    unsigned busy[] = {0x24,0x58,0x60,0x78,0x80};
    for (unsigned i=0; i<5; i++) {
        put(busy[i],1);
        HCI("BUSY");
        put(busy[i],0);
    }
    put(0,1u<<30); put(0x300,1);
    HCI("MCQ");
    put(0x20,1u<<11);
    HCI("FATAL");
    put(0,UINT32_MAX);
    HCI("INVALID");

    memset(regs,0,sizeof(regs));
    Streams s;
#define SID_RESULT(name) assert(!strcmp(ownership(get,&s),name))
    SID_RESULT("UNSUPPORTED");
    put(0x20,(1u<<27)|129); put(0x24,(5u<<28)|16);
    SID_RESULT("UNSUPPORTED");
    put(0x20,(1u<<27)|64);
    put(0,8);
    SID_RESULT("UNSUPPORTED");
    put(0,0);
    SID_RESULT("UNMATCHED_BYPASS");
    put(0,0x400);
    SID_RESULT("UNMATCHED_FAULT");
    put(0x800,0x80000060); put(0xc00,15);
    SID_RESULT("CONTEXT_OFF");
    put(79*4096,1);
    SID_RESULT("TRANSLATED");
    assert(s.matches == 1 && s.slot == 0 && s.topUsers == 1 && s.bankCtl == 1);
    put(0x804,0x80000070); put(0xc04,15);
    SID_RESULT("SHARED");
    assert(s.peers == 1 && s.topUsers == 2);
    put(0x804,0x80100070);
    SID_RESULT("MULTIPLE");
    put(0x804,0);
    put(0x800,0x80010061);
    SID_RESULT("SHARED");
    put(0xc00,1u<<16);
    SID_RESULT("BYPASS");
    put(0xc00,2u<<16);
    SID_RESULT("FAULT");
    unstable = 2;
    SID_RESULT("UNSTABLE");
    put(0xc00,16);
    SID_RESULT("INVALID");

    uint8_t fv[] = {4,6,20,0,0x8e,0xcd,0x35,0x0d,0xea,0x97,0x9a,0x4f,
                    0x96,0xaf,0x0f,0x0d,0x89,0xf7,0x65,0x67,127,255,4,0};
    assert(stockFile(fv,sizeof(fv)) && !stockFile(fv,sizeof(fv)-1));
    fv[4] ^= 1;
    assert(!stockFile(fv,sizeof(fv)) && !stockFile(NULL,4096));
    assert(lun0(qcom_lu0,sizeof(qcom_lu0)) && !stockFile(qcom_lu0,sizeof(qcom_lu0)));
    assert(contains(64,128,64) && contains(64,128,191) && !contains(64,128,192));
    assert(!contains(UINT64_MAX-128,256,UINT64_MAX-4));
    uint8_t b[BLOCK] = "EFI PART";
    value(b+8,65536); value(b+12,92); value(b+24,1); value(b+32,LAST);
    value(b+16,crc(b,92));
    assert(primary(b));
    assert(!primary(b));
    value(b+12,BLOCK+1);
    assert(!primary(b));
    puts("UFS diagnostic HCI gates, SID ownership, FV identity and GPT header PASS");
}
