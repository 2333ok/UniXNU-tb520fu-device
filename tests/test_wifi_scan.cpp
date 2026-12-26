// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuWifi/WifiScan.h"
#include <cassert>
#include <initializer_list>
#include <cstring>
using namespace LapisWifi;
static Radio r{};
alignas(4096) static uint8_t data[residentBytes];
static uint32_t regs[0xa000 / 4];

static uint32_t readReg(void *, uint32_t addr)
{
    assert(addr >= kUnitCe0Src && addr < kUnitCe0Src + 0xa000 && !(addr & 3));
    return regs[(addr - kUnitCe0Src)/4];
}
static void writeReg(void *ctx, uint32_t addr, uint32_t value)
{
    (void)readReg(ctx, addr);
    regs[(addr - kUnitCe0Src)/4] = value;
}

static uint8_t payload[1800];
static WmiWriter w;
static unsigned tick = 1;

// Advance chip-owned pointers, including the CE2 status ring and buffer ring.
static void receive(unsigned ep, unsigned len)
{
    auto &p = r.ce.pipes[2];
    auto &b = p.rx[p.slot[p.dst.taken]];
    assert(b.busy && len + 8 <= b.bytes);
    htcHeader(b.va, ep, len, 0, 0);
    memcpy(b.va + 8, payload, len);
    wmiPut(p.status.va + p.status.ours*16, 0, (len+8) << 16);
    *p.status.theirs = ((p.status.ours+1) % p.status.entries)*4;
    *p.dst.theirs = ((p.dst.taken+1) % p.dst.entries)*2;
    assert(!r.poll(++tick, false));
}
static uint8_t *event(unsigned id, unsigned tag, unsigned words)
{
    wmiBegin(w, payload, sizeof payload, id);
    return wmiStruct(w, tag, words);
}
static void scanEvent(unsigned type, unsigned id)
{
    auto *e = event(0x3001, 0x24, 7);
    wmiPut(e, 0, type);
    wmiPut(e, 3, 1);
    wmiPut(e, 4, id);
    receive(1, wmiEnd(w));
}
static void sent(unsigned pipe, unsigned id)
{
    auto &p = r.ce.pipes[pipe];
    assert(p.src.taken != p.src.ours);
    auto &b = r.ce.tx[p.txSlot[p.src.taken]];
    assert(b.busy && wmiGet(b.va + 8, 0) == id);
    if (id == 1) {
        const auto *cfg = b.va + 8 + 4 + 32 + 4;
        assert(wmiGet(cfg, 43) == 32 && wmiGet(cfg, 67) == 512 && wmiGet(cfg, 68) == 16);
    }
    if (id == 0x3001) {
        assert(wmiGet(b.va+16, 14) & 1);
        assert(wmiGet(b.va+16, 16) == 5);
        assert(!wmiGet(b.va+16, 18));
    }
    *p.src.theirs = p.src.ours*4;
    assert(!r.poll(++tick, false));
}
static void beacon(unsigned suffix, bool malformed = false)
{
    auto *e = event(0x7001, 0x2c, 17);
    wmiPut(e, 1, 40);
    wmiPut(e, 4, 42);
    wmiPut(e, 16, 2412);
    auto *b = wmiTlv(w, 0x11, 42);
    b[0] = 0x80;
    b[16] = 2;
    b[21] = suffix;
    b[34] = 16;
    b[37] = malformed ? 33 : 4;
    memcpy(b+38, "test", 4);
    receive(1, wmiEnd(w));
}
int main()
{
    AccessPoint example{};
    char name[129];
    memcpy(example.name, "热点\x1b\0\xe4", 9);
    example.length = 9;
    formatSsid(example, name);
    assert(!strcmp(name, "热点\\x1b\\x00\\xe4"));
    memset(example.name, 0, 32);
    example.length = 32;
    formatSsid(example, name);
    assert(strlen(name) == 128);
    wmiBegin(w, payload, sizeof payload, 1);
    assert(!wmiTlv(w, 0, UINT32_MAX) && !wmiEnd(w));
    Arena pool{data, 0x1810000, residentBytes};
    assert(!r.begin(pool, {nullptr, readReg, writeReg}, tick));
    assert(r.ce.posted == 92 && r.ce.pointerCount == 7);
    assert(regs[0x1000/4 + 0xb0/4] == 0);
    assert(regs[0x3000/4 + 0xb0/4] == 2048 && regs[0x5000/4 + 0xb0/4] == 2048);
    wmiPut(payload, 0, (32 << 16) | 1);
    wmiPut(payload, 1, (9 << 16) | 256);
    receive(0, 8);
    sent(0, 0x3000002);
    wmiPut(payload, 0, 0x3000003);
    wmiPut(payload, 1, (2048 << 16) | (2 << 8));
    receive(0, 12);
    sent(0, 0x1000002);
    wmiPut(payload, 0, 0x1000003);
    wmiPut(payload, 1, (2048 << 16) | (1 << 8));
    receive(0, 12);
    sent(0, 5);
    assert(htcEndpointOf(r.htc, kSvcWmiControl) == 1);
    assert(ceIndexOf(r.htc.ep[1].ulPipe) == 3 && ceIndexOf(r.htc.ep[1].dlPipe) == 2);
    assert(ceIndexOf(8) < 0 && htcEndpointOf(r.htc, kSvcHttData) == 2);
    event(3, 0x22f, 5);
    auto *bits = wmiTlv(w, 0x10, 16);
    wmiPut(bits, 0, 1u << 25);
    receive(1, wmiEnd(w));
    assert(r.extReg);
    auto *svc = event(1, 0x20, 24);
    wmiPut(svc, 9, 2);
    receive(1, wmiEnd(w));
    tick += 300;
    assert(!r.poll(tick, false));
    sent(3, 1);
    auto *reg = event(0x3a003, 0x3aa, 78);
    wmiPut(reg, 12, 1);
    wmiPut(reg, 13, 2);
    auto *rules = wmiTlv(w, 0x12, 60);
    for (unsigned j = 0; j < 3; ++j) {
        auto *a = rules + j*20;
        wmiPut(a, 0, (0x3a9 << 16) | 16);
        wmiPut(a, 1, j == 0 ? 2402u | 2422u << 16 : j == 1 ? 5170u | 5250u << 16 : 5735u | 5835u << 16);
        wmiPut(a, 2, 20 | (16 << 16));
        wmiPut(a, 3, j == 2 ? 8 : 0);
    }
    RegDomain invalid{};
    wmiPut(reg, 12, UINT32_MAX);
    assert(!regParse(invalid, payload+4, wmiEnd(w)-4, true));
    wmiPut(reg, 12, 1);
    wmiPut(rules, 0, 0x3a9000f);
    assert(!regParse(invalid, payload+4, wmiEnd(w)-4, true));
    wmiPut(rules, 0, 0);
    assert(!regParse(invalid, payload+4, wmiEnd(w)-4, true));
    wmiPut(rules, 0, 0x2600010);
    assert(regParse(invalid, payload+4, wmiEnd(w)-4, true));
    assert(invalid.ruleCount == 3 && !invalid.rulesDropped);
    assert(!regParse(invalid, payload+4, wmiEnd(w)-5, true) || !invalid.ruleCount);
    assert(r.htt.ptr[0] == 8190 && !r.htt.ptr[1] && !r.htt.ptr[2]);
    assert(r.htt.ptr[8] == 126 && r.htt.ptr[10] == 126);
    const auto *refill = data + (r.htt.rings[0].bus - base);
    for (unsigned i = 0; i < 4095; ++i) {
        const auto bus = wmiGet(refill, 2*i);
        assert(bus >= base && bus-base <= pool.next-2048 && !(bus & 0xfff));
        assert(wmiGet(refill, 2*i+1) == ((i<<12) | 0x400));
    }
    assert(wmiGet(refill, 8190) == 0);
    HttRx limited{};
    Arena exhausted{data, 4096, 8192};
    assert(!limited.plan(exhausted));
    assert(!r.htt.setup(payload, 51));
    receive(1, wmiEnd(w));
    event(2, 0x23, 14);
    receive(1, wmiEnd(w));
    sent(4, 0);
    wmiPut(payload,0,0x30100);
    receive(2,4);
    for (unsigned id : {0x0205000bu,0x0100010bu,0x0100020bu,0x0007010bu,0x0101010bu,0x0101020bu})
        sent(4,id);
    tick += 110;
    assert(!r.poll(tick,false));
    sent(3, 0x401e);
    tick += 310;
    assert(!r.poll(tick, false));
    sent(3, 0x5001);
    tick += 60;
    assert(!r.poll(tick, false));
    sent(3, 0x3003);
    assert(r.channels.passive == 5 && r.channels.count == 5);
    tick += 60;
    assert(!r.poll(tick, false));
    sent(3, 0x3001);
    assert(r.phase == Scanning);
    scanEvent(1, 0xa000);
    scanEvent(8, 0xa000);
    for (unsigned i = 0; i < 150; ++i) beacon(i%2);
    beacon(3, true);
    assert(r.results.count == 2 && r.results.frames == 150 && r.results.bad == 1);
    assert(r.results.ap[0].signal == -55 && r.results.ap[0].privacy);
    assert(!memcmp(r.results.ap[0].name, "test", 4));
    scanEvent(2, 0xa001);
    assert(r.phase == Scanning);
    scanEvent(2, 0xa000);
    assert(r.phase == Complete && r.visited == 1 && !r.ce.dropped);
    assert(!r.poll(++tick, true));
    sent(3, 0x3003);
    tick += 60;
    assert(!r.poll(tick, false));
    sent(3, 0x3001);
    assert(r.results.count == 0 && r.scan.scanId == 0xa001);
    assert(r.poll(tick+30000, false) == -73);
    r.enter(Regulatory, tick);
    r.domain = {};
    assert(!r.poll(++tick, false) && r.phase == Regulatory);
    assert(r.poll(tick+10000, false) == -73);
    *r.ce.pipes[2].status.theirs = 3;
    assert(r.poll(++tick, false) == -72);
    ceStop(r.ce, r.io);
    assert(!regs[4]);
}
