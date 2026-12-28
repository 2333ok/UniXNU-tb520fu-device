// SPDX-License-Identifier: BSD-2-Clause-Patent
// Observation only. All timestamps are CNTVCT values, not PD wire times.
#pragma once
#include <stdint.h>

namespace lapis_power {
struct TypecSleep {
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
