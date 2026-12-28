// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared SE6/SE7 open-drain transport. Lock across pin takeover and restore.
#pragma once
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include "Tb520fuBacklight/BitI2c.h"

namespace lapis_qup {
using namespace lapis_i2c;
IOLock *lock();
struct Bus {
    IOMemoryMap *mapping = nullptr;
    volatile uint32_t *pin[2] = {};
    uint32_t cfg[2], out[2], owner[2];
    BitI2c master;

    static void store(volatile uint32_t *p, uint32_t v)
    {
        *p = v;
        __asm__ volatile("dmb osh" ::: "memory");
    }

    void drive(unsigned i, bool release)
    {
        // Output latch stays at zero. Release by disabling output.
        store(pin[i], owner[i] | (release ? 3u : (1u << 9)));
    }

    bool open(unsigned index)
    {
        if (index > 1 || mapping) return false;
        const unsigned sda = index ? 60 : 56;
        auto *mem = IODeviceMemory::withRange(0xf100000ull + sda * 4096, 8192);
        if (!mem) return false;
        auto *map = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
        mem->release();
        if (!map) return false;
        for (unsigned i = 0; i < 2; ++i) {
            pin[i] = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress() + i * 4096);
            cfg[i] = pin[i][0];
            if (cfg[i] == UINT32_MAX) { map->release(); return false; }
            owner[i] = (cfg[i] & (1u << 11)) ? 1u << 12 : 0;
            out[i] = pin[i][1] & 2;
        }
        mapping = map;
        for (unsigned i = 0; i < 2; ++i) {
            drive(i, true);
            store(pin[i] + 1, 0);
        }
        master.configure({this,
            [](void *c, bool r) { static_cast<Bus *>(c)->drive(0, r); },
            [](void *c, bool r) { static_cast<Bus *>(c)->drive(1, r); },
            [](void *c) { return bool(static_cast<Bus *>(c)->pin[0][1] & 1); },
            [](void *c) { return bool(static_cast<Bus *>(c)->pin[1][1] & 1); },
            [](void *, unsigned us) { IODelay(us); }}, 4, 200);
        IODelay(5);
        return true;
    }

    ~Bus()
    {
        if (!mapping) return;
        for (unsigned i = 0; i < 2; ++i) {
            drive(i, true);
            store(pin[i] + 1, out[i]);
            store(pin[i], cfg[i]);
        }
        mapping->release();
    }
};
}
