// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuWifi/WifiDma.h"
#include <cassert>

int main()
{
    using namespace LapisWifi;
    uint64_t words[3072] = {}, root = 0;
    auto page = [](unsigned i) { return 0x800000000ull + i * 16384; };
    assert(makeTables(words, page, root));
    static uint64_t large[34 * 512];
    assert(!makeTables(large, page, root, residentBytes + 4096));
    assert(makeTables(large, page, root, residentBytes));
    for (unsigned i = 0; i < 32; ++i) assert(large[704+i] == page(2+i) + 3);
    assert(!large[736]);
    for (unsigned i = 0; i < 16384; ++i) assert((large[1024+i] & 0xffffff000ull) == page(34+i));
    assert(root == page(0) && words[2] == page(1) + 3);
    for (unsigned i = 0; i < 1024; ++i)
        if (i >= 704 && i < 708) assert(words[i] == page(i - 702) + 3);
        else if (i != 2) assert(!words[i]);
    for (unsigned i = 0; i < 2048; ++i)
        assert((words[i + 1024] & 0xffffff000ull) == page(i + 6));
    assert(!makeTables(words, [](unsigned) { return 1ull << 36; }, root));
    assert(!makeTables(words, [](unsigned) { return 4097; }, root));

    tb710fu_apps_smmu_geometry g = {};
    g.id0 = 1u << 30;
    g.id2 = 1u << 12;
    g.address_bits = 36;
    g.groups = 4;
    g.banks = 16;
    g.pages = 16;
    Route route = {};
    RouteTrace trace = {};
    uint32_t regs[32768] = {};
    auto read = [&](unsigned offset) { return regs[offset/4]; };
    regs[0x800/4] = 0x80000040;
    regs[0xc00/4] = 7;
    regs[22 * 1024] = 1;
    assert(selectRoute(g, read, route, trace) && route.bank == 5 && route.group == 1);
    regs[0x804/4] = 0x80011400;
    assert(!selectRoute(g, read, route, trace));
    assert(trace.reason == 3 && trace.index == 1 && trace.smr == 0x80011400);
    regs[0x804/4] = 0x80001401;
    regs[0xc04/4] = 6;
    assert(selectRoute(g, read, route, trace) && route.reuse && route.group == 1 && route.bank == 5);
    assert(route.priorSmr == 0x80001401 && route.priorS2cr == 6);
    regs[0x808/4] = 0x80001401;
    assert(!selectRoute(g, read, route, trace) && trace.reason == 3);
    regs[0x808/4] = 0;
    regs[0xc04/4] = 0;
    regs[0x804/4] = 0;
    // Real lapis ID1=0x60000047, ID0=0x4c017e6b. Synthetic S2CR.
    auto lapis = g;
    lapis.groups = 107;
    lapis.banks = 71;
    lapis.pages = 128;
    lapis.id1 = 0x60000047;
    auto live = [](unsigned off) -> uint32_t {
        if (off == 0x800 + 4*105) return 0x80001401;
        if (off == 0xc00 + 4*105) return 61;
        if (off == 0x800) return 0x80000040;
        if (off == 0xc00) return 62;
        assert(off / 4096 != 189 && off / 4096 != 190);
        return 0;
    };
    assert(selectRoute(lapis, live, route, trace) && route.reuse && route.group == 105 && route.bank == 60);
    regs[0x1000/4 + 5] = 0x10000;
    assert(!selectRoute(g, [&](unsigned offset) {
        assert(offset / 4096 != 21 && offset / 4096 != 23); // Never probe CBs marked occupied in GR1.
        return read(offset);
    }, route, trace));
    assert(trace.reason == 6 && trace.configured == 1 && trace.used == 1 && trace.enabled == 1);
    regs[0x1000/4 + 5] = 0;
    // Round 3: the last candidate was disabled despite nonzero SCTLR.
    regs[21 * 1024] = 0x3b5ae300;
    assert(selectRoute(g, read, route, trace) && route.bank == 5);
    regs[21 * 1024 + 0x58/4] = 2;
    assert(!selectRoute(g, read, route, trace) && trace.faulted == 1);
    regs[21 * 1024 + 0x58/4] = 0;
    regs[21 * 1024] = 0x3b5ae301;
    assert(!selectRoute(g, read, route, trace));
}
