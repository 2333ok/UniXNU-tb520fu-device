// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuWifi/WifiService.h"
#include <cassert>
using namespace LapisWifi;
using namespace LapisWifi::ipcrdetail;

static Service s{};
static unsigned phyCount;
static uint8_t data[residentBytes], board[boardBytes], regdb[regdbBytes], m3[m3Bytes];
static uint32_t readReg(void *, uint32_t off) { return off == kMhiChdbOff ? 0x400 : 0x900; }
static void writeReg(void *, uint32_t off, uint32_t) { assert(off < 0x10000); }

static int event(unsigned ring, unsigned type, unsigned ch, uint64_t ptr, unsigned code, unsigned len = 0)
{
    auto &c = s.ctx;
    const auto at = c.acked[ring] - c.eventBus[ring];
    element(c.eventVa[ring] + at, ptr, code << 24 | len, ch << 24 | type << 16);
    put64(mhiEventCtx(c, ring) + 28, c.eventBus[ring] + (at + 16) % c.eventBytes[ring]);
    return s.poll(100);
}

static void drain()
{
    auto &t = s.link.out;
    while (ipcrOutstanding(t)) {
        const auto &tx = s.link.tx[t.slot[t.rp]];
        if (get32(tx.va + 4) == QCOM_QRTR_DATA) {
            QmiMessage m{};
            assert(qmiParse(tx.va + 32, get32(tx.va + 20), m));
            assert(m.type == kQmiRequest && m.message == s.pending && m.transaction == s.transaction);
            if (s.step == Host) {
                auto demand = qmiTlvReader(m, 0x33);
                assert(demand.size == 1 && qmiTake(demand, 1) == 1 && s.phyDemand == 1);
            }
            if (s.step == Host) {
                auto mlo = qmiTlvReader(m, 0x26);
                auto peers = qmiTlvReader(m, 0x24);
                if (!s.scanning) assert(mlo.bad && peers.bad);
                else {
                    assert(peers.size == 2 && qmiTake(peers, 2) == 32);
                    assert(mlo.size == 18 && !qmiTake(mlo, 1));
                    assert(qmiTake(mlo, 1) == (phyCount == 1 ? 1 : 2));
                    assert(qmiTake(mlo, 2) == (phyCount == 1 ? 0 : 0x100));
                    assert(qmiTake(mlo, 2) == (phyCount == 1 ? 1 : 0x101));
                    assert(!qmiTake(mlo, 8) && !qmiTake(mlo, 4) && !mlo.bad);
                }
            }
            if (s.step == WlanIni) assert(m.message == 0x2f);
            if (s.step == WlanConfig) {
                auto pipes = qmiTlvReader(m, 0x11), routes = qmiTlvReader(m, 0x12);
                assert(m.message == 0x23 && pipes.size == 181 && routes.size == 169);
                assert(qmiTake(pipes, 1) == 9 && qmiTake(routes, 1) == 14);
            }
            if (s.step == WlanMode) {
                auto mode = qmiTlvReader(m, 1);
                assert(m.message == 0x22 && mode.size == 4 && qmiTake(mode, 4) == 0);
            }
            if (s.step == Respond) {
                auto mem = qmiTlvReader(m, 1);
                assert(mem.size == 35 && qmiTake(mem, 1) == 2);
                for (unsigned i = 0; i < 2; ++i) {
                    const auto addr = qmiTake(mem, 8);
                    const unsigned len = i ? 0x810000 : 0x6f0000;
                    assert(addr == s.regions[i].address && !(addr & (i ? 0xffffff : 0x7fffff)));
                    assert(addr >= s.m3Bus + m3Bytes && addr + len <= base + residentBytes);
                    if (i) assert(addr >= s.regions[0].address + 0x6f0000);
                    assert(qmiTake(mem, 4) == len && qmiTake(mem, 4) == (i ? 4 : 1));
                    assert(!qmiTake(mem, 1) && !mem.bad);
                }
            }
            if (s.step == Board || s.step == Regdb) {
                auto payload = qmiTlvReader(m, 0x13);
                auto last = qmiTlvReader(m, 0x14);
                auto kind = qmiTlvReader(m, 0x15);
                const auto left = (s.step == Board ? boardBytes : regdbBytes) - s.offset;
                assert(qmiTake(payload, 2) == (left > chunk ? chunk : left));
                assert(qmiTake(last, 1) == (left <= chunk));
                assert(qmiTake(kind, 1) == (s.step == Board ? 1 : 4));
            }
        }
        assert(!event(1, 0x22, 20, t.bus + t.rp * 16, 2));
    }
}

static void packet(unsigned type, unsigned ind = 0, bool stale = false)
{
    drain();
    auto &r = s.link.in;
    assert(ipcrOutstanding(r) == 63);
    auto *buf = s.link.rx[r.slot[r.rp]].va;
    auto *body = buf + 32;
    unsigned len = 20;
    if (type == 1) {
        QmiWriter w;
        qmiBegin(w, body, 256, ind ? kQmiIndication : kQmiResponse, s.transaction + stale, ind ? ind : s.pending);
        if (!ind) qmiU32(w, 2, 0);
        if (!ind && s.step == Phy) { qmiU8(w, 0x17, 1); if (phyCount) qmiU8(w, 0x10, phyCount); }
        if (!ind && s.step == Cap) {
            qmiU32(w, 0x10, 2);
            qmiU32(w, 0x11, 0xff);
            qmiU32(w, 0x13, 0x1103006c);
        }
        if (ind == 0x35) {
            qmiTlvBegin(w, 1);
            // Round 2 WCN7850 request, host DDR and calibration memory.
            qmiLe(w, 2, 1);
            qmiLe(w, 0x6f0000, 4);
            qmiLe(w, 1, 4);
            qmiLe(w, 0, 1);
            qmiLe(w, 0x810000, 4);
            qmiLe(w, 4, 4);
            qmiLe(w, 0, 1);
            qmiTlvEnd(w);
        }
        len = qmiEnd(w);
        assert(len);
    } else {
        const unsigned words[] = {type, 0x45, 0x101, 7, 8};
        for (unsigned i = 0; i < 5; ++i) put32(body + 4*i, words[i]);
    }
    const unsigned h[] = {1, type, 7, type == 1 ? 8u : QCOM_QRTR_PORT_CTRL, unsigned(stale), len, 1,
                          type == 1 ? clientPort : QCOM_QRTR_PORT_CTRL};
    for (unsigned i = 0; i < 8; ++i) put32(buf + 4*i, h[i]);
    assert(!event(1, 0x22, 21, r.bus + r.rp * 16, 2, len + 32));
}

int main(int argc, char **)
{
    s.scanning = argc > 1;
    phyCount = argc <= 2 ? 1 : argc == 3 ? 2 : 0;
    Arena small{data, 4096, 16384};
    uint64_t bus = 17;
    assert(!arenaAlloc(small, 12288, &bus) && small.next == 4096 && bus == 17);
    assert(arenaAlloc(small, 8192, &bus) == data + 8192 && bus == base + 8192 && small.next == 16384);
    Tb520fuWifiMhiPlan plan{};
    assert(tb520fu_wifi_mhi_plan_make(base + contexts, &plan));
    assert(tb520fu_wifi_mhi_contexts(data + contexts, vectors - contexts, base + contexts, 1, &plan));
    s.subsystem = 0x110717cb;
    s.board = board;
    s.m3 = m3;
    s.regdb = regdb;
    assert(s.plan(data, residentBytes, plan));
    uint8_t raw[64] = {};
    QmiWriter w;
    qmiBegin(w, raw, sizeof raw, kQmiIndication, 0, 0x35);
    qmiTlvBegin(w, 1);
    qmiLe(w, 1, 1);
    qmiLe(w, residentBytes, 4); // More than the unused part of the arena.
    qmiLe(w, 1, 4);
    qmiLe(w, 0, 1);
    qmiTlvEnd(w);
    QmiMessage bad{};
    assert(qmiParse(raw, qmiEnd(w), bad));
    const unsigned used = s.pool.next;
    assert(!s.memory(bad) && s.pool.next == used && !s.count);
    // Reject alternate subsystem, chip, board or firmware before downloading.
    for (unsigned mismatch = 0; mismatch < 4; ++mismatch) {
        Service guard{};
        guard.step = Cap;
        guard.pending = 0x24;
        guard.port = 1;
        guard.node = 7;
        guard.subsystem = mismatch == 0 ? 0x123417cb : 0x110717cb;
        qmiBegin(w, raw, sizeof raw, kQmiResponse, 0, 0x24);
        qmiU32(w, 2, 0);
        qmiU32(w, 0x10, mismatch == 1 ? 3 : 2);
        qmiU32(w, 0x11, mismatch == 2 ? 82 : 255);
        qmiU32(w, 0x13, mismatch == 3 ? 0 : 0x1103006c);
        Service::receive(&guard, nullptr, clientPort, 7, 1, raw, qmiEnd(w));
        assert(guard.failure == -53 && guard.step == Cap && guard.requests == 0);
    }
    assert(!s.start({nullptr, readReg, writeReg}, 0));
    assert(s.poll(2001) == -47);
    for (unsigned ch = 20; ch <= 21; ++ch) {
        assert(s.link.cmdChannel == ch && s.link.cmdPending);
        assert(!event(0, 0x21, ch, s.link.cmdPending, 1));
    }
    assert(s.step == Discover);
    packet(2);
    packet(4);
    assert(s.step == Phy && s.pending == 0x57);
    packet(1, 0, true);
    assert(s.ignored == 1 && s.router.resumes_sent == 1 && !s.replies);
    while (s.step != (s.scanning ? Online : Ready)) {
        assert(s.pending && s.requests <= (s.scanning ? 28u : 25u));
        if (s.step == Host) packet(1, 0x35);
        if (s.step == Respond) packet(1, 0x37);
        if (s.step == M3) packet(1, 0x38);
        packet(1);
    }
    assert(s.replies == (s.scanning ? 28u : 25u) && s.indications == 3 && s.regions[0].address == 0x98800000 && s.regions[1].address == 0x99000000);
    for (unsigned i = 0; i < 300; ++i) {
        packet(1, 0x38);
        assert(!event(0, 0x20, 0, 0, 2));
    }
    assert(s.poll(100000) == 0 && !s.link.dropped && s.ctx.acks == s.events);
    put64(mhiEventCtx(s.ctx, 1) + 28, s.ctx.eventBus[1] + 1);
    assert(s.poll(100001) == -44);
}
