// SPDX-License-Identifier: BSD-2-Clause-Patent
// Internal display ranges and worker pattern: UniXNU-tb710fu@4c507c1.
// Open-drain transport: onepluspad-2pro-macos@c5dee36f Sm8750BitI2c.h.
// SM8650 pin pairs from lapis live.dts. Keep firmware power and bias untouched.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <kern/thread_call.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include "Level.h"
#include "BitI2c.h"

namespace {
using namespace lapis_bl;
using namespace lapis_i2c;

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

    bool open(unsigned sda)
    {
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

    bool read(Dac &v)
    {
        uint8_t lo = TB520FU_KTZ8866_REG_LSB, hi = TB520FU_KTZ8866_REG_MSB;
        return master.writeRead(TB520FU_KTZ8866_I2C_ADDR, &lo, 1, &v.lo, 1) == I2c::ok &&
               master.writeRead(TB520FU_KTZ8866_I2C_ADDR, &hi, 1, &v.hi, 1) == I2c::ok;
    }

    bool setVerified(Dac v)
    {
        const uint8_t lo[] = {TB520FU_KTZ8866_REG_LSB, v.lo};
        const uint8_t hi[] = {TB520FU_KTZ8866_REG_MSB, v.hi};
        Dac got;
        return master.write(TB520FU_KTZ8866_I2C_ADDR, lo, 2) == I2c::ok &&
               master.write(TB520FU_KTZ8866_I2C_ADDR, hi, 2) == I2c::ok &&
               read(got) && got.lo == v.lo && got.hi == v.hi;
    }
};

// One boot-lifetime internal panel. Lock covers mux save/restore and both DACs.
IOLock *pairLock;
thread_call_t worker;
unsigned requested, current;
bool fault;

Result transfer(unsigned target)
{
    Bus bus[2];
    if (!bus[0].open(56) || !bus[1].open(60)) return Result::unavailable;
    return apply(bus, target, current);
}

void update(thread_call_param_t context, thread_call_param_t)
{
    auto *display = static_cast<IOService *>(context);
    IOLockLock(pairLock);
    unsigned target = __atomic_load_n(&requested, __ATOMIC_ACQUIRE);
    if (!fault && target != current) {
        Result result = transfer(target);
        if (result == Result::ok) {
            display->setProperty("LapisBacklightLevel", current, 32);
        } else {
            fault = result == Result::uncertain;
            display->setProperty("LapisBacklightError", unsigned(result), 32);
            IOLog("lapis: dual KTZ8866 update failed (%u)\n", unsigned(result));
        }
    }
    IOLockUnlock(pairLock);
}

static bool add_brightness_range(OSDictionary *parameters, const char *name,
                                 uint32_t min, uint32_t max, uint32_t value)
{
    OSDictionary *range = OSDictionary::withCapacity(3);
    if (!range) return false;
    OSNumber *minimum = OSNumber::withNumber(min, 32);
    OSNumber *maximum = OSNumber::withNumber(max, 32);
    OSNumber *initial = OSNumber::withNumber(value, 32);
    const bool ok = minimum && maximum && initial &&
                    range->setObject("min", minimum) && range->setObject("max", maximum) &&
                    range->setObject("value", initial) && parameters->setObject(name, range);
    OSSafeReleaseNULL(minimum);
    OSSafeReleaseNULL(maximum);
    OSSafeReleaseNULL(initial);
    range->release();
    return ok;
}
}

extern "C" void lapis_backlight_register(IOService *display)
{
    if (pairLock) return;
    pairLock = IOLockAlloc();
    if (!pairLock) return;
    IOLockLock(pairLock);
    Result result = transfer(0);
    IOLockUnlock(pairLock);
    IOLog("lapis: dual KTZ8866 probe=%u level=%u\n", unsigned(result), current);
    if (result != Result::ok) return;
    auto *params = OSDictionary::withCapacity(2);
    if (!params) return;
    constexpr unsigned ceiling = maxNits * 1000;
    auto call = thread_call_allocate_with_options(update, display, THREAD_CALL_PRIORITY_KERNEL,
                                                  THREAD_CALL_OPTIONS_ONCE);
    if (call && add_brightness_range(params, "brightness", minimum, maximum, current) &&
        add_brightness_range(params, "BrightnessMilliNits", 1, ceiling, current * ceiling / maximum) &&
        display->setProperty("IODisplayParameters", params) &&
        display->setProperty("external", false) && display->setProperty("backlight-control", true)) {
        display->retain();
        display->setProperty("LapisBacklightLevel", current, 32);
        __atomic_store_n(&worker, call, __ATOMIC_RELEASE);
    } else if (call) {
        thread_call_free(call);
    }
    params->release();
}

extern "C" void lapis_backlight_submit(uint64_t bits)
{
    auto call = __atomic_load_n(&worker, __ATOMIC_ACQUIRE);
    unsigned level = swapLevel(bits);
    if (call && level && __atomic_exchange_n(&requested, level, __ATOMIC_ACQ_REL) != level)
        thread_call_enter(call);
}
