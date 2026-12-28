// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Tb520fuHid/Hid.h"
#include <kern/clock.h>
#include <kern/thread.h>
#include <IOKit/IODeviceMemory.h>

#define TB520FU_SPMI_READ32(p) (*(p))
#define TB520FU_SPMI_WRITE32(p, v) (*(p) = (v))
#define TB520FU_SPMI_BARRIER() __asm__ volatile("dmb osh" ::: "memory")
#include "Tb520fuKeys.h"
#include <pexpert/pexpert.h>
#include "Tb520fuPower/TypecProbe.h"
#include "Tb520fuPower/WakeTrace.h"

#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include "ArmCpuSleep.h"
#include "LapisStandby.h"
#include "Tb520fuPower/PowerTrace.h"
extern "C" int armcpu_sleep_register(const struct armcpu_sleep_board *);
extern "C" volatile struct armcpu_sleep_stats armcpu_sleep_stats;
extern "C" unsigned lapis_wake_ready;
extern "C" void lapis_cpu_standby(bool);
extern "C" void lapis_wifi_standby(bool);
extern "C" void lapis_backlight_standby(bool);
namespace {
IOService *keysDevice;
using namespace tb520fu_keys;

struct KeysProfile {
    static constexpr auto name = "Tb520fuKeys";
    static constexpr unsigned productID = 2;
    static constexpr unsigned reportBytes = sizeof(Report);
    static const uint8_t *descriptor() { return tb520fu_keys::descriptor; }
    static unsigned descriptorBytes() { return sizeof(tb520fu_keys::descriptor); }
    static void configure(IOService *device)
    {
        keysDevice=device;
        device->setProperty("Product", "TB520FU Physical Keys");
        device->setProperty("Transport", "SPMI");
        device->setProperty("PrimaryUsagePage", 1, 32);
        device->setProperty("PrimaryUsage", 6, 32);
    }
};
using KeysHid = Tb520fuHid<KeysProfile>;

struct Window {
    IOMemoryMap *mapping = nullptr;
    ~Window() { if (mapping) mapping->release(); }

    volatile uint32_t *map(IOPhysicalAddress base, IOByteCount length)
    {
        IODeviceMemory *mem = IODeviceMemory::withRange(base, length);
        if (!mem) return nullptr;
        mapping = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
        mem->release();
        return mapping ? (volatile uint32_t *)mapping->getVirtualAddress() : nullptr;
    }
};

#include "LapisStandby.inc"

// Publish only from the resumed worker. No restore-time SPMI read.
static void reportSleepTypec()
{
    const auto s = sleepTypec;
    char text[640];
    snprintf(text, sizeof text, "entry=%u apid=%d n=%u stop=%s status=0x%x base=0x%02x raw=0x%02x "
             "baseTick=%llu last=%llu full=%llu clearAfterFull=%llu first=%llu stable=%llu "
             "stableRaw=0x%02x lateFirst=%llu late=%llu lateRaw=0x%02x detached=%llu inserts=%u skipped=%u maxCost=%llu",
             s.entry, sleepMap.localApid, s.samples, s.stop ? s.stop : "none", s.status, s.base, s.raw,
             (unsigned long long)s.baseTick, (unsigned long long)s.last, (unsigned long long)s.full,
             (unsigned long long)s.clearAfterFull, (unsigned long long)s.first, (unsigned long long)s.stable,
             s.stableRaw, (unsigned long long)s.lateFirst, (unsigned long long)s.late, s.lateRaw,
             (unsigned long long)s.detached, s.inserts, s.skipped,
             (unsigned long long)s.maxCost);
    keysDevice->setProperty("LapisTraceSleepTypec", text);

    const auto &cc = s.cc;
    snprintf(text, sizeof text, "entry=%u events=%u guarded=%u withVbus=%u rejected=%u "
             "first=%llu stable=%llu firstRaw=0x%02x late=%llu",
             s.entry, cc.events, cc.guarded, cc.withVbus, cc.rejected,
             (unsigned long long)cc.first, (unsigned long long)cc.stable, cc.firstRaw,
             (unsigned long long)cc.late);
    keysDevice->setProperty("LapisTraceTypecStableCC", text);

    const auto &r = s.refusal;
    snprintf(text, sizeof text, "entry=%u rejected=%u prior=%llu:%02x first=%llu:%02x "
             "streak=%u orientation=%u guard=%u n=%u next=%llu:%02x,%llu:%02x,%llu:%02x",
             s.entry, cc.rejected, (unsigned long long)r.prior, r.previous,
             (unsigned long long)r.tick, r.raw, r.streak, r.orientation, (unsigned)r.guarded,
             r.count, (unsigned long long)r.next[0], r.following[0],
             (unsigned long long)r.next[1], r.following[1],
             (unsigned long long)r.next[2], r.following[2]);
    keysDevice->setProperty("LapisTraceTypecReject", text);

    const auto &h = s.history;
    const auto signal = [&](const char *key, const lapis_power::TypecSignal &v) {
        snprintf(text, sizeof text, "entry=%u hits=%u runs=%u rises=%u falls=%u high=%u "
                 "first=%llu firstLast=%llu firstOff=%llu firstSpan=%llu last=%llu "
                 "lastStart=%llu total=%llu longest=%llu",
                 s.entry, v.hits, v.runs, v.rises, v.falls, (unsigned)v.high,
                 (unsigned long long)v.first, (unsigned long long)v.firstLast,
                 (unsigned long long)v.firstOff, (unsigned long long)(v.firstLast - v.first),
                 (unsigned long long)v.last, (unsigned long long)v.since,
                 (unsigned long long)v.total, (unsigned long long)v.longest);
        keysDevice->setProperty(key, text);
    };
    signal("LapisTraceTypec89", h.exact89);
    signal("LapisTraceTypecCC", h.cc);
    signal("LapisTraceTypecVBUS", h.vbus);
    signal("LapisTraceTypecBit7", h.bit7);

    const unsigned cap = lapis_power::TypecHistory::capacity;
    const unsigned dropped = h.changes > cap ? h.changes - cap : 0;
    int used = snprintf(text, sizeof text, "entry=%u changes=%u dropped=%u maxGap=%llu",
                        s.entry, h.changes, dropped, (unsigned long long)h.maxGap);
    // Allow even full-width unsigned fields plus the trailing NUL.
    constexpr unsigned edgeBytes = 40;
    static_assert(128 + cap * edgeBytes <= sizeof text, "Type-C history report capacity");
    for (unsigned i = dropped; i < h.changes && used > 0 && (unsigned)used <= sizeof text - edgeBytes; ++i) {
        const auto &edge = h.edges[i % cap];
        const int n = snprintf(text + used, sizeof text - used, " %llu:%02x>%02x",
                               (unsigned long long)edge.tick, edge.from, edge.to);
        if (n < 0 || (unsigned)n >= sizeof text - used) break;
        used += n;
    }
    keysDevice->setProperty("LapisTraceTypecEdges", text);
}

static void reportCandidate(const char *key, const lapis_power::WakeCandidate &v)
{
    char text[384];
    snprintf(text, sizeof text, "entry=%u sleep=%llu restore=%llu power=%u baseline=%u count=%u "
             "first=%llu confirmed=%llu raw=0x%02x full=%llu bit7=%llu blocked=%u held=%u",
             v.entry, (unsigned long long)v.sleep, (unsigned long long)v.restore, v.power,
             unsigned(v.baseline), v.count, (unsigned long long)v.first, (unsigned long long)v.confirmed,
             v.raw, (unsigned long long)v.full, (unsigned long long)v.warning, v.blocked, unsigned(v.latched));
    keysDevice->setProperty(key, text);
}

// DidChange can arrive after the keys worker resumes. Readers must match
// each page generation to the final total before using a snapshot.
static void reportCapabilities(unsigned &published)
{
    const unsigned n = capabilities.end();
    if (published == n) return;
    const unsigned start = n > CapTrace::capacity ? n - CapTrace::capacity : 0;
    char text[640];
    const char *pages[] = {"LapisTracePm0", "LapisTracePm1", "LapisTracePm2"};
    static_assert(CapTrace::capacity == 3 * 8, "PM trace page count");
    for (unsigned page = 0; page < 3; ++page) {
        unsigned used = snprintf(text, sizeof text, "total=%u", n);
        for (unsigned i = start + page * 8; i < n && i < start + (page+1)*8; ++i) {
            CapTrace::Event e{};
            if (!capabilities.read(i,e) || used >= sizeof text) return;
            const int bytes = snprintf(text + used, sizeof text - used, " %u:%llu:%u:%u:%x>%x",
                e.seq, (unsigned long long)e.tick, e.entry, e.kind, e.from, e.to);
            if (bytes < 0 || unsigned(bytes) >= sizeof text - used) return;
            used += bytes;
        }
        keysDevice->setProperty(pages[page], text);
    }
    if (n != capabilities.end()) return;
    snprintf(text, sizeof text, "registered=%u total=%u dropped=%u", unsigned(capabilityRegistered), n, start);
    keysDevice->setProperty("LapisTracePm", text);
    published = n;
}

void run()
{
    // live.dts qcom,spmi@c42d000, bus 0 EE 0. Only map the observer slice for EE 0.
    Window core, observer, config;
    sk_arbiter arbiter{
        core.map(0x0c400000, 0x3000),
        observer.map(0x0c440000, SK_OBS_EE_STRIDE),
        config.map(0x0c42d000, 0x4000), 0
    };
    // Once at startup, using the existing v7 tables, never in should_wake.
    const auto m = lapis_power::inspectTypecMap(arbiter);
    char typec[256];
    snprintf(typec, sizeof typec, "bus=0 ee=0 ppid=0x%03x layout=%d count=%u state=%s "
             "matches=%u first=%d last=%d local=%u localApid=%d writeMask=0x%x irqMask=0x%x read=untested",
             lapis_power::typecPpid, m.layout, m.count, m.state(), m.matches, m.first, m.last,
             m.local, m.localApid, m.writers, m.irqOwners);
    IOLog("LapisTypecMap %s\n", typec);
    sk_keys keys{};
    if (sk_open(&arbiter, &keys) || keys.gpio < 0) {
        IOLog("TB520FU keys: SPMI observer unavailable\n");
        return;
    }
    IOLog("TB520FU keys: PON apid=%d PM8550-GPIO6 apid=%d\n", keys.pon, keys.gpio);
    if (!KeysHid::start()) {
        IOLog("TB520FU keys: HID initialization failed\n");
        return;
    }
    keysDevice->setProperty("LapisTypecMap",typec);
    unsigned probeArg = 0, ticks = 0;
    const bool probeEnabled = PE_parse_boot_argn("lapis-typec-ro", &probeArg, sizeof(probeArg)) && probeArg == 1;
    unsigned sleepArg = 0;
    sleepMap = m;
    sleepTypecEnabled = !probeEnabled &&
        PE_parse_boot_argn("lapis-typec-sleep", &sleepArg, sizeof sleepArg) && sleepArg == 1;
    unsigned wakeArg = 0, published = ~0u;
    wakeTraceEnabled = sleepTypecEnabled &&
        PE_parse_boot_argn("lapis-wake-trace", &wakeArg, sizeof wakeArg) && wakeArg == 1;
    armWake(arbiter,keys.pon);
    lapis_power::TypecProbe probe{};
    unsigned promote=0;
    State state{};
    state.reset();
    Report sent{};
    for (;;) {
        IOSleep(15);
        if (__atomic_exchange_n(&resumed,0,__ATOMIC_ACQ_REL)) {
            state.reset();
            if (sleepTypecEnabled) reportSleepTypec();
            if (wakeTraceEnabled) {
                reportCandidate("LapisTraceWakePrevious", previousCandidate);
                reportCandidate("LapisTraceWakeCandidate", wakeCandidate);
            }
            if (__atomic_load_n(&byPower,__ATOMIC_ACQUIRE)) promote=15;
        }
        if (promote) {
            if (promote==15 || promote==1)
                if (auto *root=IOService::getPMRootDomain())
                    root->requestUserActive(keysDevice,"PowerButton");
            --promote;
        }
        if (wakeTraceEnabled) reportCapabilities(published);
        uint8_t raw = 0;
        Report next{};
        if (sk_sample(&arbiter, &keys, &raw)) {
            state.reset();
        } else {
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            next = state.sample(raw, ns / 1000000);
        }
        if (probeEnabled && !probe.stopped && ++ticks == 64) {
            ticks = 0;
            probe.sample(arbiter, m);
            char report[160];
            snprintf(report, sizeof report, "n=%u apid=%d result=%s status=0x%x raw=0x%02x level=%s stopped=%u",
                     probe.samples, m.localApid, probe.result, probe.status, probe.raw, probe.level(),
                     (unsigned)probe.stopped);
            keysDevice->setProperty("LapisTypecProbe", report);
            if (probe.samples == 1 || probe.stopped) IOLog("LapisTypecProbe %s\n", report);
        }
        if (!memcmp(&next, &sent, sizeof(next))) continue;
        if (KeysHid::submit(reinterpret_cast<const uint8_t *>(&next), sizeof(next)) == kIOReturnSuccess) {
            sent = next;
            state.accepted();
        }
    }
}

void worker(void *, wait_result_t)
{
    run();
    thread_terminate(current_thread());
}
} // namespace

extern "C" void tb520fu_keys_start(void)
{
    thread_t thread;
    if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
    else
        IOLog("TB520FU keys: thread creation failed\n");
}
