// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exclusive top-bank stage-1 SMMU mapping for SM8650 UFS (SID 0x60).
// Verified on HA2437CC (B-142): supports both detached SMR=0 and unique unshared
// SMR=0x80000060, checks active-bank ASID collisions, uses 4-page dual-root L0/L1
// tables mapping only 3 private DMA pages at 1 GiB, and never writes CBAR.TYPE=0
// on detach (avoiding Qualcomm QHEE/Gunyah Stage-2 trap).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "SmmuTakeover.h"

struct LapisStream {
    unsigned cb = 0, slot = 0, bank = 0;
    uint32_t oldSmr = 0, oldS2cr = 0;
    bool armed = false;
};

template <class Read, class Write>
static bool detach(LapisStream &s, Read get, Write set) {
    if (!s.cb) return true;
    if (s.armed) {
        if (get(0x800+s.slot*4) != 0x80000060u || get(0xc00+s.slot*4) != s.bank)
            return false;
        if (!s.oldSmr) {
            set(0x800+s.slot*4,0);
            if (get(0x800+s.slot*4)) return false;
        }
        set(0xc00+s.slot*4,s.oldS2cr);
        if (get(0xc00+s.slot*4) != s.oldS2cr) return false;
        s.armed = false;
    }
    set(s.cb,0);
    if (get(s.cb)) return false;
    set(s.cb+0x618,~0u);
    set(s.cb+0x7f0,~0u);
    unsigned limit = 100000;
    while (get(s.cb+0x7f4)&1) if (!--limit) return false;
    // Leave CB[bank] disabled (SCTLR=0) in VA64 Stage-1 bypass (CBAR=0x10000, CBA2R=1):
    // QHEE/Gunyah traps writing CBAR.TYPE=0 back to a Stage-1 bank, and ShengUfs
    // expects VA64 Stage-1 bypass with SCTLR=0 on handoff.
    s.cb = 0;
    return true;
}

// 4-page dual-root L0/L1/L2/L3 table (16 KiB) mapping only private DMA pages
// (default 3, up to 512) at IOVA 1 GiB (0x40000000). Page tables themselves are never DMA-accessible.
template <class Read, class Write, class Clean>
static bool attach(LapisStream &s, uint64_t *table, uint64_t phys, Read get, Write set, Clean clean,
                   unsigned dmaPages = 3u) {
    if ((get(0) & 0x409u) != 0x400u) return false;
    uint32_t id0 = get(0x20), id1 = get(0x24), id2 = get(0x28);
    unsigned count = id0 & 255u, banks = id1 & 255u;
    unsigned pages = 2u << ((id1 >> 28) & 7u);
    if (s.cb || !table || !phys || (phys & 4095u) || dmaPages < 3u || dmaPages > 512u ||
        phys > (1ULL<<36)-(4u+dmaPages)*4096ULL ||
        !(id0 & (1u<<27)) || !(id0 & (1u<<30)) || !(id2 & (1u<<12)) ||
        (id2 & 15u) != 1u || !count || count > 128u || (id1 >> 31) ||
        banks < 2u || banks > 128u || (pages + banks) * 4096u > 0xd0000u) return false;

    unsigned bank = banks - 1u;
    unsigned slot = ~0u, matches = 0;
    uint32_t matchSmr = 0, matchS2cr = 0;
    for (unsigned i = 0; i < count; i++) {
        uint32_t smr = get(0x800 + 4u * i);
        if (!(smr >> 31)) {
            if (slot == ~0u) slot = i;
            continue;
        }
        uint32_t s2cr = get(0xc00 + 4u * i);
        uint32_t mask = (smr >> 16) & 0x7fffu;
        bool trans = ((s2cr >> 16) & 3u) == 0;
        if (!(((smr & 0xffffu) ^ 0x60u) & ~mask)) {
            matches++;
            if (matches > 1u || mask || !trans || (s2cr & 255u) >= banks) return false;
            slot = i;
            matchSmr = smr;
            matchS2cr = s2cr;
        } else if (trans && (s2cr & 255u) == bank) {
            return false;
        }
    }
    if (slot == ~0u) return false;
    if (matches == 1u) {
        unsigned oldBank = matchS2cr & 255u;
        for (unsigned i = 0; i < count; i++) {
            if (i == slot) continue;
            uint32_t smr = get(0x800 + 4u * i);
            if (!(smr >> 31)) continue;
            uint32_t s2cr = get(0xc00 + 4u * i);
            if (((s2cr >> 16) & 3u) == 0 && (s2cr & 255u) == oldBank) return false;
        }
    }
    unsigned cb = (pages + bank) * 4096u;
    if (get(cb) & 1u) return false;
    // Active-bank ASID collision check (ASID == bank).
    for (unsigned b = 0; b < banks; b++) {
        if (b == bank) continue;
        unsigned ob = (pages + b) * 4096u;
        if (!(get(ob) & 1u) || !((get(0x1000 + 4u * b) >> 16) & 3u)) continue;
        if ((get(ob + 0x24u) >> 16) == bank || (get(ob + 0x2cu) >> 16) == bank) return false;
    }

    for (unsigned i = 0; i < 2048; i++) table[i] = 0;
    table[0] = (phys + 4096) | 3ULL;
    table[1] = table[512 + 1] = (phys + 8192) | 3ULL;
    table[1024] = (phys + 12288) | 3ULL;
    for (unsigned i = 0; i < dmaPages; i++)
        table[1536 + i] = (phys + (4u + i) * 4096ULL) | 0x743ULL | (3ULL << 53);
    clean();

    s.slot = slot;
    s.bank = bank;
    s.cb = cb;
    s.oldSmr = matches ? matchSmr : 0u;
    s.oldS2cr = matches ? matchS2cr : get(0xc00 + 4u * slot);

    set(cb, 0);
    set(0x1800 + 4u * bank, 1u);
    set(0x1000 + 4u * bank, 1u << 16);
    if (get(0x1800 + 4u * bank) != 1u || get(0x1000 + 4u * bank) != (1u << 16)) {
        s.cb = 0; return false;
    }
    auto put = [&](unsigned off, uint32_t v) { set(cb + off, v); };
    put(0x10, ((id2 >> 4) & 7u) | (7u << 15));
    put(0x20, uint32_t(phys));
    put(0x24, uint32_t(phys >> 32) | (bank << 16));
    put(0x28, 0);
    put(0x2c, bank << 16);
    put(0x30, 28u | (1u << 8) | (1u << 10) | (3u << 12) | (1u << 23));
    put(0x34, 0);
    put(0x38, 0x0444ffu);
    put(0x3c, 0);
    put(0x58, get(cb + 0x58));
    put(0x618, ~0u);
    put(0x7f0, ~0u);
    unsigned limit = 100000;
    while (get(cb + 0x7f4) & 1u) if (!--limit) { s.cb = 0; return false; }
    put(0, 0x67u);
    if (get(cb) != 0x67u) { s.cb = 0; return false; }
    set(0xc00 + 4u * slot, bank);
    if (get(0xc00 + 4u * slot) != bank) { s.cb = 0; return false; }
    if (!s.oldSmr) set(0x800 + 4u * slot, 0x80000060u);
    if (get(0x800 + 4u * slot) != 0x80000060u) { s.cb = 0; return false; }
    s.armed = true;
    return true;
}
