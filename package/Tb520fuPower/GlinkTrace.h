// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../Tb520fuAudio/QcomGlink.h"
#include "Battmgr.h"
#include "QcomUcsi.h"

namespace lapis_power {
constexpr char pmicChannel[] = "PMIC_RTR_ADSP_APPS";
inline bool isPmic(const QcomGlinkChannel &c) {
    for (unsigned i = 0; i < sizeof pmicChannel; ++i)
        if (c.name[i] != pmicChannel[i]) return false;
    return true;
}

// Same framing as QcomGlink.c, but only peek at headers within a frozen
// [tail,head) range. The remote may append; never advance or ACK anything.
// Like OnePlus AdspObserve.h, restrict payload inspection to known headers.
// Only a complete, stable scan may publish these bits.
struct SleepHeaders {
    bool usb, ucsi, rejected;
};

struct GlinkSnapshot {
    uint64_t tick;
    int pending; // AP GICD_ISPENDR, -1 when unavailable
    uint32_t head, tail, length, bytes, scanned, frames, dropped;
    uint32_t slots, advertised, busy, partial, queued, failed, requests;
    uint16_t rcid;
    bool valid, complete, moved, online;

    uint32_t word(const QcomGlinkFifo &f, uint32_t offset) const {
        uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i)
            v |= uint32_t(f.data[(tail + offset + i) % length]) << (8*i);
        return v;
    }
    void capture(const QcomGlink &g, int irq, uint64_t now, SleepHeaders *peek = nullptr) {
        *this = {};
        tick = now;
        pending = irq;
        dropped = g.dropped;
        if (g.broken || !g.version_agreed) return;
        unsigned capacity = 0;
        for (const auto &c : g.channel) {
            if (!c.used || !c.up || !isPmic(c)) continue;
            if (!c.intent_count || c.intent_count > QCOM_GLINK_MAX_LOCAL_INTENTS) return;
            online = true;
            rcid = c.rcid;
            slots = c.intent_count;
            capacity = c.intent_size;
            failed = c.done_failed;
            for (unsigned i = 0; i < slots; ++i) {
                if (c.local[i].advertised) advertised |= 1u << i;
                if (c.local[i].busy) busy |= 1u << i;
                if (c.local[i].fill) partial |= 1u << i;
            }
            break;
        }
        const auto &f = g.rx;
        length = f.length;
        if (!f.data || !f.head || !f.tail || !length || length > 0x100000 || (length & 7)) return;
        head = *f.head;
        tail = *f.tail;
        if (head >= length || tail >= length || ((head | tail) & 7)) return;
        valid = true;
        bytes = head >= tail ? head - tail : length - tail + head;
#if defined(__aarch64__) || defined(__arm64__)
        __asm__ volatile("dmb oshld" ::: "memory");
#endif
        while (scanned < bytes && frames < 128) {
            const unsigned left = bytes - scanned;
            const uint32_t h = word(f, scanned), param = word(f, scanned+4);
            const bool pmic = online && (h >> 16) == rcid;
            unsigned span = 8;
            switch (h & 0xffffu) {
            case QCOM_GLINK_TX_DATA:
            case QCOM_GLINK_TX_DATA_CONT: {
                if (left < 16) return;
                const unsigned n = word(f, scanned+8);
                if (n > left-16) return;
                span = 16 + ((n+7) & ~7u);
                if (pmic) {
                    if (!param || param > slots) return;
                    const unsigned bit = 1u << (param-1);
                    if (peek) {
                        if (!(advertised & bit) || (queued & bit) || n < 12 || n > capacity ||
                            (h & 0xffffu) != QCOM_GLINK_TX_DATA || word(f, scanned+12)) {
                            peek->rejected = true;
                        } else {
                            const unsigned owner = word(f, scanned+16), op = word(f, scanned+24);
                            if (owner == BmOwner && op == BmNotification) {
                                if (n < 16) peek->rejected = true;
                                else if ((word(f, scanned+28) & 255u) == BmUsbGet) peek->usb = true;
                            }
                            if (owner == QCOM_UCSI_OWNER && op == kUcsiOpNotify) peek->ucsi = true;
                        }
                    }
                    queued |= bit;
                }
                break;
            }
            case QCOM_GLINK_INTENT:
                if (param > (left-8)/8) return;
                span += param*8;
                break;
            case QCOM_GLINK_OPEN:
                if (!(param & 65535u)) return;
                span += ((param & 65535u)+7) & ~7u;
                if (span > left || pmic) return;
                break;
            case QCOM_GLINK_CLOSE:
                if (pmic) return;
                break;
            case QCOM_GLINK_RX_INTENT_REQ:
                if (pmic) ++requests;
                break;
            case QCOM_GLINK_VERSION: case QCOM_GLINK_VERSION_ACK:
                if (peek) peek->rejected = true;
                break;
            case QCOM_GLINK_OPEN_ACK: case QCOM_GLINK_CLOSE_ACK:
            case QCOM_GLINK_RX_DONE: case QCOM_GLINK_RX_DONE_W_REUSE:
            case QCOM_GLINK_RX_INTENT_REQ_ACK: case QCOM_GLINK_READ_NOTIF:
            case QCOM_GLINK_SIGNALS: break;
            default: return;
            }
            scanned += span;
            ++frames;
        }
#if defined(__aarch64__) || defined(__arm64__)
        __asm__ volatile("dmb oshld" ::: "memory");
#endif
        moved = *f.head != head || *f.tail != tail;
        complete = scanned == bytes && !moved;
    }
    unsigned occupied() const {
        unsigned n = 0;
        for (unsigned mask = busy | partial | queued | failed; mask; mask &= mask-1) ++n;
        return n;
    }
};

// The AP never consumes RX while parked. Re-scan the bounded prefix only
// when it grows. A full set of intents can hide a later USB notification.
struct SleepUsb {
    enum Stop : unsigned { None, Baseline, Channel, InvalidFrame, UnstableRestore };
    uint64_t usb, ucsi, full, request, last;
    unsigned polls, scans, moved, head, divider;
    Stop stop;
    bool offline;

    void begin(const GlinkSnapshot &b, uint64_t disconnected) {
        *this = {};
        head = b.head;
        offline = disconnected && b.tick >= disconnected && b.tick - disconnected <= 20ull*19200000;
        if (!b.complete || !b.online || b.bytes || b.occupied() || !b.slots ||
            b.advertised != (1u << b.slots)-1) stop = Baseline;
    }
    bool due() {
        if (stop || ++divider < 5) return false;
        divider = 0;
        return true;
    }
    void accept(const GlinkSnapshot &b, const GlinkSnapshot &s, const SleepHeaders &h, bool finalScan = false) {
        ++scans;
        if (s.moved) {
            ++moved;
            if (finalScan) stop = UnstableRestore;
            return; // leave head unchanged for retry on the next tick
        }
        if (!s.online || b.rcid != s.rcid || b.slots != s.slots || b.advertised != s.advertised ||
            s.busy || s.partial || s.failed || s.tail != b.tail || s.length != b.length) {
            stop = Channel;
            return;
        }
        if (!s.complete || h.rejected || s.bytes < (head + b.length - b.tail) % b.length) {
            stop = InvalidFrame;
            return;
        }
        head = s.head;
        last = s.tick;
        if (h.usb && !usb) usb = last;
        if (h.ucsi && !ucsi) ucsi = last;
        if (s.occupied() == s.slots && !full) full = last;
        if (s.requests && !request) request = last;
    }
    void poll(const QcomGlink &g, const GlinkSnapshot &b, uint64_t now) {
        if (stop) return;
        ++polls;
        const auto &f = g.rx;
        if (!f.head || !f.tail || *f.tail != b.tail) { stop = Channel; return; }
        if (*f.head == head) return;
        SleepHeaders h{};
        GlinkSnapshot s{};
        s.capture(g, -1, now, &h);
        accept(b, s, h);
    }
};

// Single GLINK worker publishes once per window. No reader sees partial IDs.
struct FirstDone {
    uint64_t tick;
    uint32_t intent, reuse, failures;
    uint16_t lcid, rcid;
    void observe(const QcomGlinkChannel &c, uint32_t id, bool reused, int result, uint64_t now) {
        if (__atomic_load_n(&tick, __ATOMIC_RELAXED)) return;
        if (result != QcomGlinkOk) {
            __atomic_fetch_add(&failures, 1u, __ATOMIC_RELAXED);
            return;
        }
        lcid = c.lcid;
        rcid = c.rcid;
        intent = id;
        reuse = reused;
        __atomic_store_n(&tick, now, __ATOMIC_RELEASE);
    }
};
struct GlinkTrace {
    GlinkSnapshot before, restore;
    FirstDone any, pmic;
    SleepUsb sleepUsb;
    void done(const QcomGlinkChannel &c, uint32_t id, bool reused, int result, uint64_t now) {
        if (!restore.tick || now < restore.tick) return;
        any.observe(c, id, reused, result, now);
        if (isPmic(c)) pmic.observe(c, id, reused, result, now);
    }
};
extern GlinkTrace transport;
} // namespace lapis_power
