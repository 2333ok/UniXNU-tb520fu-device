// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650 INTF1 interrupt layout and foreign-source guard adapted from
// UniXNU-tb710fu@4c507c1 GopDisplaySupport.cpp. lapis live.dts: SPI 83 level high.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
extern "C" unsigned lapis_refresh_hz();

extern "C" IOReturn armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *);
extern "C" IOReturn armcpu_spi_mask(uint32_t, bool);
extern "C" volatile uint32_t native_ufs_dpu_state;
extern "C" uint32_t native_ufs_dpu_live(unsigned);
extern "C" volatile uint32_t native_legacy_direct[14];

namespace {
constexpr unsigned irq = 32 + 83, bit = 1u << 27;
constexpr unsigned enable = 0x10/4, status = 0x14/4, clear = 0x18/4;
volatile uint32_t *mdp;
void (*signalEdge)(void *);
void *owner;
uint64_t lastEdge, lastSent, minInterval, period;
unsigned edges, sent, foreign;
bool failed, armed;

void interrupt(void *)
{
    if (!(mdp[status] & mdp[enable] & bit)) {
        // Never acknowledge a peer's interrupt on the MDSS summary.
        if (++foreign == 64) {
            __atomic_store_n(&failed, true, __ATOMIC_RELEASE);
            armcpu_spi_mask(irq, true);
        }
        return;
    }
    foreign = 0;
    uint64_t now = mach_absolute_time();
    mdp[clear] = bit;
    __asm__ volatile("dsb sy" ::: "memory");
    if (!__atomic_load_n(&armed, __ATOMIC_ACQUIRE)) return;
    if (lastEdge) __atomic_store_n(&period, now - lastEdge, __ATOMIC_RELAXED);
    lastEdge = now;
    __atomic_fetch_add(&edges, 1, __ATOMIC_RELAXED);
    // Deliver every second edge at 60 Hz, every physical edge at 120 or 144 Hz.
    if (now - __atomic_load_n(&lastSent, __ATOMIC_RELAXED) < minInterval) return;
    __atomic_store_n(&lastSent, now, __ATOMIC_RELEASE);
    __atomic_fetch_add(&sent, 1, __ATOMIC_RELAXED);
    signalEdge(owner);
}
}

extern "C" int sheng_dpu_vblank_register(void (*cb)(void *), void *context)
{
    if (!cb || !context || mdp) return -1;
    auto *mem = IODeviceMemory::withRange(0xae01000, 4096);
    if (!mem) return -1;
    auto *map = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
    mem->release();
    if (!map) return -1;
    auto *regs = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
    if (regs[0] != 0xa0000000 || (regs[enable] & bit)) {
        map->release();
        return -1;
    }
    const unsigned rate=lapis_refresh_hz();
    nanoseconds_to_absolutetime(750000000ull/rate,&minInterval);
    mdp = regs;
    owner = context;
    signalEdge = cb;
    // ArmCpu retains IRQ registrations until shutdown. Keep the callback target
    // and the register mapping alive for the same lifetime.
    if (armcpu_spi_attach(irq, false, interrupt, nullptr, nullptr, nullptr) != kIOReturnSuccess) {
        mdp = nullptr;
        map->release();
        return -1;
    }
    static_cast<OSObject *>(context)->retain();
    return 0;
}

extern "C" void sheng_dpu_vblank_arm(bool on)
{
    if (!mdp || (on && __atomic_load_n(&failed, __ATOMIC_ACQUIRE))) return;
    if (__atomic_exchange_n(&armed, on, __ATOMIC_ACQ_REL) == on) return;
    if (!on) mdp[enable] = mdp[enable] & ~bit;
    mdp[clear] = bit;
    __asm__ volatile("dsb sy" ::: "memory");
    if (on) mdp[enable] = mdp[enable] | bit;
    __asm__ volatile("dsb sy" ::: "memory");
}

extern "C" uint64_t sheng_dpu_vblank_last_abs()
{
    return __atomic_load_n(&lastSent, __ATOMIC_ACQUIRE);
}
