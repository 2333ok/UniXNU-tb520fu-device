// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdio>
#include "../firmware/dualboot/sm8650_stream.h"

static uint32_t regs[0xd0000/4];
static uint64_t table[1536];
int main() {
    unsigned writes = 0;
    bool clean = false;
    auto get = [](unsigned off) { assert(off < sizeof(regs)); return regs[off/4]; };
    auto set = [&](unsigned off,uint32_t v) {
        assert(clean && off < sizeof(regs));
        regs[off/4] = v;
        writes++;
    };
    LapisStream s;
    auto start = [&]() { return attach(s,table,0x120000000,get,set,[&](){clean=true;}); };
    assert(!start());
    regs[8] = (1u<<30)|64;
    regs[9] = (5u<<28)|16;
    regs[10] = (1u<<12)|0x121;
    assert(!start() && !writes);
    regs[0] = 0x400;
    regs[0x800/4] = 0x80000060;
    assert(!start());
    regs[0x800/4] = 0x80000072;
    regs[0xc00/4] = 15;
    assert(!start());
    regs[0xc00/4] = 2;
    regs[79*1024] = 1;
    assert(!start() && !writes);
    regs[79*1024] = 0;
    assert(start() && s.armed && s.bank == 15);
    assert(get(0x800+4*s.slot) == 0x80000060 && get(0xc00+4*s.slot) == 15);
    for (unsigned i=0; i<1536; i++) {
        if (i == 1) assert(table[i] == 0x120001003);
        else if (i == 512) assert(table[i] == 0x120002003);
        else if (i >= 1024 && i < 1027)
            assert(table[i] == ((0x120003000ull+(i-1024)*4096) | 0x743 | (3ull<<53)));
        else assert(table[i] == 0);
    }
    assert(!start());
    regs[0xc00/4+s.slot] = 3;
    assert(!detach(s,get,set));
    regs[0xc00/4+s.slot] = 15;
    assert(detach(s,get,set) && !s.cb && !get(0x800+4*s.slot));
    assert(get(0x800) == 0x80000072 && get(0xc00) == 2);
    regs[79*1024+0x7f4/4] = 1;
    assert(!start() && !s.armed && !get(0x800+4*s.slot));
    assert(!detach(s,get,set));
    regs[79*1024+0x7f4/4] = 0;
    assert(detach(s,get,set));
    puts("SM8650 SID ownership, three DMA pages and release PASS");
}
