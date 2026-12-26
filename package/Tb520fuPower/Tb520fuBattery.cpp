// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-tb710fu@4c507c1 Tb710fuBattery.cpp. ADSP callbacks
// only enqueue events. The work loop serializes all PMIC requests and IOKit updates.
#include <kern/clock.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSSymbol.h>
#include "Tb710fuPowerLink.h"
#include "Battmgr.h"
#include "ArmCpuSleep.h"

extern "C" volatile struct armcpu_sleep_stats armcpu_sleep_stats;

namespace {
constexpr uint32_t kRequestMs = 2000, kRefreshMs = 15000, kRing = 16, kMessage = 560;
constexpr char kChannel[] = "PMIC_RTR_ADSP_APPS";
}

class Tb520fuBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(Tb520fuBattery)
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *request = nullptr, *refresh = nullptr;
    IOInterruptEventSource *inbox = nullptr;
    IOSimpleLock *ringLock = nullptr;
    struct {uint32_t length; uint8_t data[kMessage];} ring[kRing];
    uint32_t ringHead = 0, ringCount = 0;
    volatile uint32_t channelUp = 0, channelChanged = 0, channelLost = 0;
    bool wasUp = false, published = false;
    Battmgr bm = {};
    struct Meter {
        uint64_t seconds;
        uint32_t counter, voltage, percent, external, entries, full;
    } previous = {};

    // Bracket standby with normal refreshes. Wall time may jump after early
    // boot, so require a real platform entry before publishing a pair.
    void meterGap(const BatterySample &s) {
        clock_sec_t now;
        clock_usec_t us;
        clock_get_calendar_microtime(&now, &us);
        const unsigned mask = (1u << BmCounter) | (1u << BmVoltage);
        if ((bm.valid & mask) != mask) { previous = {}; return; }
        Meter current = {static_cast<uint64_t>(now), bm.value[BmCounter],
                         bm.value[BmVoltage], s.percent, static_cast<uint32_t>(s.external),
                         armcpu_sleep_stats.entries, (bm.valid & (1u << BmFull)) ? bm.value[BmFull] : 0u};
        if (previous.seconds && current.entries == previous.entries + 1 && current.seconds > previous.seconds) {
            setProperty("LapisGapStartFullUAH", previous.full, 32);
            setProperty("LapisGapEndFullUAH", current.full, 32);
            setProperty("LapisGapEntry", current.entries, 32);
            setProperty("LapisGapStart", previous.seconds, 64);
            setProperty("LapisGapEnd", current.seconds, 64);
            setProperty("LapisGapStartUAH", previous.counter, 32);
            setProperty("LapisGapEndUAH", current.counter, 32);
            setProperty("LapisGapStartUV", previous.voltage, 32);
            setProperty("LapisGapEndUV", current.voltage, 32);
            setProperty("LapisGapStartPercent", previous.percent, 32);
            setProperty("LapisGapEndPercent", current.percent, 32);
            setProperty("LapisGapExternal", previous.external | (current.external << 1), 32);
        }
        previous = current;
    }
    Tb710fuPowerLink *link = nullptr;

    static void linkState(void *context, int up) {
        Tb520fuBattery *self = static_cast<Tb520fuBattery *>(context);
        if (!up) {
            IOSimpleLockLock(self->ringLock);
            self->ringHead = self->ringCount = 0;
            IOSimpleLockUnlock(self->ringLock);
            __atomic_store_n(&self->channelLost, 1u, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&self->channelUp, up ? 1u : 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&self->channelChanged, 1u, __ATOMIC_RELEASE);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }
    static void linkReceive(void *context, const uint8_t *data, uint32_t length) {
        Tb520fuBattery *self = static_cast<Tb520fuBattery *>(context);
        if (length < 12 || le32(data) != BmOwner) return;
        IOSimpleLockLock(self->ringLock);
        if (self->ringCount < kRing && length <= kMessage) {
            auto &slot = self->ring[(self->ringHead + self->ringCount) % kRing];
            memcpy(slot.data, data, length);
            slot.length = length;
            self->ringCount++;
        }
        IOSimpleLockUnlock(self->ringLock);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }

    void pump() {
        if (!wasUp || !link) return;
        uint8_t out[24];
        if (!bmNext(&bm, out)) return;
        // A refused send gets the same bounded timeout as a lost reply.
        tb710fu_power_link_send(link, out, sizeof out);
        request->setTimeoutMS(kRequestMs);
    }
    void flag(const char *key, bool value) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        if (symbol) setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
        OSSafeReleaseNULL(symbol);
    }
    void publish() {
        BatterySample s = {};
        if (!bmSample(&bm, &s)) {
            if (bm.cycles <= 3)
                printf("TB520FU battery: incomplete cycle mask=%x errors=%u timeouts=%u\n",
                       bm.valid, bm.errors, bm.timeouts);
            return;
        }
        meterGap(s);
        setBatteryInstalled(true);
        setCurrentCapacity(s.percent);
        setMaxCapacity(100);
        setExternalConnected(s.external);
        setExternalChargeCapable(s.external);
        flag("AppleRawExternalConnected", s.external);
        setIsCharging(s.charging);
        flag("FullyCharged", s.full);
        setAtCriticalLevel(s.critical);
        setTimeRemaining(0xffff);
        setProperty("LapisCapacityHundredths", bm.value[BmCapacity], 32);
        setProperty("LapisBatteryStatus", bm.value[BmStatus], 32);
        // Report the raw firmware units separately from Apple's 0..100 capacity.
        // The current field contains the signed two's complement wire value.
        static const char *const names[] = {"LapisVoltageUV", "LapisCurrentRaw",
                                           "LapisChargeCounterUAH", "LapisFullUAH"};
        for (unsigned i = BmVoltage; i < BmFields; ++i) {
            if (bm.valid & (1u << i)) setProperty(names[i - BmVoltage], bm.value[i], 32);
            else removeProperty(names[i - BmVoltage]);
        }
        setProperty("LapisBatteryCycle", bm.cycles, 32);
        updateStatus();
        if (!published) {
            published = true;
            registerService();
            printf("TB520FU battery: %u%% external=%d charging=%d\n", s.percent, s.external, s.charging);
        }
    }
    void handle(int result) {
        if (result == BmAnswer || result == BmCycleDone) request->cancelTimeout();
        if (result == BmCycleDone) publish();
        pump();
    }

    static void inboxAction(OSObject *owner, IOInterruptEventSource *, int) {
        Tb520fuBattery *self = OSDynamicCast(Tb520fuBattery, owner);
        if (!self || !self->link) return;
        if (__atomic_exchange_n(&self->channelChanged, 0u, __ATOMIC_ACQ_REL)) {
            const bool up = __atomic_load_n(&self->channelUp, __ATOMIC_ACQUIRE) != 0;
            // A down/up pair may coalesce into one event. Remember the loss so the readings are re-read.
            if (__atomic_exchange_n(&self->channelLost, 0u, __ATOMIC_ACQ_REL)) {
                self->request->cancelTimeout();
                self->refresh->cancelTimeout();
                self->bm = {};
                self->previous = {};
                self->wasUp = false;
            }
            if (up && !self->wasUp) {
                self->wasUp = true;
                uint8_t enable[28];
                bmSubscribe(enable);
                tb710fu_power_link_send(self->link, enable, sizeof enable);
                self->bm.pending = 1;
                self->pump();
                self->refresh->setTimeoutMS(kRefreshMs);
            }
        }
        for (;;) {
            uint8_t data[kMessage];
            uint32_t length = 0;
            IOSimpleLockLock(self->ringLock);
            if (self->ringCount) {
                auto &slot = self->ring[self->ringHead];
                length = slot.length;
                memcpy(data, slot.data, length);
                self->ringHead = (self->ringHead + 1) % kRing;
                self->ringCount--;
            }
            IOSimpleLockUnlock(self->ringLock);
            if (!length) break;
            if (self->wasUp) self->handle(bmReceive(&self->bm, data, length));
        }
    }
    static void requestAction(OSObject *owner, IOTimerEventSource *) {
        Tb520fuBattery *self = OSDynamicCast(Tb520fuBattery, owner);
        if (self && self->wasUp) self->handle(bmTimeout(&self->bm));
    }
    static void refreshAction(OSObject *owner, IOTimerEventSource *sender) {
        Tb520fuBattery *self = OSDynamicCast(Tb520fuBattery, owner);
        if (!self || !self->wasUp) return;
        self->bm.pending = 1;
        self->pump();
        sender->setTimeoutMS(kRefreshMs);
    }

public:
    bool startBattery() {
        loop = IOWorkLoop::workLoop();
        ringLock = IOSimpleLockAlloc();
        inbox = IOInterruptEventSource::interruptEventSource(this, &Tb520fuBattery::inboxAction);
        request = IOTimerEventSource::timerEventSource(this, &Tb520fuBattery::requestAction);
        refresh = IOTimerEventSource::timerEventSource(this, &Tb520fuBattery::refreshAction);
        if (loop && ringLock && inbox && request && refresh &&
            loop->addEventSource(inbox) == kIOReturnSuccess &&
            loop->addEventSource(request) == kIOReturnSuccess &&
            loop->addEventSource(refresh) == kIOReturnSuccess) {
            const Tb710fuPowerLinkClient client = {&Tb520fuBattery::linkState, &Tb520fuBattery::linkReceive};
            link = tb710fu_power_link_acquire(kChannel, kMessage, 4, &client, this);
            if (link) return true;
        }
        if (loop) {
            if (inbox) loop->removeEventSource(inbox);
            if (request) loop->removeEventSource(request);
            if (refresh) loop->removeEventSource(refresh);
        }
        OSSafeReleaseNULL(inbox);
        OSSafeReleaseNULL(request);
        OSSafeReleaseNULL(refresh);
        OSSafeReleaseNULL(loop);
        if (ringLock) IOSimpleLockFree(ringLock);
        return false;
    }
};
OSDefineMetaClassAndStructors(Tb520fuBattery, IOPMPowerSource)

extern "C" void tb520fu_battery_start(void)
{
    Tb520fuBattery *battery = OSTypeAlloc(Tb520fuBattery);
    IOService *platform = IOService::getPlatform();
    const bool attached = battery && battery->init() && platform && battery->attach(platform);
    if (!attached || !battery->startBattery()) {
        if (attached) battery->detach(platform);
        printf("TB520FU battery: unable to attach PMIC GLINK client\n");
    }
    if (battery) battery->release();
}
