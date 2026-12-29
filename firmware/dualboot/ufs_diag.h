// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only observations. Do not infer controller ownership from an idle queue.
#pragma once
#include "lapis_esp.h"
#include "sm8650_clocks.h"

enum { SMMU_BASE = 0x15000000, SID = 0x60 };
typedef uint32_t (*ReadReg)(unsigned);
typedef struct {
    uint32_t cap, version, hce, hcs, is, ie, db, tm, run, tmRun, mcq;
} Hci;
typedef struct {
    uint32_t cr, id0, id1, id2, gfsr, valid, matches, slot, smr, route;
    uint32_t peers, topUsers, topCtl, bankCtl;
} Streams;

static const char *controller(ReadReg gcc, ReadReg reg, Hci *h) {
    h->cap = h->version = UINT32_MAX;
    h->hce = h->hcs = h->is = h->ie = h->mcq = UINT32_MAX;
    h->db = h->tm = h->run = h->tmRun = UINT32_MAX;
    if (!clocks(gcc)) return "CLOCK_OFF";
    h->cap = reg(0);
    h->version = reg(8);
    h->hce = reg(0x34);
    if (h->cap == UINT32_MAX || h->hce == UINT32_MAX) return "INVALID";
    if (!(h->hce&1)) return "DISABLED";
    h->hcs = reg(0x30);
    h->is = reg(0x20);
    h->ie = reg(0x24);
    h->mcq = (h->cap & (1u<<30)) ? reg(0x300) : 0;
    if (h->hcs == UINT32_MAX || h->is == UINT32_MAX || h->ie == UINT32_MAX || h->mcq == UINT32_MAX)
        return "INVALID";
    if (h->is & 0x71880) return "FATAL";
    if (h->mcq&1) return "MCQ";
    h->db = reg(0x58);
    h->tm = reg(0x78);
    h->run = reg(0x60);
    h->tmRun = reg(0x80);
    if (h->run == UINT32_MAX || h->tmRun == UINT32_MAX) return "INVALID";
    if (h->db || h->tm || (h->run&1) || (h->tmRun&1) || h->ie) return "BUSY";
    return (h->hcs&15) == 15 ? "STOPPED_READY" : "NOT_READY";
}

// Same SMR mask semantics as NativeUfs::inspectSmmu. Reject extended IDs,
// inaccessible group ranges, inconsistent samples and unsupported CB geometry.
static const char *ownership(ReadReg read, Streams *s) {
    volatile uint8_t users[128];
    for (unsigned i=0; i<128; i++) users[i] = 0;
    s->valid = s->matches = 0;
    s->peers = s->topUsers = s->smr = s->route = UINT32_MAX;
    s->slot = s->topCtl = s->bankCtl = UINT32_MAX;
    s->cr = read(0);
    s->id0 = read(0x20);
    s->id1 = read(0x24);
    s->id2 = read(0x28);
    s->gfsr = read(0x48);
    unsigned count = s->id0&255, banks = s->id1&255;
    unsigned pages = 1u << (((s->id1>>28)&7)+1);
    if ((s->cr&9) || !(s->id0&(1u<<27)) || !count || count>128 || banks<2 ||
        banks>128 || (s->id1>>31) || pages>128 || (pages+banks)*4096>0xd0000 ||
        s->id2 == UINT32_MAX) return "UNSUPPORTED";
    for (unsigned i=0; i<count; i++) {
        uint32_t m = read(0x800+4*i);
        if (!(m>>31)) continue;
        uint32_t route = read(0xc00+4*i);
        if (m == UINT32_MAX || route == UINT32_MAX || ((route>>16)&3) == 3) return "INVALID";
        s->valid++;
        if (((route>>16)&3) == 0) {
            unsigned bank = route&255;
            if (bank >= banks) return "INVALID";
            users[bank]++;
        }
        unsigned mask = (m>>16)&0x7fff;
        if ((m^SID)&0xffff&~mask) continue;
        s->matches++;
        if (s->matches == 1) {
            s->slot = i;
            s->smr = m;
            s->route = route;
        }
    }
    s->topUsers = users[banks-1];
    s->topCtl = read((pages+banks-1)*4096);
    if (s->topCtl == UINT32_MAX) return "INVALID";
    if (s->matches > 1) return "MULTIPLE";
    if (!s->matches) return (s->cr&0x400) ? "UNMATCHED_FAULT" : "UNMATCHED_BYPASS";
    if (read(0x800+4*s->slot) != s->smr || read(0xc00+4*s->slot) != s->route)
        return "UNSTABLE";
    unsigned type = (s->route>>16)&3;
    if (type == 2) return "FAULT";
    if (type == 1) return "BYPASS";
    unsigned bank = s->route&255;
    s->peers = users[bank]-1;
    s->bankCtl = read((pages+bank)*4096);
    if (s->bankCtl == UINT32_MAX) return "INVALID";
    if (s->peers || (s->smr&0x7fff0000)) return "SHARED";
    return s->bankCtl&1 ? "TRANSLATED" : "CONTEXT_OFF";
}

// Match the *file* GUID, not merely the LU0 hardware device path.
static int stockFile(const uint8_t *p, unsigned n) {
    static const uint8_t file[] = {
        4,6,20,0,0x8e,0xcd,0x35,0x0d,0xea,0x97,0x9a,0x4f,
        0x96,0xaf,0x0f,0x0d,0x89,0xf7,0x65,0x67,127,255,4,0
    };
    while (p && n >= 4) {
        unsigned len = p[2]+(p[3]<<8);
        if (len < 4 || len>n || p[0] == 127) return 0;
        if (p[0] == 4 && p[1] == 6)
            return len == 20 && n >= sizeof(file) && same(p,file,20) && same(p+20,file+20,4);
        n -= len;
        p += len;
    }
    return 0;
}

static int contains(uint64_t base, uint64_t size, uint64_t pc) {
    return base && pc >= base && pc-base < size && size <= UINT64_MAX-base;
}

// Primary GPT header only. Stock Android doesn't need a macos_esp.
static int primary(uint8_t *p) {
    uint32_t len = le(p+12), check = le(p+16);
    if (!same(p,"EFI PART",8) || len < 92 || len > BLOCK || le(p+8) != 65536 ||
        le(p+20) || le(p+24) != 1 || le(p+28) || le(p+32) != LAST || le(p+36)) return 0;
    for (int i=16; i<20; i++) p[i]=0;
    return crc(p,len) == check;
}
