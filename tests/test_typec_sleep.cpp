// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run the actual parked-CPU callbacks against synthetic PON/Type-C channels.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../package/LapisStandby.h"
#include "../package/Tb520fuPower/PowerTrace.h"
#include "../package/Tb520fuPower/WakeTrace.h"

static unsigned core[0x3000/4], cfg[0x4000/4], obs[0x8000/4];
static auto *const pon = obs + 533*8;
static auto *const port = obs + 639*8;
static unsigned commands, ponReads, glinkPolls, statusReads;
static uint64_t clockTick, fullTick, cost;
static unsigned rd(volatile unsigned *p) {
    if (p == port+2) ++statusReads;
    if (p == port+6) assert(port[2] == 1);
    return *p;
}
static void wr(volatile unsigned *p, unsigned v) {
    if (p == pon) {
        assert(v == 0x08000100);
        ++ponReads;
    } else {
        assert(p == port && v == 0x080000b0);
        ++commands;
        clockTick += cost;
    }
}
#define TB520FU_SPMI_READ32(p) rd(p)
#define TB520FU_SPMI_WRITE32(p,v) wr(p,v)
#define TB520FU_SPMI_BARRIER() ((void)0)
#include "../package/Tb520fuPower/TypecProbe.h"
namespace lapis_power {
Trace trace{};
GlinkTrace transport{};
#if !defined(__aarch64__) && !defined(__arm64__)
inline uint64_t ticks() { return clockTick; }
#else
// Substitute the deterministic test clock on ARM hosts too.
inline uint64_t mockTicks() { return clockTick; }
#define ticks mockTicks
#endif
}
static struct { unsigned entries; } armcpu_sleep_stats;
extern "C" void lapis_glink_boundary(bool restore) {
    if (restore) ++armcpu_sleep_stats.entries;
    else fullTick = 0;
}
extern "C" uint64_t lapis_glink_sleep_tick() {
    ++glinkPolls;
    return fullTick;
}
#define TB520FU_STANDBY_HOST_TEST
#include "../package/LapisStandby.inc"

static void poll(unsigned raw, unsigned n = 10) {
    port[6] = raw;
    for (unsigned i=0; i<n; ++i) {
        clockTick += 384000;
        assert(!powerPressed(27)); // even a stable insert must not wake
    }
}
static void start(unsigned raw = 0) {
    port[6] = raw;
    prepareSleep();
    assert(!byPower);
    if (sleepTypecEnabled) assert(sleepTypec.entry == armcpu_sleep_stats.entries+1);
}
int main() {
    core[0] = SK_VERSION_V7_MIN;
    core[1] = 896;
    core[SK_APID_MAP/4+511] = 0x01072b00;
    core[SK_APID_MAP/4+639] = 0x72b00;
    cfg[511] = 3;
    pon[2] = port[2] = 1;
    powerApid = 533;
    observerBus = {core,obs,cfg,0};
    sleepMap = lapis_power::inspectTypecMap(observerBus);
    clockTick = 100;
    cost = 70;
    start();
    poll(0x29,100);
    assert(!commands && ponReads == 100 && glinkPolls == 100);
    restoreKeys();
    sleepTypecEnabled = true;
    auto &s = sleepTypec;
    start(0x42);
    assert(s.samples == 1 && s.base == 0x42 && s.maxCost == cost);
    assert(!powerPressed(32) && ponReads == 100);
    poll(2,9);
    assert(commands == 1);
    poll(2,1);
    assert(commands == 2);
    // Replay a long disconnected interval with role toggles and no FIFO progress.
    for (unsigned i=0;i<3000;++i) poll(i & 1 ? 0x42 : 2);
    assert(!s.inserts && !s.stop && s.samples == 3002);
    fullTick = clockTick;
    for (unsigned i=0;i<1500;++i) poll(i & 1 ? 0x40 : 0);
    assert(s.clearAfterFull > fullTick && !s.inserts);
    poll(0x29,20);
    poll(0x2b,20); // direction change must restart confirmation
    assert(!s.inserts);
    poll(0x2b);
    assert(s.full == fullTick && s.first > s.clearAfterFull && s.stable == s.late);
    assert(s.stable == clockTick && s.inserts == 1 && !byPower);
    assert(s.stableRaw == 0x2b && s.lateRaw == 0x2b && s.lateFirst == s.first);
    const auto edge = s.late;
    poll(0x2b,100);
    poll(0x00); poll(0x40); poll(0x00);
    assert(s.detached == clockTick && s.detached > edge);
    poll(0x29,30);
    assert(s.inserts == 2 && s.late == edge);

    // The first half of a power press, and a failed PON read, suppress sampling.
    poll(0,9);
    const auto before = commands;
    pon[2] = 5;
    poll(0,1);
    pon[2] = 1;
    poll(0,9);
    pon[6] = SK_PON_KPDPWR;
    poll(0,1);
    assert(powerPressed(27) && byPower && s.skipped == 2);
    restoreKeys();
    assert(resumed && commands == before && s.last <= lapis_power::trace.wake);
    pon[6] = 0;
    start(0x29);
    fullTick = clockTick;
    poll(0x29,500);
    assert(!s.late && !s.stable && !s.clearAfterFull && !s.inserts);
    restoreKeys();

    start();
    poll(0x40,20);
    fullTick = clockTick;
    poll(0x29,30); // simultaneous observation does not prove a late insert
    assert(s.inserts == 1 && s.stable && !s.late && !s.clearAfterFull);
    restoreKeys();

    // Preserve both edges when the first insertion predates saturation.
    start();
    poll(0x02,20); poll(0x29,30);
    fullTick = clockTick + 384000; // following PPI, after the first edge
    poll(0x29,30);
    assert(!s.late && !s.clearAfterFull);
    poll(0x42,30); poll(0x2b,30);
    assert(s.inserts == 2 && s.stable < s.full && s.stableRaw == 0x29);
    assert(s.clearAfterFull > s.full && s.lateFirst > s.clearAfterFull);
    assert(s.late > s.lateFirst && s.lateRaw == 0x2b);
    restoreKeys();

    // All 254 non-sink bytes, including OTG and fault bits.
    for (unsigned i=0;i<256;++i) {
        if (i == 0x29 || i == 0x2b) continue;
        start();
        poll(0,20);
        poll(i,30);
        assert(!s.inserts);
        restoreKeys();
    }
    start();
    poll(0,20);
    poll(0x69,30); poll(0x29,30);
    assert(!s.stable);
    poll(0,30); poll(0x29,30);
    assert(s.inserts == 1 && !s.late); // GLINK unavailable
    restoreKeys();

    // Reproduce the B-095 end byte without inventing a valid sink edge.
    // A baseline is a sample, never a synthetic rising edge.
    start(0x02);
    const auto &h = s.history;
    assert(!h.changes && !h.exact89.hits);
    fullTick = clockTick;
    poll(0x42,30);
    const auto priorCommands = commands;
    poll(0x89);
    const auto first89 = clockTick;
    poll(0x89,20);
    const auto last89 = clockTick;
    assert(h.exact89.first == first89 && h.exact89.firstLast == last89);
    assert(h.exact89.total == last89-first89 && h.exact89.high && !h.exact89.firstOff);
    assert(h.cc.first == first89 && h.bit7.first == first89 && !h.vbus.hits);
    assert(commands == priorCommands+3 && !s.inserts && !s.late);
    // Bit 1 changes the byte without changing any tracked bit.
    poll(0x8b);
    assert(h.exact89.firstOff == clockTick && !h.exact89.high);
    assert(h.cc.high && h.bit7.high && h.cc.runs == 1 && h.bit7.runs == 1);
    poll(0xa9);
    assert(h.vbus.first == clockTick && h.vbus.rises == 1 && h.bit7.high);
    poll(0x29);
    assert(!h.bit7.high && h.bit7.falls == 1 && h.cc.high && h.vbus.high);
    poll(0x89);
    const auto second = clockTick;
    assert(h.vbus.falls == 1 && h.exact89.runs == 2 && !h.vbus.high);
    poll(0x89);
    assert(h.exact89.total == last89-first89 + clockTick-second);
    assert(h.exact89.longest == last89-first89 && h.exact89.firstLast == last89);
    const auto observed = h.exact89.total;
    poll(0x00,9);
    pon[2] = 5;
    poll(0,1);
    pon[2] = 1;
    poll(0x00);
    assert(h.exact89.total == observed && h.exact89.falls == 2);
    assert(h.maxGap == 20*384000+cost && !h.cc.high);
    assert(h.changes == 7);
    const auto previousChanges = h.changes;
    for (unsigned i=0; i<100; ++i) poll(i & 1 ? 0x02 : 0x42);
    assert(h.changes == previousChanges+100 && h.exact89.first == first89 && h.exact89.hits == 5);
    assert(h.cc.rises == 1 && h.cc.falls == 1 && !s.inserts && !s.late);
    for (unsigned i=h.changes-h.capacity; i<h.changes; ++i) {
        const auto &e = h.edges[i%h.capacity];
        assert(e.tick == clockTick - (h.changes-1-i)*(10*384000+cost));
        assert(e.to == ((i-previousChanges) & 1 ? 0x02u : 0x42u) && e.from == (e.to ^ 0x40));
    }
    restoreKeys();
    start(0x89);
    assert(!h.changes && !h.maxGap && !h.exact89.rises && h.exact89.runs == 1);
    assert(h.exact89.first == s.baseTick && !h.exact89.total);
    poll(0x89);
    const auto openSpan = h.exact89.total;
    clockTick += 19200000;
    restoreKeys();
    assert(h.exact89.high && !h.exact89.firstOff && h.exact89.total == openSpan);
    assert(!s.inserts && !byPower);
    start();
    assert(!h.exact89.hits && !h.exact89.first && !h.exact89.high && !h.changes);
    poll(0x89);
    poll(0);
    assert(h.exact89.hits == 1 && h.exact89.firstOff && !h.exact89.total);
    restoreKeys();

    // B-098 shaped sequences, not a capture of every sample. VBUS pulses
    // must not count as additional connections or undo a warning.
    const auto &cc = s.cc;
    for (unsigned side = 0; side < 2; ++side) {
        start(0x40);
        fullTick = clockTick;
        poll(0x42,30);
        if (side) poll(0x80);
        const unsigned sink = side ? 0xab : 0x29;
        poll(sink);
        const auto first = clockTick;
        poll(sink,20);
        assert(cc.first == first && cc.stable == clockTick && cc.late == clockTick);
        assert(cc.firstRaw == sink && cc.guarded == side && cc.withVbus == 1-side);
        for (unsigned i=0; i<100; ++i) {
            poll(sink ^ 0x20,40);
            poll(sink);
        }
        assert(cc.events == 1 && !cc.rejected && s.inserts == 1-side && !byPower);
        restoreKeys();
    }

    // Exhaust the byte space after a clean detach. CC without VBUS may
    // describe an accessory. Only two bytes support clean VBUS evidence.
    for (unsigned raw=0; raw<256; ++raw) {
        start();
        poll(0,20);
        poll(raw,30);
        const bool sink = raw == 9 || raw == 11 || raw == 0x29 || raw == 0x2b ||
                          raw == 0x89 || raw == 0x8b || raw == 0xa9 || raw == 0xab;
        assert(cc.events == unsigned(sink) && !cc.late);
        assert(cc.guarded == unsigned(sink && raw >= 128));
        assert(cc.withVbus == unsigned(raw == 0x29 || raw == 0x2b));
        restoreKeys();
    }
    // Source/OTG, undebounced, unknown, VBUS error or VBUS alone followed
    // by a role change must not synthesize a fresh sink until detached.
    const unsigned unsafe[] = {0x49,0x4b,0x69,0x6b,1,0x21,0x0d,0x39,0x20};
    for (auto raw : unsafe) {
        start();
        poll(0,20); poll(raw); poll(0x29,40);
        assert(!cc.events && cc.rejected == 1);
        poll(2,30); poll(0x29,30);
        assert(cc.events == 1 && cc.withVbus == 1);
        restoreKeys();
    }
    start(0x2b);
    poll(0x2b,50);
    assert(!cc.events);
    poll(0,30); poll(9,20); poll(0); poll(0x2b,30);
    assert(!cc.events && cc.rejected == 1);
    poll(0,30); poll(0x80); poll(0x29,30);
    assert(cc.events == 1 && cc.guarded == 1 && !cc.withVbus);
    poll(0,30); poll(0x29); poll(9); poll(0x29);
    assert(cc.events == 2 && cc.guarded == 1 && !cc.withVbus);
    restoreKeys();

    start();
    poll(0,20); poll(0x29,20);
    pon[2] = 5; poll(0,1); pon[2] = 1;
    fullTick = clockTick;
    poll(0x29,20);
    assert(!cc.events);
    poll(0x29);
    assert(cc.events == 1 && !cc.late);
    poll(0,30); poll(0x89,30);
    assert(cc.events == 2 && cc.guarded == 1 && cc.late == clockTick);
    restoreKeys();

    // The optional observer consumes no new samples and cannot wake the AP.
    assert(!wakeCandidate.entry);
    wakeTraceEnabled = true;
    auto &g = lapis_power::transport;
    auto &w = wakeCandidate;
    g.before.slots = 4;
    g.before.complete = g.before.online = true;
    g.before.advertised = 15;
    g.before.tick = clockTick;
    g.sleepUsb.begin(g.before, clockTick);
    const unsigned sides[] = {0x29,0x2b};
    for (auto raw : sides) {
        start(2);
        fullTick = clockTick;
        const unsigned prior = commands;
        poll(0x42,30); poll(raw,20);
        assert(w.baseline && !w.count && !w.latched);
        poll(raw);
        assert(commands == prior+6 && w.count == 1 && w.raw == raw);
        assert(w.first == s.first && w.confirmed == clockTick && w.full == fullTick);
        assert(!w.warning && !byPower && !w.restore);
        poll(raw ^ 0x20,50); poll(raw,30);
        assert(w.count == 1 && w.latched);
        restoreKeys();
        assert(w.entry == armcpu_sleep_stats.entries && w.restore == clockTick && !w.power);
        start(raw);
        assert(previousCandidate.count == 1 && previousCandidate.entry+1 == w.entry);
        poll(raw,50);
        assert(!w.baseline && !w.count && w.latched);
        restoreKeys();
    }
    start(); poll(0,20);
    poll(0x80); poll(0xab,30); poll(0x8b,20); poll(0x2b,40);
    assert(w.warning && cc.guarded == 1 && !w.count);
    poll(0,30); poll(0x8a); poll(0xcb,30);
    assert(!w.count && cc.rejected == 1);
    poll(0,30); poll(0x09,30); poll(0x29,40);
    assert(s.inserts == 1 && !w.count); // historical CC and later VBUS
    poll(0,30); poll(0x29,30);
    assert(w.count == 1 && !w.full && w.confirmed == clockTick);
    poll(0,20); poll(0x29,30);
    assert(w.count == 1 && w.latched);
    poll(0,30); poll(0x2b,30);
    assert(w.count == 2 && w.raw == 0x29);
    restoreKeys();

    // B-103: exhaust a single unknown pre-attach sample. Reproducing
    // the aggregate counters does not identify the actual missing byte.
    for (auto side : sides) {
        for (unsigned prefix = 0; prefix < 256; ++prefix) {
            start(2);
            assert(!s.refusal.count && !s.refusal.tick);
            fullTick = clockTick;
            poll(0x42,30);
            const auto before = s.last;
            poll(prefix);
            const auto refused = s.last;
            poll(side,30);
            const bool match = s.inserts && cc.rejected && !cc.events && !w.count &&
                !w.warning && s.history.cc.first == s.first && s.history.vbus.first == s.first;
            assert(match == (prefix == 8 || prefix == 10));
            if (match) {
                for (unsigned i=0; i<40; ++i) poll(side ^ ((i&1)*0x20));
                poll(0,30); poll(0x8a);
                const auto &r = s.refusal;
                assert(cc.rejected == 2 && r.tick == refused && r.raw == prefix);
                assert(r.prior == before && r.previous == 0x42 && !r.guarded && !r.streak);
                assert(r.count == 3 && r.next[0] == s.first && r.next[2] == s.stable);
                for (auto v : r.following) assert(v == side);
            }
            restoreKeys();
        }
    }
    start(); poll(0,30); poll(0x8a); poll(0xcb);
    assert(s.refusal.guarded && s.refusal.count == 1 && !w.count);
    restoreKeys();

    // Stale offline marker, transport invalidation and incomplete baseline.
    g.before.tick = clockTick;
    g.sleepUsb.begin(g.before, clockTick - 20ull*19200000 - 1);
    start(); poll(0,20); poll(0x29,30);
    assert(!w.baseline && !w.count && w.blocked == 1);
    restoreKeys();
    g.sleepUsb.begin(g.before, g.before.tick);
    start(); poll(0,20); poll(0x29,20);
    g.sleepUsb.stop = lapis_power::SleepUsb::Channel;
    poll(0x29);
    assert(w.baseline && !w.count && w.blocked == 1);
    restoreKeys();
    g.sleepUsb.begin(g.before, g.before.tick);
    g.before.slots = 3;
    start(); poll(0,20); poll(0x29,30);
    assert(!w.baseline && !w.count);
    restoreKeys();
    g.before.slots = 4;
    start(); poll(0,20); poll(0x29,29);
    pon[6] = SK_PON_KPDPWR;
    poll(0x29,1);
    assert(powerPressed(27) && !w.count);
    restoreKeys();
    assert(w.power);
    pon[6] = 0;

    // All constant triples after a clean disconnect, without a full FIFO.
    for (unsigned raw = 0; raw < 256; ++raw) {
        start(); poll(0,20); poll(raw,30);
        assert(w.count == unsigned(raw == 0x29 || raw == 0x2b));
        assert(!byPower);
        restoreKeys();
    }

    const unsigned faults[] = {0,5,9,1};
    for (auto status : faults) {
        typecFault = nullptr; // simulate a new boot
        start(0x89);
        const auto prior = statusReads;
        port[2] = status;
        cost = status == 1 ? 19200 : 70;
        poll(0x29,100);
        assert(!w.count && !cc.events && s.stop && !s.inserts && s.samples == 1);
        assert(!h.changes && h.exact89.high && !h.exact89.total && !h.exact89.firstOff);
        assert(h.exact89.hits == 1 && !h.vbus.hits);
        assert(!strcmp(s.stop,!status ? "timeout" : status == 5 ? "denied" :
                       status == 1 ? "slow" : "error"));
        assert(statusReads - prior == (status ? 1 : 256));
        const auto count = commands;
        restoreKeys();
        port[2] = 1;
        cost = 70;
        start(); poll(0x2b,50);
        assert(s.stop && !s.samples && !h.exact89.hits && !h.changes && commands == count);
        restoreKeys();
    }
    typecFault = nullptr;
    cfg[639] = 3;
    const auto count = commands;
    start();
    assert(!strcmp(s.stop,"mapping") && commands == count);
    puts("PASS Type-C sleep: parked callbacks, late insert, fault latch, PON only");
}
