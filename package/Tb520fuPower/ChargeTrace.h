// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PowerTrace.h"
#include "Battmgr.h"
#include "QcomUcsi.h"

namespace lapis_power {
// The transport calls this before enqueue, including when the ring is full.
inline void receive(Trace &t, uint32_t owner, const uint8_t *data, uint32_t length, uint64_t tick) {
    if (length < 12) return;
    t.hit(PmicRx, tick);
    const uint32_t op = le32(data + 8);
    if (owner == BmOwner && op == BmNotification && length >= 16) {
        t.hit(BatteryNotify, tick);
        // TB710FU Tb710fuBattmgr.c: the low byte identifies the property family.
        if ((le32(data + 12) & 0xffu) == BmUsbGet) t.hit(UsbNotify, tick);
    }
    if (owner == QCOM_UCSI_OWNER && op == kUcsiOpNotify) t.hit(UcsiNotify, tick);
}

// Work loop only. A first status after channel open is not a cable transition.
struct Connector {
    uint32_t entry, cci, status, rdo;
    uint64_t tick;
    void observe(Trace &t, const QcomUcsi &u, bool read, uint32_t reads,
                 bool valid, int connected, uint64_t now) {
        if (read && !(u.cci & kUcsiCciBusy) && ((u.cci >> 1) & 127u) == 1)
            t.hit(ConnectorCci, now);
        if (u.status_reads == reads) return;
        t.hit(Status, now);
        if (valid && connected != u.connected) t.hit(u.connected ? Attach : Detach, now);
        if (t.entry && entry != t.entry) *this = {t.entry, u.cci, u.status, u.rdo, now};
    }
};

struct Reading {
    uint64_t tick, started;
    uint32_t entry, cycle, valid, temperature, limit, maximum, voltage, current;
    uint32_t usbVoltage, usbCurrent, usbLimit, status, rdo, external;

    bool changed(const Reading &r, unsigned field, uint32_t a, uint32_t b) const {
        return (valid & r.valid & (1u << field)) && a != b;
    }
};

struct History {
    Reading last, before, after;
    uint32_t changes, startEntry;
    uint64_t started;

    void begin(Trace &t, uint64_t now) {
        startEntry = t.entry;
        started = now;
        t.hit(StartGet, now);
    }
    // Keep partial cycles in normal reporting but out of the diagnostic pair.
    bool complete(Trace &t, uint64_t now) const {
        const bool fresh = started && startEntry == t.entry;
        t.hit(fresh ? Sample : CrossSleep, now);
        return fresh;
    }
    bool record(const Battmgr &b, const QcomUcsi &u, uint32_t entry, uint64_t now) {
        auto get = [&](unsigned i) { return b.valid & (1u << i) ? b.value[i] : 0u; };
        const Reading r = {now, started, entry, b.cycles, b.valid, get(BmTemperature), get(BmCtrlLimit),
            get(BmCtrlMax), get(BmVoltage), get(BmCurrent), get(BmUsbVoltage), get(BmUsbCurrent),
            get(BmUsbLimit), u.status_valid ? u.status : 0, u.status_valid ? u.rdo : 0, get(BmUsbOnline)};
        if (entry && entry != after.entry) {
            before = last.tick && last.entry + 1 == entry ? last : Reading{};
            after = r;
        }
        const bool changed = last.tick && (last.external != r.external ||
            last.changed(r, BmTemperature, last.temperature, r.temperature) ||
            last.changed(r, BmCtrlLimit, last.limit, r.limit) ||
            last.changed(r, BmCtrlMax, last.maximum, r.maximum) ||
            last.changed(r, BmUsbLimit, last.usbLimit, r.usbLimit));
        if (changed) ++changes;
        last = r;
        return changed;
    }
};
} // namespace lapis_power
