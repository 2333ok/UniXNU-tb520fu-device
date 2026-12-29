// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../firmware/dualboot/sm8650_queue.h"

static uint8_t mem[18 * 4096] __attribute__((aligned(4096)));
static uint32_t regs[256], clk[64], submits, writes, waited;
enum Mode { GOOD, ATTENTION, SLEEP, SHORT, TIMEOUT, BAD_OCS, WRONG_TAG, BAD_SIZE };
static enum Mode mode;
static uint8_t pwrMode = 0x33;

static uint32_t gcc(unsigned off) { return clk[off/4]; }
static int get(uint32_t off, uint32_t *v) { *v = regs[off/4]; return 1; }
static void syncDma(int before) { (void)before; }
static void delay(unsigned us) { waited += us; }
static int put(uint32_t off, uint32_t value) {
    writes++;
    assert(off == 0x20 || off == 0x50 || off == 0x54 || off == 0x60 || off == 0x58);
    if (off == 0x20) { regs[off/4] &= ~value; return 1; }
    regs[off/4] = value;
    if (off != 0x58) return 1;
    submits++;
    uint32_t *t = (void *)mem, *c = t+1024;
    uint8_t *q = mem+4096, *r = q+128;
    assert(value == 1 && t[2] == 15);
    assert(t[4] == LAPIS_IOVA+4096 && !t[5]);
    if (mode == TIMEOUT) return 1;
    regs[off/4] = 0;
    t[2] = mode == BAD_OCS ? 3 : 0;
    if (q[0] == 0x00) {
        r[0] = 0x20;
        return 1;
    }
    if (q[0] == 0x16 && q[12] == 3 && q[13] == 2) {
        r[0] = 0x36; r[12] = 3; r[13] = 2; r[23] = pwrMode;
        return 1;
    }
    if (q[0] == 0x01 && q[2] == 0xd0 && q[16] == 0x1b && q[20] == 0x10) {
        r[0] = 0x21; r[2] = 0xd0;
        pwrMode = 0x11;
        return 1;
    }
    assert(t[0] == 0x15000000 && t[6] == 0x200010 && t[7] == 0x400001);
    assert(c[64] == LAPIS_IOVA+8192 && !c[65] && !c[66]);
    assert(q[0] == 1 && q[1] == 64 && !q[2] && !q[3]);
    if (q[16] == 0x25) {
        assert(q[15] == 8 && c[67] == 7);
        be32(mem+8192,UFS_LAST);
        be32(mem+8196,mode == BAD_SIZE ? 512 : 4096);
    } else {
        uint16_t blks = ((uint16_t)q[23] << 8) | q[24];
        uint32_t expectedBytes = (uint32_t)blks * 4096u;
        assert(q[16] == 0x28 && blks >= 1 && blks <= UFS_MAX_BLOCKS && c[67] == expectedBytes - 1u);
        uint32_t reqBytes = ((uint32_t)q[12] << 24) | ((uint32_t)q[13] << 16) | ((uint32_t)q[14] << 8) | q[15];
        assert(reqBytes == expectedBytes);
        for (uint16_t b = 0; b < blks; b++) mem[8192 + b * 4096] = (uint8_t)(0xaa + b);
    }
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
    clk[1] = 0xf822f800u;
    clk[6] = clk[57] = 1u;
    clk[9] = LAPIS_AHB_HWCG_OFF;
    assert(clocks(gcc));
    clk[57] = 0x80000003u; // AGGR cannot be HWCG/OFF
    assert(!clocks(gcc));
    clk[57] = 1u;
    regs[0x08/4] = 0x400u;
    regs[0x20/4] = 0x400u;
    regs[0x34/4] = 1;
    regs[0x30/4] = 0x10f;
    regs[0x50/4] = 0xd2f30000u;
    regs[0x54/4] = 0;
    regs[0x60/4] = 1; // Real HA2437CC ABL handoff has UTRLRSR=1
    unsigned bad[] = {0x24,0x58,0x78,0x80,0x30,0x34};
    for (unsigned i=0; i<sizeof(bad)/sizeof(*bad); i++) {
        regs[bad[i]/4] ^= 1;
        assert(!quiesceList(&u,&saved));
        regs[bad[i]/4] ^= 1;
    }
    regs[0] = 1u<<30;
    regs[0x300/4] = 1;
    assert(!quiesceList(&u,&saved));
    regs[0x300/4] = 0;
    regs[0x20/4] = 1u<<11;
    assert(!quiesceList(&u,&saved) && !writes);
    regs[0x20/4] = 0x400u;
    assert(quiesceList(&u,&saved) && regs[0x60/4] == 0);
    assert(beginList(&u,&saved) && regs[0x60/4] == 1 && regs[0x20/4] == 0);
    assert(ufsNop(&u) == UfsOk);
    assert(pwrMode == 0x33 && ufsWakeActive(&u) == UfsOk && pwrMode == 0x11);
    uint8_t data[16 * 4096] = {0};
    assert(transfer(&u,0,UFS_LAST+1,data) == UfsInvalid);
    assert(capacityCheck(&u) == UfsOk);
    assert(transfer(&u,0,UFS_LAST,data) == UfsOk && data[0] == 0xaa);
    assert(transferBlocks(&u,0,0,data) == UfsInvalid);
    assert(transferBlocks(&u,0,17,data) == UfsInvalid);
    assert(transferBlocks(&u,UFS_LAST,2,data) == UfsInvalid);
    assert(transferBlocks(&u,0,16,data) == UfsOk && data[0] == 0xaa && data[15*4096] == (uint8_t)(0xaa + 15));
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
    assert(endList(&u,&saved) && regs[0x60/4] == 0 && regs[0x50/4] == 0xd2f30000u && regs[0x54/4] == 0);
    u.poisoned = 0;
    mode = TIMEOUT;
    waited = 0;
    assert(quiesceList(&u,&saved) && beginList(&u,&saved));
    assert(capacityCheck(&u) == UfsTimeout && waited == 1000000);
    assert(!endList(&u,&saved) && saved.owned);
    assert(capacityCheck(&u) == UfsInvalid);
    puts("SM8650 live-quiesce, wake, SCSI sense, recovery and timeout PASS");
    return 0;
}
