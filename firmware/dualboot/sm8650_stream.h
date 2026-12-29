// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exclusive, fresh SID only. Reuse the same ownership planner as NativeUfs.
// Adapted from OnePlus Stream.cpp (c5dee36f), with no inherited CB takeover.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "SmmuTakeover.h"

struct LapisStream {
    unsigned cb = 0, slot = 0, bank = 0;
    uint32_t oldS2cr = 0, oldCbar = 0, oldCba2r = 0;
    bool armed = false;
};

template <class Read, class Write>
static bool detach(LapisStream &s, Read get, Write set) {
    if (!s.cb) return true;
    if (s.armed) {
        if (get(0x800+s.slot*4) != 0x80000060 || get(0xc00+s.slot*4) != s.bank)
            return false;
        set(0x800+s.slot*4,0);
        if (get(0x800+s.slot*4)) return false;
        s.armed = false;
    }
    set(s.cb,0);
    if (get(s.cb)) return false;
    set(s.cb+0x618,~0u);
    set(s.cb+0x7f0,~0u);
    unsigned limit = 100000;
    while (get(s.cb+0x7f4)&1) if (!--limit) return false;
    set(0xc00+s.slot*4,s.oldS2cr);
    set(0x1000+s.bank*4,s.oldCbar);
    set(0x1800+s.bank*4,s.oldCba2r);
    if (get(0xc00+s.slot*4) != s.oldS2cr || get(0x1000+s.bank*4) != s.oldCbar ||
        get(0x1800+s.bank*4) != s.oldCba2r) return false;
    s.cb = 0;
    return true;
}

// 36-bit stage 1 starts at L1. Map exactly three DMA pages at 1 GiB.
// The page tables themselves are never accessible through the stream.
template <class Read, class Write, class Clean>
static bool attach(LapisStream &s, uint64_t *table, uint64_t phys, Read get, Write set, Clean clean) {
    // Require enabled translation and fault-on-unmatched stream policy.
    // EXIDENABLE would move the valid bit out of SMR.
    if ((get(0) & 0x409) != 0x400) return false;
    if (s.cb || !table || !phys || (phys & 4095) || phys > (1ULL<<36)-6*4096 ||
        (get(0x20)&255) > 128 || (get(0x28)&15) != 1) return false;
    const auto plan = planUfsSmmuBank(0x60,phys,6*4096,get,0);
    if (plan.error || plan.move || plan.reuse || get(0x800+4*plan.slot) ||
        get((plan.pages+plan.bank)*4096)) return false;
    for (unsigned i=0; i<1536; i++) table[i] = 0;
    table[1] = (phys+4096) | 3;
    table[512] = (phys+8192) | 3;
    for (unsigned i=0; i<3; i++)
        table[1024+i] = (phys+(3+i)*4096) | 0x743ULL | (3ULL<<53);
    clean();
    s.slot = plan.slot;
    s.bank = plan.bank;
    s.cb = (plan.pages+s.bank)*4096;
    s.oldS2cr = get(0xc00+4*s.slot);
    s.oldCbar = get(0x1000+4*s.bank);
    s.oldCba2r = get(0x1800+4*s.bank);
    set(0x1800+4*s.bank,1);
    set(0x1000+4*s.bank,1u<<16);
    if (get(0x1800+4*s.bank) != 1 || get(0x1000+4*s.bank) != (1u<<16)) return false;
    auto put = [&](unsigned off, uint32_t v) { set(s.cb+off,v); };
    put(0x10,((get(0x28)>>4)&7) | (7u<<15));
    put(0x20,uint32_t(phys));
    put(0x24,uint32_t(phys>>32) | (s.bank<<16));
    put(0x28,0);
    put(0x2c,s.bank<<16);
    put(0x30,28 | (1u<<8) | (1u<<10) | (3u<<12) | (1u<<23));
    put(0x34,0);
    put(0x38,0x0444ff);
    put(0x3c,0);
    put(0x618,~0u);
    put(0x7f0,~0u);
    unsigned limit = 100000;
    while (get(s.cb+0x7f4)&1) if (!--limit) return false;
    put(0,0x67);
    if (get(s.cb) != 0x67) return false;
    set(0xc00+4*s.slot,s.bank);
    if (get(0xc00+4*s.slot) != s.bank) return false;
    set(0x800+4*s.slot,0x80000060);
    s.armed = true;
    return get(0x800+4*s.slot) == 0x80000060;
}
