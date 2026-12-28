// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-tb710fu 0ede7e7 and 40c3fb3 for lapis PMK8550.
// Only the boot CPU runs these three callbacks. No locks, logging or HID here.
extern "C" void lapis_glink_boundary(bool);
extern "C" uint64_t lapis_glink_sleep_tick(void);
static sk_arbiter observerBus;
static int powerApid;
static LapisWakeFilter wakeFilter;
static unsigned resumed, byPower;

static bool sleepTypecEnabled, wakeTraceEnabled;
static lapis_power::WakeCandidate wakeCandidate, previousCandidate;

static lapis_power::TypecMap sleepMap;
static lapis_power::TypecSleep sleepTypec;
static const char *typecFault;

static void sampleSleepTypec(uint64_t full)
{
    // One pre-mapped channel, no table scan, heap, IRQ ack or GLINK traffic.
    lapis_power::TypecProbe one{};
    const auto start = lapis_power::ticks();
    one.sample(observerBus, sleepMap);
    const auto now = lapis_power::ticks();
    auto &s = sleepTypec;
    const auto cost = now - start;
    if (cost > s.maxCost) s.maxCost = cost;
    s.status = one.status;
    if (one.status != SK_STATUS_DONE || cost >= 19200) {
        // Latch for this boot, even if the timeout happened at the baseline.
        s.stop = typecFault = one.status != SK_STATUS_DONE ? one.result : "slow";
        return;
    }
    const unsigned strict = s.inserts, clean = s.cc.withVbus;
    s.observe(one.raw, now, full);
    if (wakeTraceEnabled)
        wakeCandidate.observe(s, strict, clean, lapis_power::transport, full);
}

static void prepareSleep()
{
    lapis_power::trace.prepare(armcpu_sleep_stats.entries + 1, lapis_power::ticks());
    lapis_glink_boundary(false);
    if (wakeTraceEnabled) {
        previousCandidate = wakeCandidate;
        wakeCandidate.begin(lapis_power::trace.entry, lapis_power::trace.sleep, lapis_power::transport);
    }
    if (sleepTypecEnabled) {
        sleepTypec.begin(lapis_power::trace.entry);
        if (typecFault) sleepTypec.stop = typecFault;
        else sampleSleepTypec(0);
    }
    wakeFilter={};
    __atomic_store_n(&byPower,0,__ATOMIC_RELEASE);
}
static int powerPressed(uint32_t intid)
{
    if (intid!=27) return 0;
    uint8_t value=0;
    int rc=sk_read8(&observerBus,powerApid,SK_REG_RT_STS,&value);
    if (!wakeFilter.sample(!rc,(value&SK_PON_KPDPWR)!=0)) {
        const auto full = lapis_glink_sleep_tick();
        if (sleepTypecEnabled && sleepTypec.due(!rc && !(value & SK_PON_KPDPWR)))
            sampleSleepTypec(full);
        return 0;
    }
    __atomic_store_n(&byPower,1,__ATOMIC_RELEASE);
    return 1;
}
static void restoreKeys()
{
    lapis_power::trace.restore(lapis_power::ticks());
    lapis_glink_boundary(true);
    if (wakeTraceEnabled) {
        wakeCandidate.restore = lapis_power::trace.wake;
        wakeCandidate.power = __atomic_load_n(&byPower, __ATOMIC_ACQUIRE);
    }
    __atomic_store_n(&resumed,1,__ATOMIC_RELEASE);
}
#ifndef TB520FU_STANDBY_HOST_TEST
static const armcpu_sleep_board platform={prepareSleep,powerPressed,restoreKeys,nullptr,0,nullptr,0};

extern "C" void lapis_iris33_standby(bool entering) __attribute__((weak_import));

using CapTrace = lapis_power::CapabilityTrace;
static CapTrace capabilities;
static bool capabilityRegistered;
static_assert(unsigned(kIOPMSystemCapabilityWillChange) == CapTrace::Will &&
              unsigned(kIOPMSystemCapabilityDidChange) == CapTrace::Did, "capability flags");

static IOReturn capabilityNotice(void *,void *,natural_t message,IOService *,void *arg,vm_size_t size)
{
    if (message == kIOMessageSystemCapabilityChange && arg &&
        size >= sizeof(IOPMSystemCapabilityChangeParameters)) {
        const auto *p = static_cast<const IOPMSystemCapabilityChangeParameters *>(arg);
        capabilities.change(p->changeFlags, p->fromCapabilities, p->toCapabilities,
                            armcpu_sleep_stats.entries, lapis_power::ticks());
    }
    return kIOReturnSuccess;
}

static IOReturn powerNotice(void *,void *,natural_t message,IOService *,void *,vm_size_t)
{
    if (wakeTraceEnabled) {
        const unsigned kind = message == kIOMessageSystemWillSleep ? CapTrace::Sleeping :
            message == kIOMessageSystemWillNotSleep ? CapTrace::Cancelled :
            message == kIOMessageSystemWillPowerOn ? CapTrace::PowerOn :
            message == kIOMessageSystemHasPoweredOn ? CapTrace::PoweredOn : 0u;
        if (kind) capabilities.record(kind, 0, 0, armcpu_sleep_stats.entries, lapis_power::ticks());
    }
    auto *root=IOService::getPMRootDomain();
    if (message==kIOMessageSystemWillSleep) {
        IOLog("lapis standby: sleeping entries=%u\n",armcpu_sleep_stats.entries);
        if (lapis_iris33_standby) lapis_iris33_standby(true);
        lapis_wifi_standby(true);
        lapis_backlight_standby(true);
        lapis_cpu_standby(true);
    } else if (message==kIOMessageSystemWillPowerOn && root) {
        root->claimSystemWakeEvent(root,1u,__atomic_load_n(&byPower,__ATOMIC_ACQUIRE)
                                   ?"Lapis PowerButton":"Lapis standby");
    } else if (message==kIOMessageSystemWillNotSleep || message==kIOMessageSystemHasPoweredOn) {
        lapis_cpu_standby(false);
        lapis_backlight_standby(false);
        lapis_wifi_standby(false);
        const auto &st=armcpu_sleep_stats;
        IOLog("lapis standby: %s entries=%u reason=%u ticks=%u failures=%u power=%u\n",
              message==kIOMessageSystemHasPoweredOn?"awake":"cancelled",
              st.entries,st.last_reason,st.ticks,st.cpu_off_failures,__atomic_load_n(&byPower,__ATOMIC_ACQUIRE));
    }
    return kIOReturnSuccess;
}
static void armWake(const sk_arbiter &bus,int apid)
{
    uint8_t value=0;
    if (apid<0 || sk_read8(&bus,apid,SK_REG_RT_STS,&value)) return;
    observerBus=bus;
    powerApid=apid;
    for (unsigned i=0;i<100 && !IOService::getPMRootDomain();++i) IOSleep(100);
    if (!IOService::getPMRootDomain() || armcpu_sleep_register(&platform) ||
        !registerSleepWakeInterest(powerNotice,nullptr,nullptr)) {
        IOLog("lapis standby: registration failed\n");
        return;
    }
    if (wakeTraceEnabled)
        capabilityRegistered = registerPrioritySleepWakeInterest(capabilityNotice,nullptr,nullptr) != nullptr;
    __atomic_store_n(&lapis_wake_ready,1,__ATOMIC_RELEASE);
    IOLog("lapis standby: PON armed apid=%d\n",apid);
}
#endif
