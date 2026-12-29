// SPDX-License-Identifier: BSD-2-Clause-Patent
// UFSHCI legacy single-slot transport. See OnePlus UfsDmaLayout.c / Transport.c.
// DMA: UTRL, UCD and bounce data on three distinct consecutive 4 KiB pages.
#pragma once
#include <stdint.h>

enum { UFS_FATAL = 0x71880, UFS_PAGE = 4096, UFS_LAST = 60884991 };
typedef struct {
    uint8_t *cpu;
    uint64_t bus;
    int (*get)(uint32_t reg, uint32_t *value);
    int (*put)(uint32_t reg, uint32_t value);
    void (*sync)(int before);
    void (*delay)(unsigned us);
    int poisoned;
} UfsQueue;
enum UfsResult { UfsOk, UfsAttention, UfsSleep, UfsInvalid, UfsFailed, UfsTimeout };

static void be32(uint8_t *p, uint32_t v) {
    for (int i = 3; i >= 0; i--,v >>= 8) p[i] = v;
}

static int bits(UfsQueue *u, unsigned reg, unsigned mask, unsigned expected) {
    uint32_t v;
    return u->get(reg,&v) && (v & mask) == expected;
}

static int idle(UfsQueue *u) {
    return bits(u,0x58,~0u,0) && bits(u,0x78,~0u,0) && bits(u,0x20,UFS_FATAL,0);
}

static enum UfsResult response(const uint8_t *r) {
    if (r[0] != 0x21 || r[2] || r[3] || r[6] > 1) return UfsFailed;
    if (r[7] == 2 && !r[10] && r[11] == r[33]+2 && !r[32] && r[33] >= 14 && r[33] <= 30 &&
        (r[34] & 0x7e) == 0x70) {
        if ((r[36]&15) == 6) return UfsAttention;
        // Same NOT READY as stock UFSDxe. Never send START STOP UNIT here.
        if ((r[36]&15) == 2 && r[46] == 4 && r[47] == 2) return UfsSleep;
    }
    if (r[6] || r[7] || r[1] || r[10] || (r[11] && (r[11] != 2 || r[32] || r[33])) ||
        r[12] || r[13] || r[14] || r[15])
        return UfsFailed;
    return UfsOk;
}

static enum UfsResult issue(UfsQueue *u, int capacity, uint32_t lba) {
    if (u->poisoned || !u->cpu || !u->bus || u->bus > UINT64_MAX-12287 ||
        ((uintptr_t)u->cpu | u->bus) % UFS_PAGE || lba > UFS_LAST ||
        (capacity && lba)) return UfsInvalid;
    if (!idle(u) || !bits(u,0x60,1,1) ||
        !bits(u,0x50,~0u,(uint32_t)u->bus) || !bits(u,0x54,~0u,u->bus>>32))
        return UfsFailed;
    uint32_t *t = (void *)u->cpu, *c = t+1024;
    uint8_t *q = u->cpu+4096;
    uint64_t command = u->bus+4096, data = u->bus+8192;
    uint32_t len = capacity ? 8 : UFS_PAGE;
    for (unsigned i = 0; i < 3072; i++) t[i] = 0;
    t[0] = 0x15000000;
    t[2] = 15;
    t[4] = (uint32_t)command;
    t[5] = command>>32;
    t[6] = (32<<16)|16;
    t[7] = (64<<16)|1;
    c[64] = (uint32_t)data;
    c[65] = data>>32;
    c[67] = len-1;
    q[0] = 1;
    q[1] = 0x40;
    be32(q+12,len);
    q[16] = capacity ? 0x25 : 0x28;
    if (!capacity) {
        be32(q+18,lba);
        q[24] = 1;
    }
    u->sync(1);
    u->poisoned = 1; // Never reuse descriptors on uncertain completion.
    if (!u->put(0x58,1)) return UfsFailed;
    for (unsigned i = 0; i < 10000; i++) {
        uint32_t db;
        if (!u->get(0x58,&db) || (db & ~1u)) return UfsFailed;
        if (!db) {
            u->sync(0);
            if (!idle(u) || (t[2]&255)) return UfsFailed;
            u->poisoned = 0;
            return response(q+128);
        }
        u->delay(100);
    }
    return UfsTimeout;
}

static enum UfsResult transfer(UfsQueue *u, int capacity, uint32_t lba, void *dst) {
    if (!dst) return UfsInvalid;
    enum UfsResult r = issue(u,capacity,lba);
    if (r == UfsAttention) {
        u->delay(10000);
        r = issue(u,capacity,lba);
    }
    if (r == UfsOk) {
        uint8_t *out = dst;
        for (unsigned i = 0; i < (capacity ? 8 : UFS_PAGE); i++) out[i] = u->cpu[8192+i];
    }
    return r;
}

static enum UfsResult capacityCheck(UfsQueue *u) {
    uint8_t actual[8], expected[8];
    enum UfsResult r = transfer(u,1,0,actual);
    if (r != UfsOk) return r;
    be32(expected,UFS_LAST);
    be32(expected+4,UFS_PAGE);
    for (int i = 0; i < 8; i++) if (actual[i] != expected[i]) return UfsInvalid;
    return UfsOk;
}
