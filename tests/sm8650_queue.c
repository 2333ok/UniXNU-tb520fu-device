// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../firmware/dualboot/sm8650_queue.h"

static uint8_t mem[12288] __attribute__((aligned(4096)));
static uint32_t regs[256], clk[64], submits, writes, waited;
enum Mode { GOOD, ATTENTION, SLEEP, SHORT, TIMEOUT, BAD_OCS, WRONG_TAG, BAD_SIZE };
static enum Mode mode;

static uint32_t gcc(unsigned off) { return clk[off/4]; }
static int get(uint32_t off, uint32_t *v) { *v = regs[off/4]; return 1; }
static void syncDma(int before) { (void)before; }
static void delay(unsigned us) { waited += us; }
static int put(uint32_t off, uint32_t value) {
    writes++;
    assert(off == 0x50 || off == 0x54 || off == 0x60 || off == 0x58);
    regs[off/4] = value;
    if (off != 0x58) return 1;
    submits++;
    uint32_t *t = (void *)mem, *c = t+1024;
    uint8_t *q = mem+4096, *r = q+128;
    assert(value == 1 && t[0] == 0x15000000 && t[2] == 15);
    assert(t[4] == LAPIS_IOVA+4096 && !t[5] && t[6] == 0x200010 && t[7] == 0x400001);
    assert(c[64] == LAPIS_IOVA+8192 && !c[65] && !c[66]);
    assert(q[0] == 1 && q[1] == 64 && !q[2] && !q[3]);
    if (q[16] == 0x25) {
        assert(q[15] == 8 && c[67] == 7);
        be32(mem+8192,UFS_LAST);
        be32(mem+8196,mode == BAD_SIZE ? 512 : 4096);
    } else {
        assert(q[16] == 0x28 && q[24] == 1 && q[14] == 16 && c[67] == 4095);
        assert(!memcmp(q+18,"\x03\xa1\x07\xff",4));
        mem[8192] = 0xaa;
    }
    if (mode == TIMEOUT) return 1;
    regs[off/4] = 0;
    t[2] = mode == BAD_OCS ? 3 : 0;
    r[0] = 0x21;
    if (mode == SLEEP || mode == ATTENTION) {
        r[7] = 2;
        r[11] = 20;
        r[33] = 18;
        r[34] = 0x70;
        r[36] = mode == SLEEP ? 2 : 6;
        r[46] = 4;
        r[47] = 2;
    }
    if (mode == SHORT) r[15] = 1;
    if (mode == WRONG_TAG) r[3] = 1;
    return 1;
}

int main(void) {
    UfsQueue u = {mem,LAPIS_IOVA,get,put,syncDma,delay,0};
    SavedList saved = {0};
    assert(!clocks(gcc));
    clk[1] = 1u<<31;
    clk[6] = clk[9] = clk[57] = 0x80000003;
    assert(clocks(gcc));
    clk[57] = 0x80000001;
    assert(!clocks(gcc));
    regs[0x34/4] = 1;
    regs[0x30/4] = 15;
    regs[0x50/4] = 0xff000;
    regs[0x54/4] = 8;
    unsigned bad[] = {0x24,0x58,0x78,0x60,0x80,0x30,0x34};
    for (unsigned i=0; i<sizeof(bad)/sizeof(*bad); i++) {
        regs[bad[i]/4] ^= 1;
        assert(!beginList(&u,&saved));
        regs[bad[i]/4] ^= 1;
    }
    regs[0] = 1<<30;
    regs[0x300/4] = 1;
    assert(!beginList(&u,&saved));
    regs[0x300/4] = 0;
    regs[0x20/4] = 1<<11;
    assert(!beginList(&u,&saved) && !writes);
    regs[0x20/4] = 0;
    assert(beginList(&u,&saved));
    uint8_t data[4096] = {0};
    assert(transfer(&u,0,UFS_LAST+1,data) == UfsInvalid && !submits);
    assert(capacityCheck(&u) == UfsOk);
    assert(transfer(&u,0,UFS_LAST,data) == UfsOk && data[0] == 0xaa);
    mode = BAD_SIZE;
    assert(capacityCheck(&u) == UfsInvalid);
    mode = ATTENTION;
    unsigned before = submits;
    assert(capacityCheck(&u) == UfsAttention && submits == before+2);
    mode = SLEEP;
    assert(capacityCheck(&u) == UfsSleep && submits == before+3);
    mode = SHORT;
    assert(capacityCheck(&u) == UfsFailed);
    mode = WRONG_TAG;
    assert(capacityCheck(&u) == UfsFailed);
    mode = BAD_OCS;
    assert(capacityCheck(&u) == UfsFailed && u.poisoned);
    assert(endList(&u,&saved) && regs[0x50/4] == 0xff000 && regs[0x54/4] == 8);
    u.poisoned = 0;
    mode = TIMEOUT;
    waited = 0;
    assert(beginList(&u,&saved));
    assert(capacityCheck(&u) == UfsTimeout && waited == 1000000);
    assert(!endList(&u,&saved) && saved.owned);
    assert(capacityCheck(&u) == UfsInvalid);
    puts("SM8650 queue, SCSI sense, recovery and timeout PASS");
}
