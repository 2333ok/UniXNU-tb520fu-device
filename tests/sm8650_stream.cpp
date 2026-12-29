// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../firmware/dualboot/sm8650_stream.h"

static uint32_t regs[0xd0000/4];
static uint64_t table[2048];
int main() {
    unsigned writes = 0;
    bool clean = false;
    auto get = [](unsigned off) { assert(off < sizeof(regs)); return regs[off/4]; };
    auto set = [&](unsigned off,uint32_t v) {
        assert(clean && off < sizeof(regs));
        if (off >= 0x1000u && off < 0x1800u) assert(((v >> 16) & 3u) != 0u); // QHEE Stage-2 trap guard
        if ((off & 0xfffu) == 0x7f0u) { regs[(off - 0x7f0u + 0x7f4u)/4] = 0; writes++; return; }
        regs[off/4] = v;
        writes++;
    };
    LapisStream s;
    auto start = [&]() { return attach(s,table,0x120000000ULL,get,set,[&](){clean=true;}); };
    assert(!start());
    // Exact HA2437CC geometry (107 SMRs, 128 pages, 71 CBs, 36-bit IAS/OAS/UBS)
    regs[8] = 0x4c017e6bu;
    regs[9] = 0x60000047u;
    regs[10] = 0x00005111u;
    assert(!start() && !writes);
    regs[0] = 0x00290406u;

    // 1. Unique unshared SID 0x60 on CB0 (pre-detach real HA2437CC state) -> moves to CB70 and restores CB0 on detach!
    regs[0x800/4] = 0x80000060u;
    regs[0xc00/4] = 0u;
    regs[(128u*4096u)/4] = 0x0a9f00e0u;
    // Shared CB0 must be refused:
    regs[0x804/4] = 0x80000540u;
    regs[0xc04/4] = 0u;
    assert(!start() && !writes);
    regs[0xc04/4] = 1u;
    // Top bank busy must be refused:
    regs[0xc04/4] = 70u;
    assert(!start() && !writes);
    regs[0xc04/4] = 1u;
    // Active bank ASID collision (ASID=70) must be refused:
    regs[(128u+1u)*4096u/4] = 1u;
    regs[0x1000/4 + 1u] = 1u << 16;
    regs[((128u+1u)*4096u + 0x24u)/4] = 70u << 16;
    assert(!start() && !writes);
    regs[((128u+1u)*4096u + 0x24u)/4] = 1u << 16;
    // Attach succeeds on slot 0 -> CB70, leaving CB0 untouched:
    assert(start() && s.armed && s.slot == 0 && s.bank == 70);
    assert(get(0x800) == 0x80000060u && get(0xc00) == 70u);
    assert(table[0] == 0x120001003ULL && table[1] == 0x120002003ULL && table[513] == 0x120002003ULL);
    assert(table[1024] == 0x120003003ULL);
    for (unsigned i=0; i<3; i++)
        assert(table[1536+i] == ((0x120004000ULL + i*4096ULL) | 0x743ULL | (3ULL<<53)));
    assert(detach(s,get,set) && !s.cb && get(0x800) == 0x80000060u && get(0xc00) == 0u);
    assert(get((128u+70u)*4096u) == 0u && get(0x1000+4*70) == (1u<<16) && get(0x1800+4*70) == 1u);
    assert(get(128u*4096u) == 0x0a9f00e0u);

    // 2. Detached SMR[0] path (exact LanaiPkg ArmSmmuDetach post-state on HA2437CC B-143:
    //    SMR0=0x00000060 VALID=0, S2CR0=0x00020000) with 18 DMA pages (64 KiB bounce buffer).
    regs[0x800/4] = 0x00000060u;
    regs[0xc00/4] = 0x00020000u;
    assert(attach(s,table,0x120000000ULL,get,set,[&](){clean=true;},18u) && s.armed && s.slot == 0 && s.bank == 70);
    for (unsigned i=0; i<18; i++)
        assert(table[1536+i] == ((0x120004000ULL + i*4096ULL) | 0x743ULL | (3ULL<<53)));
    assert(table[1536+18] == 0);
    assert(get(0x800) == 0x80000060u && get(0xc00) == 70u);
    assert(detach(s,get,set) && !s.cb && get(0x800) == 0u && get(0xc00) == 0x00020000u);

    puts("SM8650 4-page SMMU, ASID check, QHEE-safe detach and release PASS");
    return 0;
}
