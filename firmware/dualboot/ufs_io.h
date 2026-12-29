// SPDX-License-Identifier: BSD-2-Clause-Patent
// UFSHCI legacy single-slot transport. See OnePlus UfsDmaLayout.c / Transport.c.
// DMA: UTRL, UCD and bounce data on three distinct consecutive 4 KiB pages.
#pragma once
#include <stdint.h>

enum { UFS_FATAL = 0x71880, UFS_PAGE = 4096, UFS_LAST = 60884991, UFS_MAX_BLOCKS = 16 };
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

static inline enum UfsResult issueBlocks(UfsQueue *u, uint32_t lba, uint16_t blocks) {
    if (u->poisoned || !u->cpu || !u->bus || !blocks || blocks > UFS_MAX_BLOCKS ||
        u->bus > UINT64_MAX - (uint64_t)(2u + blocks) * UFS_PAGE + 1u ||
        ((uintptr_t)u->cpu | u->bus) % UFS_PAGE || lba > UFS_LAST ||
        (uint32_t)(blocks - 1u) > UFS_LAST - lba) return UfsInvalid;
    if (!idle(u) || !bits(u,0x60,1,1) ||
        !bits(u,0x50,~0u,(uint32_t)u->bus) || !bits(u,0x54,~0u,u->bus>>32))
        return UfsFailed;
    uint32_t *t = (void *)u->cpu, *c = t+1024;
    uint8_t *q = u->cpu+4096;
    uint64_t command = u->bus+4096, data = u->bus+8192;
    uint32_t len = (uint32_t)blocks * UFS_PAGE;
    for (unsigned i = 0; i < 2048; i++) t[i] = 0;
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
    q[16] = 0x28;
    be32(q+18,lba);
    q[23] = (uint8_t)(blocks >> 8);
    q[24] = (uint8_t)(blocks & 0xffu);
    u->sync(1);
    u->poisoned = 1;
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

static inline enum UfsResult transferBlocks(UfsQueue *u, uint32_t lba, uint16_t blocks, void *dst) {
    if (!dst || !blocks || blocks > UFS_MAX_BLOCKS) return UfsInvalid;
    enum UfsResult r = issueBlocks(u,lba,blocks);
    if (r == UfsAttention) {
        u->delay(10000);
        r = issueBlocks(u,lba,blocks);
    }
    if (r == UfsOk) {
        uint8_t *out = dst;
        uint32_t bytes = (uint32_t)blocks * UFS_PAGE;
        for (uint32_t i = 0; i < bytes; i++) out[i] = u->cpu[8192+i];
    }
    return r;
}

static inline enum UfsResult submitNoData(UfsQueue *u) {
    if (u->poisoned || !u->cpu || !u->bus || u->bus > UINT64_MAX-8191 ||
        ((uintptr_t)u->cpu | u->bus) % UFS_PAGE) return UfsInvalid;
    if (!idle(u) || !bits(u,0x60,1,1) ||
        !bits(u,0x50,~0u,(uint32_t)u->bus) || !bits(u,0x54,~0u,u->bus>>32))
        return UfsFailed;
    u->sync(1);
    u->poisoned = 1;
    if (!u->put(0x58,1)) return UfsFailed;
    for (unsigned i = 0; i < 10000; i++) {
        uint32_t db;
        if (!u->get(0x58,&db) || (db & ~1u)) return UfsFailed;
        if (!db) {
            u->sync(0);
            uint32_t *t = (void *)u->cpu;
            if (!idle(u) || (t[2]&255)) return UfsFailed;
            u->poisoned = 0;
            return UfsOk;
        }
        u->delay(100);
    }
    return UfsTimeout;
}

static inline enum UfsResult ufsNop(UfsQueue *u) {
    uint32_t *t = (void *)u->cpu;
    uint8_t *q = u->cpu+4096, *r = q+128;
    uint64_t command = u->bus+4096;
    if (!t) return UfsInvalid;
    for (unsigned i = 0; i < 2048; i++) t[i] = 0;
    t[0] = (1u<<28)|(1u<<24);
    t[2] = 15;
    t[4] = (uint32_t)command;
    t[5] = command>>32;
    t[6] = (32u<<16)|8u;
    enum UfsResult st = submitNoData(u);
    if (st != UfsOk) return st;
    return ((r[0]&0x3fu) == 0x20u && !r[3] && !r[6] && !r[10] && !r[11]) ? UfsOk : UfsFailed;
}

static inline enum UfsResult ufsReadPowerMode(UfsQueue *u, uint8_t *mode) {
    uint32_t *t = (void *)u->cpu;
    uint8_t *q = u->cpu+4096, *r = q+128;
    uint64_t command = u->bus+4096;
    if (!t || !mode) return UfsInvalid;
    for (unsigned i = 0; i < 2048; i++) t[i] = 0;
    t[0] = (1u<<28)|(1u<<24);
    t[2] = 15;
    t[4] = (uint32_t)command;
    t[5] = command>>32;
    t[6] = (32u<<16)|8u;
    q[0] = 0x16u; q[5] = 1u; q[12] = 3u; q[13] = 2u;
    enum UfsResult st = submitNoData(u);
    if (st != UfsOk) return st;
    if ((r[0]&0x3fu) != 0x36u || r[3] || r[6] || r[12] != 3u || r[13] != 2u) return UfsFailed;
    *mode = r[23];
    return UfsOk;
}

// Wake UFS device from Sleep (0x22) or PowerDown (0x33, observed on HA2437CC B-142)
// to Active (0x11) via W-LUN 0xD0 START STOP UNIT (PC=1, no data). Matches OnePlus Transport.c.
static inline enum UfsResult ufsWakeActive(UfsQueue *u) {
    uint8_t mode = 0xffu;
    enum UfsResult st = ufsReadPowerMode(u,&mode);
    if (st != UfsOk) return st;
    if (mode == 0x11u || !mode) return UfsOk;
    if (mode != 0x22u && mode != 0x33u) return UfsFailed;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        uint32_t *t = (void *)u->cpu;
        uint8_t *q = u->cpu+4096, *r = q+128;
        uint64_t command = u->bus+4096;
        for (unsigned i = 0; i < 2048; i++) t[i] = 0;
        t[0] = (1u<<28)|(1u<<24);
        t[2] = 15;
        t[4] = (uint32_t)command;
        t[5] = command>>32;
        t[6] = (32u<<16)|16u;
        q[0] = 1u; q[2] = 0xd0u; q[16] = 0x1bu; q[20] = 0x10u;
        st = submitNoData(u);
        if (st != UfsOk) return st;
        if ((r[0]&0x3fu) != 0x21u || r[2] != 0xd0u || r[3] || r[6] > 1u) return UfsFailed;
        if (!r[6] && !r[7]) {
            st = ufsReadPowerMode(u,&mode);
            if (st != UfsOk) return st;
            return (mode == 0x11u || !mode) ? UfsOk : UfsFailed;
        }
        if (r[7] == 2u && !r[10] && r[11] == r[33]+2 && !r[32] && r[33] >= 14 && r[33] <= 30 &&
            (r[34]&0x7eu) == 0x70u && ((r[36]&15) == 6 || ((r[36]&15) == 2 && r[46] == 4 && r[47] == 1))) {
            u->delay(10000);
            continue;
        }
        return UfsFailed;
    }
    return UfsFailed;
}
