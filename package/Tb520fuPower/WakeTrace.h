// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "TypecSleep.h"
#include "GlinkTrace.h"

namespace lapis_power {
// Observations only. No outputs feed the platform wake decision.
struct WakeCandidate {
    uint64_t sleep, restore, first, confirmed, full, warning;
    unsigned entry, count, raw, blocked, power;
    bool baseline, latched;

    static bool eligible(const GlinkTrace &g) {
        return g.sleepUsb.offline && !g.sleepUsb.stop && g.before.slots == 4;
    }
    void begin(unsigned id, uint64_t now, const GlinkTrace &g) {
        const bool held = latched;
        *this = {};
        entry = id;
        sleep = now;
        latched = held;  // never unlock on a new entry or VBUS pulses
        baseline = eligible(g);
    }
    void observe(const TypecSleep &s, unsigned priorStrict, unsigned priorClean,
                 const GlinkTrace &g, uint64_t fourFull) {
        if (!s.baseTick || (s.base & ~0x42u)) baseline = false;
        if (s.cc.absent == 3) latched = false;
        if ((s.raw & 0x80) && !warning) warning = s.last;
        // Never join two historical edges, including a CC-only edge
        // followed later by three VBUS samples on the same connection.
        if (s.inserts == priorStrict || s.cc.withVbus == priorClean) return;
        if (latched || !baseline || !eligible(g) || s.cc.guard || s.stop ||
            (s.raw != 0x29 && s.raw != 0x2b)) {
            ++blocked;
            return;
        }
        latched = true;
        if (!count++) {
            first = s.candidate;
            confirmed = s.last;
            raw = s.raw;
            if (fourFull && fourFull < s.clearAfterFull && s.clearAfterFull < first)
                full = fourFull;
        }
    }
};

// Only the root PM notifications write this ring. The keys thread may run
// between Will and Did or during wrap. Publish each slot with a sequence tag.
struct CapabilityTrace {
    enum Kind : unsigned { Will = 1, Did, Sleeping, Cancelled, PowerOn, PoweredOn };
    struct Event { uint64_t tick; unsigned entry, kind, from, to, seq; };
    static constexpr unsigned capacity = 24;
    Event events[capacity];
    unsigned total;

    unsigned end() const { return __atomic_load_n(&total, __ATOMIC_ACQUIRE); }
    void record(unsigned kind, unsigned from, unsigned to, unsigned entry, uint64_t tick) {
        const unsigned n = end();
        auto &e = events[n % capacity];
        __atomic_store_n(&e.seq, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&e.tick, tick, __ATOMIC_SEQ_CST);
        __atomic_store_n(&e.entry, entry, __ATOMIC_SEQ_CST);
        __atomic_store_n(&e.kind, kind, __ATOMIC_SEQ_CST);
        __atomic_store_n(&e.from, from, __ATOMIC_SEQ_CST);
        __atomic_store_n(&e.to, to, __ATOMIC_SEQ_CST);
        __atomic_store_n(&e.seq, n+1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&total, n+1, __ATOMIC_RELEASE);
    }
    void change(unsigned flags, unsigned from, unsigned to, unsigned entry, uint64_t tick) {
        // Registration sync (flags=0) is not a transition. Preserve distinct
        // notifications even if two transitions have identical masks.
        if ((flags != Will && flags != Did) || from == to) return;
        record(flags, from, to, entry, tick);
    }
    bool read(unsigned index, Event &v) const {
        const auto &e = events[index % capacity];
        const unsigned seq = __atomic_load_n(&e.seq, __ATOMIC_SEQ_CST);
        if (!seq || seq != index+1) return false;
        v.tick = __atomic_load_n(&e.tick, __ATOMIC_SEQ_CST);
        v.entry = __atomic_load_n(&e.entry, __ATOMIC_SEQ_CST);
        v.kind = __atomic_load_n(&e.kind, __ATOMIC_SEQ_CST);
        v.from = __atomic_load_n(&e.from, __ATOMIC_SEQ_CST);
        v.to = __atomic_load_n(&e.to, __ATOMIC_SEQ_CST);
        v.seq = seq;
        return seq == __atomic_load_n(&e.seq, __ATOMIC_SEQ_CST);
    }
};
} // namespace lapis_power
