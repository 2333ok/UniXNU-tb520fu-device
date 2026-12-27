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
#include "ChargeTrace.h"
#include "GlinkTrace.h"
#include "PdProbe.h"
#include <libkern/libkern.h>
#include "ArmCpuSleep.h"

extern "C" {
int tb710fu_adsp_has_fatal(void);
extern volatile struct armcpu_sleep_stats armcpu_sleep_stats;
void tb520fu_otg_ucsi_update(int connected, int usb, int partner, uint32_t status) __attribute__((weak_import));
void tb520fu_smc_update(bool present, bool external, int32_t voltage_mv);
}

namespace lp = lapis_power;
lp::Trace lapis_power::trace = {};

namespace {
constexpr uint32_t kRequestMs = 2000, kRefreshMs = 15000, kRing = 16, kMessage = 560;
static_assert(kMessage >= QCOM_UCSI_MAX_MESSAGE, "GLINK intents must hold UCSI 2.x");

}

// A diagnostic hint only. Invalidate on new traffic or an outstanding request.
static uint64_t disconnectedTick;
extern "C" uint64_t lapis_take_disconnected_tick(void) {
    return __atomic_exchange_n(&disconnectedTick, 0, __ATOMIC_ACQ_REL);
}
static void forgetDisconnected() {
    __atomic_store_n(&disconnectedTick, 0, __ATOMIC_RELEASE);
}

class Tb520fuBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(Tb520fuBattery)
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *request = nullptr, *refresh = nullptr, *ucsiTimer = nullptr;
    IOInterruptEventSource *inbox = nullptr;
    IOSimpleLock *ringLock = nullptr;
    struct {uint32_t length; uint8_t data[kMessage];} ring[kRing];
    uint32_t ringHead = 0, ringCount = 0;
    volatile uint32_t channelUp = 0, channelChanged = 0, channelLost = 0;
    bool wasUp = false, published = false;
    lp::History history = {};
    lp::Connector connector = {};
    Battmgr bm = {};
    QcomUcsi ucsi = {};
    lp::PdProbe pd = {};
    lp::PdEvents pdEvents = {};
    bool pdDue = false, pdWanted = false, pdOnline = false;
    uint32_t pdSequence = 0;
    uint32_t ucsiPending = 0;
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
            const uint64_t now = lp::ticks();
            lp::trace.hit(lp::LinkDown, now);
            if (self->ringCount) lp::trace.hit(lp::RingDrop, now, self->ringCount);
            self->ringHead = self->ringCount = 0;
            IOSimpleLockUnlock(self->ringLock);
            __atomic_store_n(&self->channelLost, 1u, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&self->channelUp, up ? 1u : 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&self->channelChanged, 1u, __ATOMIC_RELEASE);
        forgetDisconnected();
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }
    static void linkReceive(void *context, const uint8_t *data, uint32_t length) {
        Tb520fuBattery *self = static_cast<Tb520fuBattery *>(context);
        if (length < 12) return;
        const uint32_t owner = le32(data);
        if (owner != BmOwner && owner != QCOM_UCSI_OWNER) return;
        IOSimpleLockLock(self->ringLock);
        const uint64_t now = lp::ticks();
        forgetDisconnected();
        lp::receive(lp::trace, owner, data, length, now);
        if (self->ringCount < kRing && length <= kMessage) {
            auto &slot = self->ring[(self->ringHead + self->ringCount) % kRing];
            memcpy(slot.data, data, length);
            slot.length = length;
            self->ringCount++;
        } else lp::trace.hit(lp::RingDrop, now);
        IOSimpleLockUnlock(self->ringLock);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }

    void pdEvent(const char *source, uint64_t tick, uint32_t status, uint32_t rdo) {
        char key[32], text[192];
        snprintf(key, sizeof key, "LapisPdEvent%02u", pdSequence % 16);
        ++pdSequence;
        if (source) {
            snprintf(text, sizeof text, "seq=%u entry=%u tick=%llu %s status=%08x rdo=%08x",
                     pdSequence, lp::trace.entry, (unsigned long long)tick, source, status, rdo);
        } else {
            const auto &r = history.last;
            snprintf(text, sizeof text, "seq=%u entry=%u tick=%llu cycle=%u valid=%x usbUV=%u usbUA=%d temp=%d limit=%u",
                     pdSequence, r.entry, (unsigned long long)tick, r.cycle, r.valid,
                     r.usbVoltage, (int32_t)r.usbCurrent, (int32_t)r.temperature, r.limit);
        }
        setProperty(key, text);
    }
    void clearPd(const char *reason) {
        pd.cancelled = true;
        removeProperty("LapisPdSources");
        removeProperty("LapisPdRequest");
        setProperty("LapisPdState", reason);
    }
    void reportPd() {
        static const char *const results[] = {"empty", "reading", "non-pd-sink", "no-pdo-support",
                                               "rejected", "malformed", "changed", "complete"};
        char text[512];
        if (pd.result == lp::PdProbe::Complete) {
            unsigned used = 0;
            for (unsigned i = 0; i < pd.count; ++i) {
                const auto obj = lp::PdSupply::parse(pd.objects[i]);
                const char *kind = obj.kind == lp::PdSupply::Fixed ? "fixed" :
                                   obj.kind == lp::PdSupply::Pps ? "pps" : "raw";
                int n = snprintf(text + used, sizeof text - used, "%u:%08x %s %u-%umV %umA ",
                                 i+1, pd.objects[i], kind, obj.minMv, obj.maxMv, obj.ma);
                if (n < 0 || (unsigned)n >= sizeof text - used) break;
                used += n;
            }
            if (used) setProperty("LapisPdSources", text);
            uint32_t mv, ma;
            if (pd.decoded(mv, ma)) {
                snprintf(text, sizeof text, "object=%u requestMV=%u requestMA=%u", pd.rdo >> 28, mv, ma);
                setProperty("LapisPdRequest", text);
            }
        }
        snprintf(text, sizeof text, "%s entry=%u tick=%llu features=%04x status=%08x rdo=%08x count=%u",
                 results[pd.result], pd.entry, (unsigned long long)pd.tick, (unsigned)ucsi.features,
                 pd.status, pd.rdo, pd.result == lp::PdProbe::Complete ? pd.count : 0u);
        setProperty("LapisPdState", text);
    }
    void tryPd() {
        if (!pdWanted || !pdOnline || !wasUp || ucsiPending || tb710fu_adsp_has_fatal() ||
            !__atomic_load_n(&channelUp, __ATOMIC_ACQUIRE)) return;
        uint8_t out[QCOM_UCSI_MAX_MESSAGE];
        if (ucsi.state != kUcsiReady || ucsi.polling || ucsi.change_pending) return;
        clearPd("reading");
        const uint32_t n = pd.begin(ucsi, lp::trace.entry, out);
        pdWanted = false;
        sendUcsi(out, n);
    }
    void reportUcsi() {
        if (ucsi.state == kUcsiFailed) clearPd("ucsi-failed");
        setProperty("Tb520fuUcsiState", static_cast<uint64_t>(ucsi.state), 32);
        setProperty("Tb520fuUcsiVersion", ucsi.version, 32);
        setProperty("Tb520fuUcsiStatusValid", ucsi.status_valid ? kOSBooleanTrue : kOSBooleanFalse);
        setProperty("Tb520fuUcsiStatus", ucsi.status_valid ? ucsi.status : 0, 32);
        setProperty("Tb520fuUcsiRDO", ucsi.status_valid ? ucsi.rdo : 0, 32);
    }
    void sendUcsi(const uint8_t *data, uint32_t length) {
        if (length) forgetDisconnected();
        if (length && !tb710fu_power_link_send(link, data, length)) {
            ucsiPending = ucsi_get32(data + 8);
            ucsiTimer->setTimeoutMS(5000);
        } else if (length) {
            ucsi.state = kUcsiFailed;
            ucsi.status_valid = 0;
        } else if (ucsi.polling && ucsi.state != kUcsiFailed) {
            ucsiTimer->setTimeoutMS(kUcsiPollMs);
        }
        reportUcsi();
    }
    void receiveUcsi(const uint8_t *data, uint32_t length) {
        if (!wasUp || length < 12 || ucsi.state == kUcsiFailed) return;
        const uint32_t opcode = ucsi_get32(data + 8);
        if (opcode == kUcsiOpNotify) {
            if (ucsiPending || ucsi.polling || ucsi.state != kUcsiReady) {
                lp::trace.hit(lp::UcsiBusy, lp::ticks());
                return;
            }
        } else {
            if (!ucsiPending || opcode != ucsiPending) return;
            if (opcode == kUcsiOpRead && length != 64 && length != QCOM_UCSI_MAX_MESSAGE) return;
            if (opcode == kUcsiOpWrite && length != 16) return;
            ucsiTimer->cancelTimeout();
            ucsiPending = 0;
            if (ucsi_get32(data + length - 4)) {
                ucsi.state = kUcsiFailed;
                ucsi.status_valid = 0;
                reportUcsi();
                return;
            }
        }
        uint8_t out[QCOM_UCSI_MAX_MESSAGE];
        const uint64_t now = lp::ticks();
        if (ucsi.state == kUcsiDiagnostic) {
            const uint64_t prior = pd.tick;
            const uint32_t n = pd.reply(ucsi, data, length, lp::trace.entry, now, out);
            if (!pd.cancelled && pd.tick != prior && pdEvents.status(pd.entry, pd.rdo))
                pdEvent("probe", now, pd.status, pd.rdo);
            if (!pd.cancelled && pd.step == lp::PdProbe::Idle) reportPd();
            sendUcsi(out, n);
            return;
        }
        const uint32_t changes = ucsi.changes;
        const bool firstStatus = !ucsi.status_valid;
        const uint32_t reads = ucsi.status_reads;
        const int connected = ucsi.connected;
        const uint32_t n = ucsi_receive(&ucsi, data, length, out);
        if (reads != ucsi.status_reads) {
            clearPd("connector-update");
            if (pdEvents.status(lp::trace.entry, ucsi.rdo))
                pdEvent("native", now, ucsi.status, ucsi.rdo);
            pdDue = lp::PdProbe::sink(ucsi.status);
        }
        connector.observe(lp::trace, ucsi, opcode == kUcsiOpRead, reads, !firstStatus, connected, now);
        if (ucsi.changes != changes) lp::trace.hit(lp::ChangeAck, now);
        sendUcsi(out, n);
        if (ucsi.status_valid && tb520fu_otg_ucsi_update) {
            tb520fu_otg_ucsi_update(ucsi.connected, ucsi.usb, ucsi.partner, ucsi.status);
        }
        if (ucsi.changes != changes || (firstStatus && ucsi.status_valid)) {
            bm.pending = 1;
            pump();
        }
    }
    static void ucsiAction(OSObject *owner, IOTimerEventSource *) {
        Tb520fuBattery *self = OSDynamicCast(Tb520fuBattery, owner);
        if (!self || !self->wasUp) return;
        if (self->ucsiPending) {
            lp::trace.hit(lp::Timeout, lp::ticks());
            self->ucsiPending = 0;
            self->ucsi.state = kUcsiFailed;
            self->ucsi.status_valid = 0;
        }
        uint8_t out[QCOM_UCSI_MAX_MESSAGE];
        const uint32_t n = self->ucsi.state == kUcsiFailed ? 0 : ucsi_tick(&self->ucsi, out);
        if (self->ucsi.state == kUcsiFailed) self->ucsi.status_valid = 0;
        self->sendUcsi(out, n);
    }

    void pump() {
        if (!wasUp || !link || tb710fu_adsp_has_fatal()) return;
        uint8_t out[24];
        if (!bmNext(&bm, out)) return;
        forgetDisconnected();
        // A refused send gets the same bounded timeout as a lost reply.
        if (!bm.cursor) history.begin(lp::trace, lp::ticks());
        tb710fu_power_link_send(link, out, sizeof out);
        request->setTimeoutMS(kRequestMs);
    }
    void flag(const char *key, bool value) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        if (symbol) setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
        OSSafeReleaseNULL(symbol);
    }
    void reportCounters() {
        setProperty("LapisBatteryErrors", bm.errors, 32);
        setProperty("LapisBatteryTimeouts", bm.timeouts, 32);
        setProperty("LapisBatteryCycle", bm.cycles, 32);
    }
    void reportTelemetry(bool valid) {
        // Do not turn a lost transport into a fabricated empty or unplugged
        // battery. IOPMPowerSource and SMC keep the last good sample.
        if (!valid) {
            setProperty("LapisBatteryTelemetryValid", kOSBooleanFalse);
            removeProperty("LapisCapacityHundredths");
            removeProperty("LapisBatteryStatus");
            previous = {};
            history.last = {};
            pdEvents = {};
            pdWanted = pdOnline = false;
            clearPd("telemetry-invalid");
        }
        setProperty("LapisBatteryLinkUp", wasUp ? kOSBooleanTrue : kOSBooleanFalse);
        setProperty("LapisAdspFailed", tb710fu_adsp_has_fatal() ? kOSBooleanTrue : kOSBooleanFalse);
        for (unsigned i = BmVoltage; i < BmFields; ++i) {
            if (valid && (bm.valid & (1u << i))) setProperty(meterName(i), bm.value[i], 32);
            else removeProperty(meterName(i));
        }
        reportCounters();
        reportTrace();
        if (valid) setProperty("LapisBatteryTelemetryValid", kOSBooleanTrue);
    }
    static const char *meterName(unsigned field) {
        // Preserve wire bits, including signed currents and firmware sentinels.
        // No PD, power or charging decisions are inferred from these values.
        static const char *const names[] = {
            "LapisVoltageUV", "LapisCurrentRaw", "LapisChargeCounterUAH", "LapisFullUAH",
            "LapisBatteryTempRaw", "LapisChargeType", "LapisChargeControlLimitUA",
            "LapisChargeControlMaxUA", "LapisUsbType", "LapisUsbAdapterType",
            "LapisUsbVoltageUV", "LapisUsbCurrentRaw", "LapisUsbCurrentMaxUA", "LapisUsbInputLimitUA"
        };
        static_assert(sizeof(names) / sizeof(names[0]) == BmFields - BmVoltage, "battery property names");
        static_assert(sizeof(bmProperty) / sizeof(bmProperty[0]) == BmFields && BmFields <= 32,
                      "battery property table and validity mask");
        return names[field - BmVoltage];
    }
    // Only publish from the normal battery work loop. No extra GLINK requests.
    void reportReading(const char *key, const lp::Reading &r) {
        if (!r.tick) { removeProperty(key); return; }
        char text[384];
        snprintf(text, sizeof text, "entry=%u tick=%llu start=%llu cycle=%u valid=%x temp=%d limit=%u max=%u "
                 "uv=%u ua=%d usbUV=%u usbUA=%d icl=%u external=%u status=%08x rdo=%08x",
                 r.entry, (unsigned long long)r.tick, (unsigned long long)r.started, r.cycle, r.valid, (int32_t)r.temperature,
                 r.limit, r.maximum, r.voltage, (int32_t)r.current, r.usbVoltage, (int32_t)r.usbCurrent,
                 r.usbLimit, r.external, r.status, r.rdo);
        setProperty(key, text);
    }
    void reportGlink(const char *key, const lp::GlinkSnapshot &s) {
        if (!s.tick) { removeProperty(key); return; }
        char text[448];
        snprintf(text, sizeof text, "entry=%u tick=%llu ipccPending=%d valid=%u head=%u tail=%u len=%u bytes=%u "
                 "scanned=%u frames=%u complete=%u moved=%u dropped=%u pmic=%u rcid=%u slots=%u "
                 "advertised=%x busy=%x partial=%x queued=%x failed=%x occupied=%u requests=%u",
                 lp::trace.entry, (unsigned long long)s.tick, s.pending, (unsigned)s.valid,
                 s.head, s.tail, s.length, s.bytes, s.scanned, s.frames, (unsigned)s.complete,
                 (unsigned)s.moved, s.dropped, (unsigned)s.online, (unsigned)s.rcid, s.slots,
                 s.advertised, s.busy, s.partial, s.queued, s.failed, s.occupied(), s.requests);
        setProperty(key, text);
    }
    void reportDone(const char *key, const lp::FirstDone &d) {
        if (!lp::transport.restore.tick) { removeProperty(key); return; }
        const uint64_t tick = __atomic_load_n(&d.tick, __ATOMIC_ACQUIRE);
        char text[192];
        snprintf(text, sizeof text, "entry=%u tick=%llu lcid=%u rcid=%u intent=%u reuse=%u priorFailures=%u",
                 lp::trace.entry, (unsigned long long)tick, tick ? (unsigned)d.lcid : 0u,
                 tick ? (unsigned)d.rcid : 0u, tick ? d.intent : 0u, tick ? d.reuse : 0u,
                 __atomic_load_n(&d.failures, __ATOMIC_RELAXED));
        setProperty(key, text);
    }
    void reportSleepUsb() {
        const auto &t = lp::transport;
        const auto &u = t.sleepUsb;
        const char *key = "LapisTraceSleepUsb";
        if (!t.restore.tick) { removeProperty(key); return; }
        char text[384];
        snprintf(text, sizeof text, "entry=%u offline=%u stop=%u polls=%u scans=%u moved=%u "
                 "usb=%llu ucsi=%llu full=%llu request=%llu last=%llu",
                 lp::trace.entry, (unsigned)u.offline, (unsigned)u.stop, u.polls, u.scans, u.moved,
                 (unsigned long long)u.usb, (unsigned long long)u.ucsi, (unsigned long long)u.full,
                 (unsigned long long)u.request, (unsigned long long)u.last);
        setProperty(key, text);
    }
    void reportTrace() {
        reportSleepUsb();
        reportGlink("LapisTraceGlinkBefore", lp::transport.before);
        reportGlink("LapisTraceGlinkRestore", lp::transport.restore);
        reportDone("LapisTraceFirstRxDone", lp::transport.any);
        reportDone("LapisTraceFirstPmicRxDone", lp::transport.pmic);
        const auto &t = lp::trace;
        char text[256];
        static const char *const keys[] = {
            "LapisTraceIpcc", "LapisTraceLpassGlink", "LapisTracePmicRx", "LapisTraceRingDrop",
            "LapisTraceLinkDown", "LapisTraceBatteryNotify", "LapisTraceUsbNotify",
            "LapisTraceRefresh", "LapisTraceUcsiNotify",
            "LapisTraceUcsiBusy", "LapisTraceConnectorCci", "LapisTraceStatus", "LapisTraceAttach",
            "LapisTraceDetach", "LapisTraceChangeAck", "LapisTraceUcsiTimeout", "LapisTraceStartGet",
            "LapisTraceCrossSleep", "LapisTraceSample"
        };
        static_assert(sizeof(keys)/sizeof(keys[0]) == lp::EventCount, "event labels");
        for (unsigned i = 0; i < lp::EventCount; ++i) {
            const auto &c = t.events[i];
            snprintf(text, sizeof text, "entry=%u pre=%u restore=%u total=%u first=%llu last=%llu",
                     t.entry, c.before, c.restored, __atomic_load_n(&c.total, __ATOMIC_RELAXED),
                     (unsigned long long)__atomic_load_n(&c.first, __ATOMIC_RELAXED),
                     (unsigned long long)__atomic_load_n(&c.last, __ATOMIC_RELAXED));
            setProperty(keys[i], text);
        }
        snprintf(text, sizeof text, "entry=%u sleep=%llu wake=%llu changes=%u cci=%08x",
                 t.entry, (unsigned long long)t.sleep, (unsigned long long)t.wake, history.changes, ucsi.cci);
        setProperty("LapisTraceWindow", text);
        if (connector.entry && connector.entry == t.entry) {
            snprintf(text, sizeof text, "entry=%u tick=%llu cci=%08x status=%08x rdo=%08x",
                     connector.entry, (unsigned long long)connector.tick, connector.cci, connector.status, connector.rdo);
            setProperty("LapisTraceFirstStatus", text);
        } else removeProperty("LapisTraceFirstStatus");
    }
    void recordSample() {
        const uint64_t now = lp::ticks();
        const uint32_t entry = lp::trace.entry;
        if (!history.complete(lp::trace, now)) return;
        const bool first = entry && history.after.entry != entry;
        if (history.record(bm, ucsi, entry, now)) {
            char key[32];
            snprintf(key, sizeof key, "LapisTraceChange%02u", (history.changes - 1) % 16);
            reportReading(key, history.last);
        }
        const auto &r = history.last;
        if ((r.valid & (1u << BmUsbOnline)) && !r.external && ucsi.status_valid &&
            !ucsi.connected && ucsi.state == kUcsiReady && !ucsiPending && !ucsi.polling &&
            !ucsi.change_pending && !bm.pending && !bm.inFlight) {
            IOSimpleLockLock(ringLock);
            if (!ringCount && !__atomic_load_n(&channelChanged, __ATOMIC_ACQUIRE) &&
                __atomic_load_n(&channelUp, __ATOMIC_ACQUIRE))
                __atomic_store_n(&disconnectedTick, now, __ATOMIC_RELEASE);
            IOSimpleLockUnlock(ringLock);
        }
        if (!(r.valid & (1u << BmUsbVoltage))) pdEvents.haveUv = false;
        else if (pdEvents.voltage(entry, r.usbVoltage)) pdEvent(nullptr, now, 0, 0);
        if (!r.external) {
            if (pdOnline || first) clearPd("offline");
            pdWanted = false;
        } else if (!pdOnline || first || pdDue) {
            if (first) clearPd("wake");
            pdWanted = true;
        }
        pdOnline = r.external;
        pdDue = false;
        if (first) {
            reportReading("LapisTraceBefore", history.before);
            reportReading("LapisTraceAfter", history.after);
        }
    }
    void publish(const BatterySample &s) {
        recordSample();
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
        reportTelemetry(true);
        const int32_t mv = (bm.valid & (1u << BmVoltage)) ? static_cast<int32_t>(bm.value[BmVoltage] / 1000u) : 0;
        tb520fu_smc_update(true, s.external, mv);
        updateStatus();
        if (!published) {
            published = true;
            registerService();
            printf("TB520FU battery: %u%% external=%d charging=%d\n", s.percent, s.external, s.charging);
        }
    }
    void handle(int result) {
        if (result == BmAnswer || result == BmCycleDone) request->cancelTimeout();
        BatterySample sample = {};
        const bool online = wasUp && __atomic_load_n(&channelUp, __ATOMIC_ACQUIRE) &&
                            !tb710fu_adsp_has_fatal();
        const int action = bmTelemetry(&bm, result, online, &sample);
        if (action == BmPublish) publish(sample);
        else if (action == BmInvalidate) reportTelemetry(false);
        else if (action == BmDropOptional) {
            removeProperty(meterName(bm.cursor - 1));
            reportCounters();
        }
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
                self->ucsiTimer->cancelTimeout();
                self->ucsiPending = 0;
                self->ucsi = {};
                self->pd = {};
                self->reportUcsi();
                bmDisconnect(&self->bm);
                self->wasUp = false;
                self->reportTelemetry(false);
            }
            if (up && !self->wasUp && !tb710fu_adsp_has_fatal()) {
                self->wasUp = true;
                self->reportTelemetry(false);
                uint8_t enable[28];
                bmSubscribe(enable);
                tb710fu_power_link_send(self->link, enable, sizeof enable);
                self->bm.pending = 1;
                self->pump();
                uint8_t ucsiOut[QCOM_UCSI_MAX_MESSAGE];
                self->sendUcsi(ucsiOut, ucsi_start(&self->ucsi, ucsiOut));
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
            if (!self->wasUp) continue;
            if (length >= 12 && ucsi_get32(data) == QCOM_UCSI_OWNER) {
                self->receiveUcsi(data, length);
                continue;
            }
            self->handle(bmReceive(&self->bm, data, length));
        }
        self->tryPd();
    }
    static void requestAction(OSObject *owner, IOTimerEventSource *) {
        Tb520fuBattery *self = OSDynamicCast(Tb520fuBattery, owner);
        if (self && self->wasUp) self->handle(bmTimeout(&self->bm));
    }
    static void refreshAction(OSObject *owner, IOTimerEventSource *sender) {
        Tb520fuBattery *self = OSDynamicCast(Tb520fuBattery, owner);
        if (!self || !self->wasUp) return;
        self->pdDue = true;
        lp::trace.hit(lp::Refresh, lp::ticks());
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
        ucsiTimer = IOTimerEventSource::timerEventSource(this, &Tb520fuBattery::ucsiAction);
        if (loop && ringLock && inbox && request && refresh && ucsiTimer &&
            loop->addEventSource(inbox) == kIOReturnSuccess &&
            loop->addEventSource(request) == kIOReturnSuccess &&
            loop->addEventSource(refresh) == kIOReturnSuccess &&
            loop->addEventSource(ucsiTimer) == kIOReturnSuccess) {
            const Tb710fuPowerLinkClient client = {&Tb520fuBattery::linkState, &Tb520fuBattery::linkReceive};
            link = tb710fu_power_link_acquire(lp::pmicChannel, kMessage, 4, &client, this);
            if (link) return true;
        }
        if (loop) {
            if (inbox) loop->removeEventSource(inbox);
            if (request) loop->removeEventSource(request);
            if (refresh) loop->removeEventSource(refresh);
            if (ucsiTimer) loop->removeEventSource(ucsiTimer);
        }
        OSSafeReleaseNULL(inbox);
        OSSafeReleaseNULL(request);
        OSSafeReleaseNULL(refresh);
        OSSafeReleaseNULL(ucsiTimer);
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
