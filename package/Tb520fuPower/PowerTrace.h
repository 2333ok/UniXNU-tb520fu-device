// SPDX-License-Identifier: BSD-2-Clause-Patent
// Diagnostic data only. No locks, allocation, logging or device accesses in
// sleep callbacks or interrupt context. Times are AP observations, not PD wire times.
#pragma once
#include <stdint.h>

namespace lapis_power {
enum Event {
    Ipcc, LpassGlink, PmicRx, RingDrop, LinkDown, BatteryNotify, UsbNotify, Refresh,
    UcsiNotify, UcsiBusy, ConnectorCci, Status, Attach, Detach, ChangeAck,
    Timeout, StartGet, CrossSleep, Sample, EventCount
};

struct Counter {
    uint32_t total, before, restored;
    uint64_t last, first;

    void hit(uint64_t tick, uint64_t wake, uint32_t amount) {
        __atomic_fetch_add(&total, amount, __ATOMIC_RELAXED);
        __atomic_store_n(&last, tick, __ATOMIC_RELAXED);
        if (wake && tick >= wake && !__atomic_load_n(&first, __ATOMIC_RELAXED)) {
            uint64_t empty = 0;
            __atomic_compare_exchange_n(&first, &empty, tick, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        }
    }
};

struct Trace {
    Counter events[EventCount];
    uint32_t entry;
    uint64_t sleep, wake;

    // Board callbacks run with the secondary CPUs parked and SPIs masked.
    void prepare(uint32_t next, uint64_t tick) {
        entry = next;
        sleep = tick;
        wake = 0;
        for (auto &c : events) {
            c.before = __atomic_load_n(&c.total, __ATOMIC_RELAXED);
            c.first = 0;
        }
    }
    void restore(uint64_t tick) {
        for (auto &c : events) c.restored = __atomic_load_n(&c.total, __ATOMIC_RELAXED);
        wake = tick;
    }
    void hit(Event e, uint64_t tick, uint32_t amount = 1) {
        events[e].hit(tick, wake, amount);
    }
};

extern Trace trace;
#if defined(__aarch64__) || defined(__arm64__)
inline uint64_t ticks() {
    uint64_t t;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(t) :: "memory");
    return t;
}
#endif

} // namespace lapis_power
