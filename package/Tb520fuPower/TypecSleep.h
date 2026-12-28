// SPDX-License-Identifier: BSD-2-Clause-Patent
// Observation only. All timestamps are CNTVCT values, not PD wire times.
#pragma once
#include <stdint.h>

namespace lapis_power {
// Count spans between consecutive positive samples only. Never extend a
// run to the next low sample, a failed transaction, or the wake boundary.
struct TypecSignal {
    uint64_t first, firstLast, firstOff, last, since, total, longest;
    unsigned hits, runs, rises, falls;
    bool high;

    void sample(bool on, bool baseline, uint64_t now) {
        if (on) {
            if (!high) {
                if (!baseline) ++rises;
                if (!runs++) first = now;
                since = now;
            } else {
                total += now - last;
            }
            if (runs == 1) firstLast = now;
            if (now - since > longest) longest = now - since;
            ++hits;
            last = now;
        } else if (high) {
            if (!falls++) firstOff = now;
        }
        high = on;
    }
};

struct TypecHistory {
    // Role/direction can toggle indefinitely while unplugged. Keep aggregate
    // evidence even when the raw transition ring has wrapped.
    static constexpr unsigned capacity = 12;
    struct Edge { uint64_t tick; unsigned from, to; };
    Edge edges[capacity];
    unsigned changes;
    uint64_t maxGap;
    TypecSignal exact89, cc, vbus, bit7;

    void record(unsigned value, unsigned previous, bool baseline, uint64_t now, uint64_t prior) {
        if (!baseline) {
            if (now - prior > maxGap) maxGap = now - prior;
            if (value != previous)
                edges[changes++ % capacity] = {now, previous, value};
        }
        exact89.sample(value == 0x89, baseline, now);
        cc.sample(value & 1, baseline, now);
        vbus.sample(value & 0x20, baseline, now);
        bit7.sample(value & 0x80, baseline, now);
    }
};

// Independent evidence, never a charger classification. A PC or an accessory
// supplying power can look identical to a charger in MISC_STATUS.
struct TypecStableCc {
    uint64_t candidate, first, stable, late;
    unsigned absent, streak, orientation, firstRaw, events, guarded, withVbus, rejected;
    bool armed, guard, continuousVbus, afterFull;

    void interrupt() {
        absent = streak = 0;
    }

    void sample(unsigned raw, uint64_t now, uint64_t full, uint64_t clearAfterFull) {
        if (!(raw & ~0x42u)) {
            streak = 0;
            if (absent < 3 && ++absent == 3) {
                armed = true;
                guard = false;
                orientation = 0;
            }
            return;
        }
        absent = 0;
        if (!armed) return;
        // B-098: bit7 can lead CC by one sample. Latch even a transient
        // warning through confirmation. It cannot qualify as clean VBUS.
        if (raw & 0x80) guard = true;
        if (!(raw & ~0xc2u)) {
            streak = 0;
            return;
        }
        // Only debounced sink CC, ignoring orientation, VBUS and bit7.
        // Block source/OTG, errors, unknown bits and direction swaps until
        // another clean detach. Do not re-arm on a live role change.
        if ((raw & ~0xa2u) != 0x09 || (orientation && orientation != (raw & 3))) {
            ++rejected;
            armed = false;
            streak = 0;
            return;
        }
        if (!streak) {
            candidate = now;
            orientation = raw & 3; // attached bit distinguishes both values from unset
            continuousVbus = true;
            afterFull = full && clearAfterFull && full < clearAfterFull && clearAfterFull < now;
        }
        continuousVbus &= (raw & 0x20) != 0;
        afterFull &= full != 0;
        if (++streak != 3) return;
        armed = false;
        if (!events++) {
            first = candidate;
            stable = now;
            firstRaw = raw;
        }
        if (guard) ++guarded;
        else if (continuousVbus) ++withVbus;
        if (afterFull && !late) late = now;
    }
};

struct TypecSleep {
    // Freeze the first refusal and its neighbours before VBUS chatter
    // overwrites the edge ring. Never feed this back into qualification.
    struct Refusal {
        uint64_t prior, tick, next[3];
        unsigned previous, raw, following[3], count, streak, orientation;
        bool guarded;
    } refusal;
    TypecStableCc cc;
    TypecHistory history;
    uint64_t baseTick, last, full, clearAfterFull, first, stable, late, detached, candidate, maxCost;
    uint64_t lateFirst;
    unsigned stableRaw, lateRaw;
    unsigned entry, divider, samples, base, raw, status, streak, absent, inserts, skipped;
    bool armed, connected;
    const char *stop;

    void begin(unsigned id) {
        *this = {};
        entry = id;
    }
    // PON has priority even on a failed read or the first half of a press.
    bool due(bool ponIdle) {
        if (stop) return false;
        if (!ponIdle) {
            ++skipped;
            cc.interrupt();
            divider = streak = absent = 0;
            return false;
        }
        if (++divider < 10) return false;
        divider = 0;
        return true;
    }
    void observe(unsigned value, uint64_t now, uint64_t fourFull) {
        if (stop) return;
        const unsigned previous = raw;
        const auto prior = last;
        history.record(value, previous, !samples, now, last);
        raw = value;
        last = now;
        if (!samples++) {
            base = raw;
            baseTick = now;
        }
        if (fourFull && !full) {
            full = fourFull;
            absent = 0; // require a fresh stable disconnected interval
        }
        const auto streakBefore = cc.streak;
        const auto rejectedBefore = cc.rejected;
        cc.sample(raw, now, fourFull, clearAfterFull);
        auto &r = refusal;
        if (!rejectedBefore && cc.rejected) {
            r.prior = prior;
            r.previous = previous;
            r.tick = now;
            r.raw = raw;
            r.streak = streakBefore;
            r.orientation = cc.orientation;
            r.guarded = cc.guard;
        } else if (rejectedBefore && r.count < 3) {
            r.next[r.count] = now;
            r.following[r.count++] = raw;
        }
        // B-093: while unplugged both direction and role can toggle.
        if ((raw & ~0x42u) == 0) {
            streak = 0;
            if (absent < 3) ++absent;
            if (absent == 3) {
                if (connected && !detached) detached = now;
                connected = false;
                armed = true;
                if (fourFull && now > fourFull && !clearAfterFull) clearAfterFull = now;
            }
            return;
        }
        absent = 0;
        if (raw != 0x29 && raw != 0x2b) {
            streak = 0;
            // Do not mistake an OTG role swap or port fault for insertion.
            if (raw & 0xd4) armed = false;
            return;
        }
        if (!armed || connected) return;
        if (!streak || previous != raw) {
            candidate = now;
            streak = 1;
            return;
        }
        if (++streak != 3) return;
        armed = false;
        connected = true;
        ++inserts;
        if (!stable) {
            first = candidate;
            stable = now;
            stableRaw = raw;
        }
        if (fourFull && clearAfterFull && clearAfterFull < candidate && !late) {
            lateFirst = candidate;
            late = now;
            lateRaw = raw;
        }
    }
};
} // namespace lapis_power
