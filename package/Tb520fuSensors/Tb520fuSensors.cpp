// SPDX-License-Identifier: BSD-2-Clause-Patent
// Lenovo TB520FU (lapis, SM8650) ADSP Sensor PD & Hall / IMU / ALS Driver
//
// Brings up Qualcomm ADSP Sensor PD over existing Adsp.cpp GLINK transport:
//   1. FastRPC reverse file server on "fastrpcglink-apps-dsp" serving TB520FU's
//      SSCPACK1 sensor registry/config pack (pre-inflated from NGPUADD2 before
//      kern_exec releases GpuAddon, or loaded from VFS fallback).
//   2. Apps SMMU (0x15000000) Stage-1 bypass for lapis compute-cb10 streams
//      {0x1003, 0x1083, 0x1043, 0x1063} (live.dts line 36394) serialized by
//      lapis_apps_smmu_lock() + 8 MiB arena in unused cdsp_region@9ca00000.
//   3. QRTR v1 router on "IPCRTR" serving QCOM_SERVLOC_SERVICE (0x40, inst 0x101)
//      and connecting to QMI service 400 (0x190, SNS_CLIENT_SVC).
//   4. Discovers & subscribes to "ambient_light" (on-change), "accel" (20 Hz),
//      "gravity" (10 Hz), "hall" (BU52053NVX on-change), and optional "gyro"
//      (20 Hz, tb520fu-gyro=1). Pauses streaming subscriptions when panel sleeps.
//   5. Read-only TLMM monitor for hall_detect@0 GPIOs 177 (0xb1) & 182 (0xb6).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" {
#include "QcomQrtr.h"
#include "SensorsPack.h"
#include "SensorsPb.h"
#include "SensorsRpc.h"
#include "SensorsSsc.h"
#include "Tb710fuAddon.h"
#include "Tb710fuPowerLink.h"
#include "Tb520fuSensors.h"
int     native_ram_block_gpu_addon(const uint8_t **data, uint64_t *bytes) __attribute__((weak_import));
int     tb710fu_adsp_is_ready(void) __attribute__((weak_import));
int     tb710fu_adsp_has_fatal(void) __attribute__((weak_import));
IOLock *lapis_apps_smmu_lock(void) __attribute__((weak_import));
int     lapis_backlight_is_off(void) __attribute__((weak_import));
}
#include "SmmuStream.h"

namespace {

constexpr uint64_t kSmmuBase      = 0x15000000ULL;
constexpr uint64_t kSmmuSize      = 0x00100000ULL;
constexpr uint64_t kArenaPa       = 0x9ca00000ULL; // live.dts cdsp_region@9ca00000 (20 MiB no-map)
constexpr uint32_t kContextBank   = 3u;
constexpr uint16_t kSensorSids[4] = {0x1003u, 0x1083u, 0x1043u, 0x1063u}; // live.dts compute_cb10

constexpr uint64_t kTlmmBase      = 0x0f100000ULL;
constexpr uint32_t kHallGpio1     = 177u; // live.dts hall_detect@0 hall,gpio_irq1 = 0xb1
constexpr uint32_t kHallGpio2     = 182u; // live.dts hall_detect@0 hall,gpio_irq2 = 0xb6

constexpr uint32_t kQrtrLocalNode   = 1u;
constexpr uint32_t kQrtrLocatorPort = 1u;
constexpr uint32_t kQrtrSscPort     = 10u;

constexpr uint32_t kEvRpcLink = 1u << 0;
constexpr uint32_t kEvRpcRx   = 1u << 1;
constexpr uint32_t kEvQrtrRx  = 1u << 0;
constexpr uint32_t kEvQrtrUp  = 1u << 1;

constexpr char kPackFallbackPath[] = "/private/var/firmware/qcom/sm8650/lenovo/tb520fu/sensors.pack";
constexpr uint64_t kMaxPackBytes   = 8u * 1024u * 1024u;

static const char *const kAudioSvc[] = {"avs/audio", nullptr};
static const char *const kGpsSvc[]   = {"gps/gps_service", nullptr};
static const QcomPdDomain kDomains[] = {
    {"msm/adsp/audio_pd",   74u, kAudioSvc},
    {"msm/adsp/root_pd",    74u, nullptr},
    {"msm/adsp/charger_pd", 74u, nullptr},
    {"msm/adsp/sensor_pd",  74u, nullptr},
    {"msm/cdsp/root_pd",    76u, nullptr},
    {"msm/modem/root_pd",  180u, kGpsSvc},
};

struct QrtrPkt {
    uint32_t len;
    uint8_t  data[1200];
};
constexpr unsigned kQrtrRingSlots = 64u;
constexpr uint32_t kAccelRate20HzBits = 0x41a00000u; // 20.0f Hz
constexpr uint32_t kGravRate10HzBits  = 0x41200000u; // 10.0f Hz

struct SensorsState {
    uint32_t started = 0;
    // Pack image pre-inflated from NGPUADD2 or loaded from VFS
    uint8_t *packBuf = nullptr;
    uint64_t packSize = 0;
    volatile int32_t packState = -1; // -1 not ready, 0 ok, 1 absent, 2 error
    bool     packFromAddon = false;
    // FastRPC side
    Tb710fuPowerLink *rpcLink = nullptr;
    SsrCore *rpcCore = nullptr;
    IOMemoryMap *arenaMap = nullptr;
    uint8_t *arena = nullptr;
    uint8_t *bounce = nullptr;
    uint8_t *shadow = nullptr;
    volatile uint32_t rpcEvents = 0;
    volatile uint32_t rpcLinkUp = 0;
    uint32_t smmuOkMask = 0;
    char     smmuErr[64]{};
    // QRTR + SSC side
    Tb710fuPowerLink *qrtrLink = nullptr;
    QcomQrtr qrtr{};
    volatile uint32_t qrtrEvents = 0;
    volatile uint32_t qrtrLinkUp = 0;
    volatile uint32_t qrtrRingHead = 0;
    volatile uint32_t qrtrRingTail = 0;
    uint32_t qrtrDropped = 0;
    QrtrPkt *qrtrRing = nullptr;
    uint32_t servlocReqs = 0;
    uint32_t servlocAns = 0;
    // SNS service 400
    bool     snsUp = false;
    uint32_t snsNode = 0;
    uint32_t snsPort = 0;
    uint16_t qmiTxn = 1;
    // Ambient light (on-change)
    bool     alsSuidSent = false;
    bool     alsSuidFound = false;
    SscSuid  alsSuid{};
    bool     alsSubSent = false;
    bool     alsSubAcked = false;
    uint64_t alsLastReqMs = 0;
    uint32_t alsEvents = 0;
    uint32_t alsLastRawBits = 0;
    volatile int32_t alsLastMlux = -1;
    uint32_t alsLastStatus = 0;
    // Accelerometer ("accel", 20 Hz)
    bool     accelSuidSent = false;
    bool     accelSuidFound = false;
    SscSuid  accelSuid{};
    bool     accelSubSent = false;
    uint64_t accelLastReqMs = 0;
    uint32_t accelEvents = 0;
    volatile int32_t accelMms2[3] = {0, 0, 0};
    volatile uint32_t accelValid = 0;
    // Gravity ("gravity", 10 Hz)
    bool     gravSuidSent = false;
    bool     gravSuidFound = false;
    SscSuid  gravSuid{};
    bool     gravSubSent = false;
    uint64_t gravLastReqMs = 0;
    uint32_t gravEvents = 0;
    volatile int32_t gravMms2[3] = {0, 0, 0};
    volatile uint32_t gravValid = 0;
    // Gyroscope ("gyro", 20 Hz; opt-in via tb520fu-gyro=1)
    bool     gyroEnabled = false;
    bool     gyroSuidSent = false;
    bool     gyroSuidFound = false;
    SscSuid  gyroSuid{};
    bool     gyroSubSent = false;
    uint64_t gyroLastReqMs = 0;
    uint32_t gyroEvents = 0;
    volatile int32_t gyroMrads[3] = {0, 0, 0};
    volatile uint32_t gyroValid = 0;
    // Hall sensor ("hall", BU52053NVX on-change) + read-only TLMM hall_detect@0 GPIOs 177/182
    bool     hallSuidSent = false;
    bool     hallSuidFound = false;
    SscSuid  hallSuid{};
    bool     hallSubSent = false;
    uint64_t hallLastReqMs = 0;
    uint32_t hallEvents = 0;
    volatile int32_t hallSscState = -1;
    IOMemoryMap *hallGpio1Map = nullptr;
    IOMemoryMap *hallGpio2Map = nullptr;
    volatile uint32_t hallGpioMask = 0;
    // Power / orientation
    bool     screenPaused = false;
    volatile int32_t orientationDeg = -1;
    uint32_t qmiTx = 0;
    uint32_t qmiRxResp = 0;
    uint32_t qmiRxInd = 0;
    char     lastNote[128]{};
};

static SensorsState gSens;

static inline void dsb() { __asm__ volatile("dsb sy" ::: "memory"); }

static uint64_t nowMs()
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

static void wakeVar(volatile uint32_t *var, uint32_t bits)
{
    __atomic_fetch_or(var, bits, __ATOMIC_RELEASE);
    thread_wakeup((event_t)var);
}

static uint32_t waitVar(volatile uint32_t *var, uint32_t ms)
{
    uint32_t bits = __atomic_exchange_n(var, 0u, __ATOMIC_ACQ_REL);
    if (bits) return bits;
    assert_wait_timeout((event_t)var, THREAD_UNINT, ms, kMillisecondScale);
    bits = __atomic_exchange_n(var, 0u, __ATOMIC_ACQ_REL);
    if (bits) {
        clear_wait(current_thread(), THREAD_AWAKENED);
        return bits;
    }
    thread_block(THREAD_CONTINUE_NULL);
    return __atomic_exchange_n(var, 0u, __ATOMIC_ACQ_REL);
}

static bool floatBitsToMilliLux(uint32_t bits, uint32_t *outMlux)
{
    const uint32_t sign = bits >> 31;
    const uint32_t exp  = (bits >> 23) & 0xffu;
    const uint32_t frac = bits & 0x7fffffu;
    if (exp == 0xffu) return false;
    if (sign) {
        if (exp == 0u && frac == 0u) { *outMlux = 0u; return true; }
        return false;
    }
    if (exp == 0u) { *outMlux = 0u; return true; }
    const int e = (int)exp - 127;
    if (e < -12) { *outMlux = 0u; return true; }
    if (e >= 17) { *outMlux = 100000000u; return true; }
    const uint64_t sig = (UINT64_C(1) << 23) | frac;
    const uint64_t scaled = sig * 1000ULL;
    const int shift = 23 - e;
    uint64_t mlux = (shift >= 0) ? ((scaled + (UINT64_C(1) << (shift - 1))) >> shift)
                                 : (scaled << (-shift));
    if (mlux > 100000000ULL) mlux = 100000000ULL;
    *outMlux = (uint32_t)mlux;
    return true;
}

static bool floatBitsToMilli(uint32_t bits, int32_t *outMilli)
{
    const uint32_t sign = bits >> 31;
    const uint32_t exp  = (bits >> 23) & 0xffu;
    const uint32_t frac = bits & 0x7fffffu;
    if (exp == 0xffu) return false;
    if (exp == 0u) { *outMilli = 0; return true; }
    const int e = (int)exp - 127;
    if (e < -12) { *outMilli = 0; return true; }
    if (e >= 20) { *outMilli = sign ? -1000000 : 1000000; return true; }
    const uint64_t sig = (UINT64_C(1) << 23) | frac;
    const uint64_t scaled = sig * 1000ULL;
    const int shift = 23 - e;
    uint64_t mag = (shift >= 0) ? ((scaled + (UINT64_C(1) << (shift - 1))) >> shift)
                                : (scaled << (-shift));
    if (mag > 1000000ULL) mag = 1000000ULL;
    *outMilli = sign ? -(int32_t)mag : (int32_t)mag;
    return true;
}

static void updateOrientationFromVector(int32_t x, int32_t y)
{
    const int32_t ax = x < 0 ? -x : x;
    const int32_t ay = y < 0 ? -y : y;
    int32_t deg = __atomic_load_n(&gSens.orientationDeg, __ATOMIC_RELAXED);
    if (ax > 6500 && ay < 4500) {
        deg = (x > 0) ? 90 : 270;
    } else if (ay > 6500 && ax < 4500) {
        deg = (y > 0) ? 0 : 180;
    } else if (deg < 0) {
        deg = 0;
    }
    __atomic_store_n(&gSens.orientationDeg, deg, __ATOMIC_RELEASE);
}

static void initHallGpioMonitor()
{
    auto mapPin = [](uint32_t gpio) -> IOMemoryMap * {
        IODeviceMemory *mem = IODeviceMemory::withRange(kTlmmBase + (uint64_t)gpio * 0x1000ULL, 0x1000ULL);
        IOMemoryMap *m = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (mem) mem->release();
        return m;
    };
    gSens.hallGpio1Map = mapPin(kHallGpio1);
    gSens.hallGpio2Map = mapPin(kHallGpio2);
}

static uint32_t sampleHallGpios()
{
    uint32_t mask = 0;
    if (gSens.hallGpio1Map) {
        const volatile uint32_t *p = reinterpret_cast<const volatile uint32_t *>(
            gSens.hallGpio1Map->getVirtualAddress() + 4u);
        if (*p & 1u) mask |= 1u;
    }
    if (gSens.hallGpio2Map) {
        const volatile uint32_t *p = reinterpret_cast<const volatile uint32_t *>(
            gSens.hallGpio2Map->getVirtualAddress() + 4u);
        if (*p & 1u) mask |= 2u;
    }
    __atomic_store_n(&gSens.hallGpioMask, mask, __ATOMIC_RELEASE);
    return mask;
}

static bool extractPackFromAddon()
{
    if (!native_ram_block_gpu_addon) return false;
    const uint8_t *addon = nullptr;
    uint64_t addonBytes = 0;
    if (!native_ram_block_gpu_addon(&addon, &addonBytes) || !addon || addonBytes < TB710FU_ADDON_HEADER)
        return false;
    static const char *const kNames[] = {"Adsp/sensors.pack", "sensors.pack"};
    for (unsigned i = 0; i < 2u; ++i) {
        Tb710fuAddonEntry entry{};
        if (tb710fu_addon_find(addon, addonBytes, kNames[i], &entry) == 0 &&
            entry.size >= 32u && entry.size <= kMaxPackBytes) {
            uint8_t *buf = nullptr;
            if (tb710fu_a750_addon_extract(kNames[i], entry.size, &buf) == 0 && buf) {
                gSens.packBuf = buf;
                gSens.packSize = entry.size;
                gSens.packFromAddon = true;
                __atomic_store_n(&gSens.packState, 0, __ATOMIC_RELEASE);
                printf("TB520FU Sensors: pre-inflated %s from addon (%llu bytes)\n",
                       kNames[i], (unsigned long long)entry.size);
                return true;
            }
        }
    }
    return false;
}

static int applySensorSmmu()
{
    IODeviceMemory *mem = IODeviceMemory::withRange(kSmmuBase, kSmmuSize);
    IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    if (!map) {
        strlcpy(gSens.smmuErr, "map failed", sizeof(gSens.smmuErr));
        return -12;
    }
    volatile uint8_t *base = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());
    auto rd32 = [base](uint32_t off) -> uint32_t {
        uint32_t v = *reinterpret_cast<const volatile uint32_t *>(base + off);
        dsb();
        return v;
    };
    auto wr32 = [base](uint32_t off, uint32_t v) {
        volatile uint32_t *p = reinterpret_cast<volatile uint32_t *>(const_cast<uint8_t *>(base + off));
        uint32_t reg = v;
        __asm__ volatile("str %w0, [%1]\ndsb sy" :: "r"(reg), "r"(p) : "memory");
    };

    IOLock *smmuLock = lapis_apps_smmu_lock ? lapis_apps_smmu_lock() : nullptr;
    if (smmuLock) IOLockLock(smmuLock);

    int rc = 0;
    for (unsigned i = 0; i < 4u; ++i) {
        const uint16_t sid = kSensorSids[i];
        const auto plan = pianosensors::planSmmuStream(sid, kSmmuSize, rd32);
        const uint64_t deadline = nowMs() + 50u;
        const char *err = pianosensors::applySmmuStream(plan, sid, rd32, wr32,
                                                        [deadline]() { return nowMs() >= deadline; });
        if (err) {
            snprintf(gSens.smmuErr, sizeof(gSens.smmuErr), "sid 0x%x: %s", sid, err);
            rc = -5;
            break;
        }
        gSens.smmuOkMask |= (1u << i);
    }

    if (smmuLock) IOLockUnlock(smmuLock);
    map->release();
    return rc;
}

static void rpcLinkState(void *, int up)
{
    __atomic_store_n(&gSens.rpcLinkUp, up ? 1u : 0u, __ATOMIC_RELEASE);
    if (gSens.rpcCore) ssr_core_channel(gSens.rpcCore, up);
    wakeVar(&gSens.rpcEvents, kEvRpcLink);
}

static void rpcLinkReceive(void *, const uint8_t *data, uint32_t length)
{
    if (gSens.rpcCore) ssr_core_receive(gSens.rpcCore, data, length);
    wakeVar(&gSens.rpcEvents, kEvRpcRx);
}

static uint64_t rpcOpNow(void *) { return nowMs(); }
static int rpcOpSend(void *, const uint8_t *msg, uint32_t len)
{
    return (gSens.rpcLink && tb710fu_power_link_send(gSens.rpcLink, msg, len) == 0) ? 0 : -1;
}
static void rpcOpWait(void *, uint32_t ms) { (void)waitVar(&gSens.rpcEvents, ms ? ms : 1u); }
static void rpcOpTrace(void *, const char *line)
{
    if (line && line[0]) {
        strlcpy(gSens.lastNote, line, sizeof(gSens.lastNote));
        printf("TB520FU Sensors: %s\n", line);
    }
}
static void rpcOpPublish(void *) { dsb(); }
static int rpcOpPrepare(void *) { return applySensorSmmu(); }
static int rpcOpPackSize(void *, uint64_t *size)
{
    const int32_t st = __atomic_load_n(&gSens.packState, __ATOMIC_ACQUIRE);
    if (st < 0) return SsrPackNotYet;
    if (st == 0) { *size = gSens.packSize; return SsrPackOk; }
    *size = 0;
    return st == 1 ? SsrPackAbsent : SsrPackError;
}
static int rpcOpPackRead(void *, uint64_t offset, void *to, uint32_t length)
{
    if (!gSens.packBuf || offset > gSens.packSize || length > gSens.packSize - offset) return -1;
    memcpy(to, gSens.packBuf + offset, length);
    return 0;
}
static void *rpcOpAlloc(void *, uint32_t bytes) { return IOMallocData(bytes); }
static int rpcOpAdmit(void *)
{
    if (tb710fu_adsp_has_fatal && tb710fu_adsp_has_fatal()) return 0;
    return 1;
}
static int rpcOpTellable(void *)
{
    if (tb710fu_adsp_has_fatal && tb710fu_adsp_has_fatal()) return 0;
    if (tb710fu_adsp_is_ready && !tb710fu_adsp_is_ready()) return 0;
    return 1;
}

static const SsrOps kRpcOps = {
    nullptr, rpcOpNow, rpcOpSend, rpcOpWait, rpcOpTrace, rpcOpPublish,
    rpcOpPrepare, rpcOpPackSize, rpcOpPackRead, rpcOpAlloc, rpcOpAdmit, rpcOpTellable,
};

static void rpcWorker(void *, wait_result_t)
{
    thread_set_thread_name(current_thread(), "tb520fu-sens-rpc");

    for (unsigned i = 0; i < 300; ++i) {
        if (tb710fu_adsp_has_fatal && tb710fu_adsp_has_fatal()) {
            thread_terminate(current_thread());
            return;
        }
        if (tb710fu_adsp_is_ready && tb710fu_adsp_is_ready()) break;
        IOSleep(100);
    }

    if (__atomic_load_n(&gSens.packState, __ATOMIC_ACQUIRE) < 0) {
        bool ok = false;
        for (unsigned tries = 0; tries < 20 && !ok; ++tries) {
            uint8_t *buf = nullptr;
            uint64_t sz = 0;
            if (tb520fu_sensors_vfs_read(kPackFallbackPath, &buf, &sz, kMaxPackBytes) == 0 && buf && sz >= 32u) {
                gSens.packBuf = buf;
                gSens.packSize = sz;
                ok = true;
                printf("TB520FU Sensors: loaded %s from VFS (%llu bytes)\n",
                       kPackFallbackPath, (unsigned long long)sz);
            } else {
                IOSleep(500);
            }
        }
        __atomic_store_n(&gSens.packState, ok ? 0 : 1, __ATOMIC_RELEASE);
    }

    IODeviceMemory *m = IODeviceMemory::withRange(kArenaPa, SSR_ARENA_BYTES);
    gSens.arenaMap = m ? m->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
    if (m) m->release();
    gSens.bounce = static_cast<uint8_t *>(IOMallocData(SSR_BOUNCE));
    gSens.shadow = static_cast<uint8_t *>(IOMallocData(SSR_SHADOW_BYTES));
    if (!gSens.arenaMap || !gSens.bounce || !gSens.shadow || !gSens.rpcCore) {
        strlcpy(gSens.lastNote, "arena/shadow alloc failed", sizeof(gSens.lastNote));
        thread_terminate(current_thread());
        return;
    }
    gSens.arena = reinterpret_cast<uint8_t *>(gSens.arenaMap->getVirtualAddress());
    volatile uint64_t *z = reinterpret_cast<volatile uint64_t *>(gSens.arena);
    for (uint64_t i = 0; i < SSR_ARENA_BYTES / 8u; ++i) z[i] = 0;
    dsb();

    const SsrConfig cfg = {
        gSens.arena, kArenaPa, SSR_ARENA_BYTES, gSens.bounce,
        1u, kContextBank, 1u,
        SSR_FRAME_META, 0u, SSR_DEADLINE_MS, gSens.shadow,
    };
    ssr_core_init(gSens.rpcCore, &kRpcOps, &cfg);
    if (__atomic_load_n(&gSens.rpcLinkUp, __ATOMIC_ACQUIRE)) {
        ssr_core_channel(gSens.rpcCore, 1);
    }

    while (ssr_core_step(gSens.rpcCore)) {
        if (tb710fu_adsp_has_fatal && tb710fu_adsp_has_fatal()) {
            ssr_core_abort(gSens.rpcCore, "ADSP fatal");
            break;
        }
    }
    thread_terminate(current_thread());
}

static void qrtrLinkState(void *, int up)
{
    __atomic_store_n(&gSens.qrtrLinkUp, up ? 1u : 0u, __ATOMIC_RELEASE);
    wakeVar(&gSens.qrtrEvents, kEvQrtrUp);
}

static void qrtrLinkReceive(void *, const uint8_t *data, uint32_t length)
{
    if (!gSens.qrtrRing || !length || length > sizeof(gSens.qrtrRing[0].data)) return;
    const uint32_t head = __atomic_load_n(&gSens.qrtrRingHead, __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&gSens.qrtrRingTail, __ATOMIC_ACQUIRE);
    if (head - tail >= kQrtrRingSlots) {
        gSens.qrtrDropped++;
        return;
    }
    QrtrPkt &slot = gSens.qrtrRing[head % kQrtrRingSlots];
    memcpy(slot.data, data, length);
    slot.len = length;
    __atomic_store_n(&gSens.qrtrRingHead, head + 1u, __ATOMIC_RELEASE);
    wakeVar(&gSens.qrtrEvents, kEvQrtrRx);
}

static int qrtrSendPacket(void *, const uint8_t *packet, uint32_t length)
{
    return (gSens.qrtrLink && tb710fu_power_link_send(gSens.qrtrLink, packet, length) == 0) ? 0 : -1;
}

static void onServlocReceive(void *, QcomQrtr *q, uint32_t port, uint32_t node, uint32_t from,
                             const uint8_t *data, uint32_t length)
{
    gSens.servlocReqs++;
    uint8_t reply[512];
    const uint32_t n = qcom_servloc_answer(kDomains, (unsigned)(sizeof(kDomains) / sizeof(kDomains[0])),
                                           data, length, reply, sizeof(reply));
    if (n && qcom_qrtr_send_data(q, port, node, from, reply, n) == 0) {
        gSens.servlocAns++;
    }
}

static void sendSscRequest(const SscSuid *suid, uint32_t msgId, const uint8_t *payload, uint32_t payloadLen)
{
    if (!gSens.snsUp) return;
    uint8_t reqPb[256];
    const uint32_t pbLen = ssc_build_request(reqPb, sizeof(reqPb), suid, msgId,
                                             SSC_DELIVERY_NO_WAKEUP, payload, payloadLen, -1);
    if (!pbLen) return;
    uint8_t qmiBuf[320];
    const uint32_t qmiLen = ssc_build_qmi_request(qmiBuf, sizeof(qmiBuf), gSens.qmiTxn++, reqPb, pbLen, -1);
    if (!qmiLen) return;
    if (qcom_qrtr_send_data(&gSens.qrtr, kQrtrSscPort, gSens.snsNode, gSens.snsPort, qmiBuf, qmiLen) == 0) {
        gSens.qmiTx++;
    }
}

static void onSscReceive(void *, QcomQrtr *, uint32_t, uint32_t, uint32_t,
                         const uint8_t *data, uint32_t length)
{
    SscQmi m{};
    if (ssc_qmi_parse(data, length, &m) != 0) return;
    if (m.type == SSC_QMI_RESPONSE && m.message == SSC_QMI_REQ) {
        SscResponse r{};
        if (ssc_qmi_response(&m, &r) == 0) {
            gSens.qmiRxResp++;
            if (gSens.alsSubSent && ssc_response_ok(&r)) gSens.alsSubAcked = true;
        }
        return;
    }
    if (m.type == SSC_QMI_INDICATION && (m.message == SSC_QMI_REPORT || m.message == SSC_QMI_JUMBO_REPORT)) {
        int hasClient = 0;
        uint64_t clientId = 0;
        const uint8_t *evMsg = nullptr;
        uint32_t evLen = 0;
        if (ssc_qmi_report(&m, &hasClient, &clientId, &evMsg, &evLen) != 0) return;
        gSens.qmiRxInd++;
        SscEvents evs{};
        if (ssc_events_open(&evs, evMsg, evLen) != 0) return;
        SscEvent ev{};
        while (ssc_events_next(&evs, &ev) == 1) {
            if (ssc_suid_equal(&evs.suid, &ssc_suid_lookup) && ev.msg_id == SSC_MSG_SUID_EVENT) {
                SscSuidEvent se{};
                if (ssc_parse_suid_event(ev.payload, ev.length, &se) == 0 && se.count > 0) {
                    if (strcmp(se.data_type, "ambient_light") == 0) {
                        gSens.alsSuid = se.suid[0];
                        gSens.alsSuidFound = true;
                    } else if (strcmp(se.data_type, "accel") == 0) {
                        gSens.accelSuid = se.suid[0];
                        gSens.accelSuidFound = true;
                    } else if (strcmp(se.data_type, "gravity") == 0) {
                        gSens.gravSuid = se.suid[0];
                        gSens.gravSuidFound = true;
                    } else if (strcmp(se.data_type, "gyro") == 0) {
                        gSens.gyroSuid = se.suid[0];
                        gSens.gyroSuidFound = true;
                    } else if (strcmp(se.data_type, "hall") == 0) {
                        gSens.hallSuid = se.suid[0];
                        gSens.hallSuidFound = true;
                    }
                }
            } else if (gSens.alsSuidFound && ssc_suid_equal(&evs.suid, &gSens.alsSuid) &&
                       ev.msg_id == SSC_MSG_SENSOR_EVENT) {
                SscSensorEvent se{};
                if (ssc_parse_sensor_event(ev.payload, ev.length, &se) == 0 && se.count >= 1) {
                    gSens.alsLastRawBits = se.data[0];
                    gSens.alsLastStatus = (uint32_t)se.status;
                    uint32_t mlux = 0;
                    if (floatBitsToMilliLux(se.data[0], &mlux)) {
                        gSens.alsEvents++;
                        __atomic_store_n(&gSens.alsLastMlux, (int32_t)mlux, __ATOMIC_RELEASE);
                    }
                }
            } else if (gSens.accelSuidFound && ssc_suid_equal(&evs.suid, &gSens.accelSuid) &&
                       ev.msg_id == SSC_MSG_SENSOR_EVENT) {
                SscSensorEvent se{};
                int32_t x = 0, y = 0, z = 0;
                if (ssc_parse_sensor_event(ev.payload, ev.length, &se) == 0 && se.count >= 3 &&
                    floatBitsToMilli(se.data[0], &x) && floatBitsToMilli(se.data[1], &y) &&
                    floatBitsToMilli(se.data[2], &z)) {
                    gSens.accelEvents++;
                    __atomic_store_n(&gSens.accelMms2[0], x, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.accelMms2[1], y, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.accelMms2[2], z, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.accelValid, 1u, __ATOMIC_RELEASE);
                    if (!__atomic_load_n(&gSens.gravValid, __ATOMIC_ACQUIRE)) {
                        updateOrientationFromVector(x, y);
                    }
                }
            } else if (gSens.gravSuidFound && ssc_suid_equal(&evs.suid, &gSens.gravSuid) &&
                       ev.msg_id == SSC_MSG_SENSOR_EVENT) {
                SscSensorEvent se{};
                int32_t x = 0, y = 0, z = 0;
                if (ssc_parse_sensor_event(ev.payload, ev.length, &se) == 0 && se.count >= 3 &&
                    floatBitsToMilli(se.data[0], &x) && floatBitsToMilli(se.data[1], &y) &&
                    floatBitsToMilli(se.data[2], &z)) {
                    gSens.gravEvents++;
                    __atomic_store_n(&gSens.gravMms2[0], x, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.gravMms2[1], y, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.gravMms2[2], z, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.gravValid, 1u, __ATOMIC_RELEASE);
                    updateOrientationFromVector(x, y);
                }
            } else if (gSens.gyroSuidFound && ssc_suid_equal(&evs.suid, &gSens.gyroSuid) &&
                       ev.msg_id == SSC_MSG_SENSOR_EVENT) {
                SscSensorEvent se{};
                int32_t x = 0, y = 0, z = 0;
                if (ssc_parse_sensor_event(ev.payload, ev.length, &se) == 0 && se.count >= 3 &&
                    floatBitsToMilli(se.data[0], &x) && floatBitsToMilli(se.data[1], &y) &&
                    floatBitsToMilli(se.data[2], &z)) {
                    gSens.gyroEvents++;
                    __atomic_store_n(&gSens.gyroMrads[0], x, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.gyroMrads[1], y, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.gyroMrads[2], z, __ATOMIC_RELEASE);
                    __atomic_store_n(&gSens.gyroValid, 1u, __ATOMIC_RELEASE);
                }
            } else if (gSens.hallSuidFound && ssc_suid_equal(&evs.suid, &gSens.hallSuid)) {
                SscSensorEvent se{};
                int32_t mv = 0;
                if (ssc_parse_sensor_event(ev.payload, ev.length, &se) == 0 && se.count >= 1 &&
                    floatBitsToMilli(se.data[0], &mv)) {
                    gSens.hallEvents++;
                    __atomic_store_n(&gSens.hallSscState, mv >= 500 ? 1 : 0, __ATOMIC_RELEASE);
                }
            }
        }
    }
}

static void resetSubscriptions()
{
    gSens.snsUp = false;
    gSens.alsSuidSent = gSens.alsSuidFound = gSens.alsSubSent = gSens.alsSubAcked = false;
    gSens.accelSuidSent = gSens.accelSuidFound = gSens.accelSubSent = false;
    gSens.gravSuidSent = gSens.gravSuidFound = gSens.gravSubSent = false;
    gSens.gyroSuidSent = gSens.gyroSuidFound = gSens.gyroSubSent = false;
    gSens.hallSuidSent = gSens.hallSuidFound = gSens.hallSubSent = false;
}

static void sscWorker(void *, wait_result_t)
{
    thread_set_thread_name(current_thread(), "tb520fu-sens-ssc");
    qcom_qrtr_init(&gSens.qrtr, kQrtrLocalNode, qrtrSendPacket, nullptr);
    (void)qcom_qrtr_add_service(&gSens.qrtr, QCOM_SERVLOC_SERVICE, QCOM_SERVLOC_INSTANCE,
                                kQrtrLocatorPort, onServlocReceive, nullptr);
    (void)qcom_qrtr_add_client(&gSens.qrtr, kQrtrSscPort, onSscReceive, nullptr);

    bool qrtrStarted = false;

    for (;;) {
        (void)sampleHallGpios();
        if (tb710fu_adsp_has_fatal && tb710fu_adsp_has_fatal()) {
            IOSleep(1000);
            continue;
        }
        const bool panelOff = lapis_backlight_is_off && lapis_backlight_is_off();
        (void)waitVar(&gSens.qrtrEvents, panelOff ? 1000u : 250u);

        const bool linkUp = __atomic_load_n(&gSens.qrtrLinkUp, __ATOMIC_ACQUIRE) != 0;
        if (linkUp && !qrtrStarted) {
            qcom_qrtr_start(&gSens.qrtr);
            qrtrStarted = true;
        } else if (!linkUp && qrtrStarted) {
            qrtrStarted = false;
            resetSubscriptions();
        }

        while (gSens.qrtrRing) {
            const uint32_t tail = __atomic_load_n(&gSens.qrtrRingTail, __ATOMIC_RELAXED);
            const uint32_t head = __atomic_load_n(&gSens.qrtrRingHead, __ATOMIC_ACQUIRE);
            if (tail == head) break;
            const QrtrPkt &slot = gSens.qrtrRing[tail % kQrtrRingSlots];
            (void)qcom_qrtr_receive(&gSens.qrtr, slot.data, slot.len);
            __atomic_store_n(&gSens.qrtrRingTail, tail + 1u, __ATOMIC_RELEASE);
        }
        (void)qcom_qrtr_poll(&gSens.qrtr);

        const int idx = qcom_qrtr_find_remote(&gSens.qrtr, SSC_QMI_SERVICE);
        if (idx >= 0) {
            const uint32_t node = gSens.qrtr.remote[idx].node;
            const uint32_t port = gSens.qrtr.remote[idx].port;
            if (!gSens.snsUp || gSens.snsNode != node || gSens.snsPort != port) {
                resetSubscriptions();
                gSens.snsUp = true;
                gSens.snsNode = node;
                gSens.snsPort = port;
                printf("TB520FU Sensors: SNS_CLIENT_SVC (0x190) announced at %u:%u\n", node, port);
            }
        }

        const uint64_t now = nowMs();
        const bool screenOffNow = lapis_backlight_is_off && lapis_backlight_is_off();
        if (gSens.snsUp) {
            if (screenOffNow && !gSens.screenPaused) {
                if (gSens.alsSuidFound && gSens.alsSubSent) sendSscRequest(&gSens.alsSuid, SSC_MSG_DISABLE_REQ, nullptr, 0);
                if (gSens.accelSuidFound && gSens.accelSubSent) sendSscRequest(&gSens.accelSuid, SSC_MSG_DISABLE_REQ, nullptr, 0);
                if (gSens.gravSuidFound && gSens.gravSubSent) sendSscRequest(&gSens.gravSuid, SSC_MSG_DISABLE_REQ, nullptr, 0);
                if (gSens.gyroSuidFound && gSens.gyroSubSent) sendSscRequest(&gSens.gyroSuid, SSC_MSG_DISABLE_REQ, nullptr, 0);
                gSens.alsSubSent = gSens.accelSubSent = gSens.gravSubSent = gSens.gyroSubSent = false;
                gSens.screenPaused = true;
            } else if (!screenOffNow && gSens.screenPaused) {
                gSens.screenPaused = false;
                gSens.alsLastReqMs = gSens.accelLastReqMs = gSens.gravLastReqMs = gSens.gyroLastReqMs = 0;
            }
        }

        if (gSens.snsUp && !screenOffNow) {
            // 1. Ambient light (on-change)
            if (!gSens.alsSuidFound && (!gSens.alsSuidSent || now - gSens.alsLastReqMs >= 3000u)) {
                uint8_t suidReq[64];
                const uint32_t n = ssc_build_suid_req(suidReq, sizeof(suidReq), "ambient_light", 1, 1);
                if (n) {
                    sendSscRequest(&ssc_suid_lookup, SSC_MSG_SUID_REQ, suidReq, n);
                    gSens.alsSuidSent = true;
                    gSens.alsLastReqMs = now;
                }
            } else if (gSens.alsSuidFound &&
                       (!gSens.alsSubSent || (gSens.alsEvents == 0u && now - gSens.alsLastReqMs >= 3000u))) {
                sendSscRequest(&gSens.alsSuid, SSC_MSG_ON_CHANGE_CONFIG, nullptr, 0);
                gSens.alsSubSent = true;
                gSens.alsLastReqMs = now;
            }

            // 2. Accelerometer ("accel", 20 Hz)
            if (!gSens.accelSuidFound && (!gSens.accelSuidSent || now - gSens.accelLastReqMs >= 3000u)) {
                uint8_t suidReq[64];
                const uint32_t n = ssc_build_suid_req(suidReq, sizeof(suidReq), "accel", 1, 1);
                if (n) {
                    sendSscRequest(&ssc_suid_lookup, SSC_MSG_SUID_REQ, suidReq, n);
                    gSens.accelSuidSent = true;
                    gSens.accelLastReqMs = now;
                }
            } else if (gSens.accelSuidFound &&
                       (!gSens.accelSubSent || (gSens.accelEvents == 0u && now - gSens.accelLastReqMs >= 3000u))) {
                uint8_t cfg[16];
                const uint32_t n = ssc_build_sensor_config(cfg, sizeof(cfg), kAccelRate20HzBits);
                if (n) {
                    sendSscRequest(&gSens.accelSuid, SSC_MSG_SENSOR_CONFIG, cfg, n);
                    gSens.accelSubSent = true;
                    gSens.accelLastReqMs = now;
                }
            }

            // 3. Gravity ("gravity", 10 Hz)
            if (!gSens.gravSuidFound && (!gSens.gravSuidSent || now - gSens.gravLastReqMs >= 3000u)) {
                uint8_t suidReq[64];
                const uint32_t n = ssc_build_suid_req(suidReq, sizeof(suidReq), "gravity", 1, 1);
                if (n) {
                    sendSscRequest(&ssc_suid_lookup, SSC_MSG_SUID_REQ, suidReq, n);
                    gSens.gravSuidSent = true;
                    gSens.gravLastReqMs = now;
                }
            } else if (gSens.gravSuidFound &&
                       (!gSens.gravSubSent || (gSens.gravEvents == 0u && now - gSens.gravLastReqMs >= 3000u))) {
                uint8_t cfg[16];
                const uint32_t n = ssc_build_sensor_config(cfg, sizeof(cfg), kGravRate10HzBits);
                if (n) {
                    sendSscRequest(&gSens.gravSuid, SSC_MSG_SENSOR_CONFIG, cfg, n);
                    gSens.gravSubSent = true;
                    gSens.gravLastReqMs = now;
                }
            }

            // 4. Hall ("hall", BU52053NVX on-change)
            if (!gSens.hallSuidFound && (!gSens.hallSuidSent || now - gSens.hallLastReqMs >= 3000u)) {
                uint8_t suidReq[64];
                const uint32_t n = ssc_build_suid_req(suidReq, sizeof(suidReq), "hall", 1, 1);
                if (n) {
                    sendSscRequest(&ssc_suid_lookup, SSC_MSG_SUID_REQ, suidReq, n);
                    gSens.hallSuidSent = true;
                    gSens.hallLastReqMs = now;
                }
            } else if (gSens.hallSuidFound &&
                       (!gSens.hallSubSent || (gSens.hallEvents == 0u && now - gSens.hallLastReqMs >= 3000u))) {
                sendSscRequest(&gSens.hallSuid, SSC_MSG_ON_CHANGE_CONFIG, nullptr, 0);
                gSens.hallSubSent = true;
                gSens.hallLastReqMs = now;
            }

            // 5. Gyroscope ("gyro", 20 Hz; opt-in via tb520fu-gyro=1)
            if (gSens.gyroEnabled) {
                if (!gSens.gyroSuidFound && (!gSens.gyroSuidSent || now - gSens.gyroLastReqMs >= 3000u)) {
                    uint8_t suidReq[64];
                    const uint32_t n = ssc_build_suid_req(suidReq, sizeof(suidReq), "gyro", 1, 1);
                    if (n) {
                        sendSscRequest(&ssc_suid_lookup, SSC_MSG_SUID_REQ, suidReq, n);
                        gSens.gyroSuidSent = true;
                        gSens.gyroLastReqMs = now;
                    }
                } else if (gSens.gyroSuidFound &&
                           (!gSens.gyroSubSent || (gSens.gyroEvents == 0u && now - gSens.gyroLastReqMs >= 3000u))) {
                    uint8_t cfg[16];
                    const uint32_t n = ssc_build_sensor_config(cfg, sizeof(cfg), kAccelRate20HzBits);
                    if (n) {
                        sendSscRequest(&gSens.gyroSuid, SSC_MSG_SENSOR_CONFIG, cfg, n);
                        gSens.gyroSubSent = true;
                        gSens.gyroLastReqMs = now;
                    }
                }
            }
        }
    }
}

} // namespace

extern "C" void tb520fu_sensors_start(void)
{
    uint32_t adsp = 0;
    if (!PE_parse_boot_argn("adsp", &adsp, sizeof(adsp)) || adsp < 2u) return;

    uint32_t enabled = 1u;
    (void)PE_parse_boot_argn("sensors", &enabled, sizeof(enabled));
    if (!enabled) return;

    uint32_t expected = 0;
    if (!__atomic_compare_exchange_n(&gSens.started, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;

    initHallGpioMonitor();
    (void)sampleHallGpios();

    // Pre-inflate sensors.pack synchronously BEFORE kern_exec frees GpuAddon.
    (void)extractPackFromAddon();

    uint32_t gyroEn = 0;
    (void)PE_parse_boot_argn("tb520fu-gyro", &gyroEn, sizeof(gyroEn));
    gSens.gyroEnabled = gyroEn != 0u;

    gSens.rpcCore  = static_cast<SsrCore *>(IOMallocZeroData(sizeof(SsrCore)));
    gSens.qrtrRing = static_cast<QrtrPkt *>(IOMallocZeroData(sizeof(QrtrPkt) * kQrtrRingSlots));
    if (!gSens.rpcCore || !gSens.qrtrRing) {
        if (gSens.rpcCore) { IOFreeData(gSens.rpcCore, sizeof(SsrCore)); gSens.rpcCore = nullptr; }
        if (gSens.qrtrRing) { IOFreeData(gSens.qrtrRing, sizeof(QrtrPkt) * kQrtrRingSlots); gSens.qrtrRing = nullptr; }
        return;
    }

    static const Tb710fuPowerLinkClient kRpcClient  = {rpcLinkState, rpcLinkReceive};
    static const Tb710fuPowerLinkClient kQrtrClient = {qrtrLinkState, qrtrLinkReceive};
    gSens.rpcLink  = tb710fu_power_link_acquire(SSR_CHANNEL, 512u, 16u, &kRpcClient, nullptr);
    gSens.qrtrLink = tb710fu_power_link_acquire("IPCRTR", 1200u, 16u, &kQrtrClient, nullptr);

    thread_t t1 = nullptr, t2 = nullptr;
    if (kernel_thread_start(rpcWorker, nullptr, &t1) == KERN_SUCCESS) thread_deallocate(t1);
    if (kernel_thread_start(sscWorker, nullptr, &t2) == KERN_SUCCESS) thread_deallocate(t2);
}

extern "C" int32_t tb520fu_als_get_mlux(void)
{
    return __atomic_load_n(&gSens.alsLastMlux, __ATOMIC_ACQUIRE);
}

extern "C" int tb520fu_accel_get_mms2(int32_t out[3])
{
    if (!out || !__atomic_load_n(&gSens.accelValid, __ATOMIC_ACQUIRE)) return -1;
    out[0] = __atomic_load_n(&gSens.accelMms2[0], __ATOMIC_ACQUIRE);
    out[1] = __atomic_load_n(&gSens.accelMms2[1], __ATOMIC_ACQUIRE);
    out[2] = __atomic_load_n(&gSens.accelMms2[2], __ATOMIC_ACQUIRE);
    return 0;
}

extern "C" int tb520fu_gravity_get_mms2(int32_t out[3])
{
    if (!out || !__atomic_load_n(&gSens.gravValid, __ATOMIC_ACQUIRE)) return -1;
    out[0] = __atomic_load_n(&gSens.gravMms2[0], __ATOMIC_ACQUIRE);
    out[1] = __atomic_load_n(&gSens.gravMms2[1], __ATOMIC_ACQUIRE);
    out[2] = __atomic_load_n(&gSens.gravMms2[2], __ATOMIC_ACQUIRE);
    return 0;
}

extern "C" int tb520fu_gyro_get_mrads(int32_t out[3])
{
    if (!out || !__atomic_load_n(&gSens.gyroValid, __ATOMIC_ACQUIRE)) return -1;
    out[0] = __atomic_load_n(&gSens.gyroMrads[0], __ATOMIC_ACQUIRE);
    out[1] = __atomic_load_n(&gSens.gyroMrads[1], __ATOMIC_ACQUIRE);
    out[2] = __atomic_load_n(&gSens.gyroMrads[2], __ATOMIC_ACQUIRE);
    return 0;
}

extern "C" int32_t tb520fu_orientation_get_deg(void)
{
    return __atomic_load_n(&gSens.orientationDeg, __ATOMIC_ACQUIRE);
}

extern "C" int32_t tb520fu_hall_get_state(uint32_t *gpio_mask_out)
{
    if (gpio_mask_out) *gpio_mask_out = sampleHallGpios();
    return __atomic_load_n(&gSens.hallSscState, __ATOMIC_ACQUIRE);
}

extern "C" size_t tb520fu_sensors_report(char *dst, size_t cap)
{
    if (!dst || !cap) return 0;
    const SsrStatus st = gSens.rpcCore ? gSens.rpcCore->status : SsrStatus{};
    int32_t acc[3] = {0, 0, 0}, grav[3] = {0, 0, 0}, gyro[3] = {0, 0, 0};
    (void)tb520fu_accel_get_mms2(acc);
    (void)tb520fu_gravity_get_mms2(grav);
    (void)tb520fu_gyro_get_mrads(gyro);
    uint32_t hallGpio = 0;
    const int32_t hallSsc = tb520fu_hall_get_state(&hallGpio);
    int n = snprintf(dst, cap,
        "TB520FU Sensors: started=%u pack=(st=%d addon=%u bytes=%llu) smmu=0x%x%s%s\n"
        "rpc: ch=%u stage=%d err=%d frame=%s att=%u init=%u rel=%d calls=%u opens=%u miss=%u reads=%u ref=%u%s%s\n"
        "qrtr: ch=%u hello=%u/%u rem=%u servloc=%u/%u sns=%u(%u:%u) tx=%u resp=%u ind=%u\n"
        "als: suid=%u sub=%u/%u ev=%u mlux=%d raw=0x%08x st=%u\n"
        "accel: suid=%u sub=%u ev=%u mms2=(%d,%d,%d)\n"
        "gravity: suid=%u sub=%u ev=%u mms2=(%d,%d,%d) orient=%d\n"
        "gyro: suid=%u sub=%u ev=%u mrads=(%d,%d,%d)\n"
        "hall: suid=%u sub=%u ev=%u ssc=%d gpio177=%u gpio182=%u\n",
        gSens.started, int(__atomic_load_n(&gSens.packState, __ATOMIC_ACQUIRE)),
        unsigned(gSens.packFromAddon), (unsigned long long)gSens.packSize,
        gSens.smmuOkMask, gSens.smmuErr[0] ? " err=" : "", gSens.smmuErr,
        unsigned(__atomic_load_n(&gSens.rpcLinkUp, __ATOMIC_ACQUIRE)),
        st.stage, st.error, ssr_frame_name(st.frame), st.attaches, st.inits, st.release,
        st.calls, st.opens, st.missing, st.reads, st.refused,
        st.note[0] ? " first_miss=" : "", st.note,
        unsigned(__atomic_load_n(&gSens.qrtrLinkUp, __ATOMIC_ACQUIRE)),
        unsigned(gSens.qrtr.hello_sent), unsigned(gSens.qrtr.hello_received), gSens.qrtr.remote_count,
        gSens.servlocReqs, gSens.servlocAns,
        unsigned(gSens.snsUp), gSens.snsNode, gSens.snsPort,
        gSens.qmiTx, gSens.qmiRxResp, gSens.qmiRxInd,
        unsigned(gSens.alsSuidFound), unsigned(gSens.alsSubSent), unsigned(gSens.alsSubAcked),
        gSens.alsEvents, int(__atomic_load_n(&gSens.alsLastMlux, __ATOMIC_ACQUIRE)),
        gSens.alsLastRawBits, gSens.alsLastStatus,
        unsigned(gSens.accelSuidFound), unsigned(gSens.accelSubSent), gSens.accelEvents,
        acc[0], acc[1], acc[2],
        unsigned(gSens.gravSuidFound), unsigned(gSens.gravSubSent), gSens.gravEvents,
        grav[0], grav[1], grav[2], int(__atomic_load_n(&gSens.orientationDeg, __ATOMIC_ACQUIRE)),
        unsigned(gSens.gyroSuidFound), unsigned(gSens.gyroSubSent), gSens.gyroEvents,
        gyro[0], gyro[1], gyro[2],
        unsigned(gSens.hallSuidFound), unsigned(gSens.hallSubSent), gSens.hallEvents,
        int(hallSsc), unsigned(hallGpio & 1u), unsigned((hallGpio >> 1) & 1u));
    return n > 0 ? (size_t(n) < cap ? size_t(n) : cap - 1) : 0;
}
