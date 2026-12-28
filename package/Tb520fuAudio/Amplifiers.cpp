// SPDX-License-Identifier: BSD-2-Clause-Patent
// lapis live.dts: AW88461 at 0x34..36 on each KTZ8866 bus.
#include "../LapisQup1.h"
#include <pexpert/pexpert.h>

namespace {
using namespace lapis_qup;
bool accessAmp(unsigned bus, unsigned address, uint8_t reg, uint16_t &value, bool write)
{
    if (address < 0x34 || address > 0x36) return false;
    Bus io;
    if (!io.open(bus)) return false;
    if (write) {
        uint8_t data[] = {reg, uint8_t(value >> 8), uint8_t(value)};
        return io.master.write(address, data, 3) == I2c::ok;
    }
    uint8_t data[2];
    if (io.master.writeRead(address, &reg, 1, data, 2) != I2c::ok) return false;
    value = (uint16_t(data[0]) << 8) | data[1];
    return true;
}
}

#include "Tb520fuAudioService.h"
#include "Tb710fuAddon.h"

namespace {
struct Speaker { uint8_t bus, address, channel; };
// live.dts awinic,sound-channel, in SE6 then SE7 address order.
Speaker speakers[] = {{0,0x34,0}, {0,0x35,4}, {0,0x36,2},
                      {1,0x34,1}, {1,0x35,3}, {1,0x36,5}};
static_assert(sizeof speakers / sizeof speakers[0] == kAmpCount, "speaker count");

int transfer(void *context, uint16_t reg, uint16_t &value, bool write)
{
    auto &s = *static_cast<Speaker *>(context);
    auto *guard = lapis_qup::lock();
    if (!guard || reg > 255) return -1;
    IOLockLock(guard);
    bool ok = accessAmp(s.bus, s.address, reg, value, write);
    __atomic_fetch_add(&native_tb520fu_audio_stats[ok ? 11 : 12], 1, __ATOMIC_RELAXED);
    IOLockUnlock(guard);
    return ok ? 0 : -1;
}
int ampRead(void *c, uint16_t r, uint16_t *v) { return transfer(c, r, *v, false); }
int ampWrite(void *c, uint16_t r, uint16_t v) { return transfer(c, r, v, true); }

bool pin(unsigned gpio, bool high)
{
    auto *mem = IODeviceMemory::withRange(0xf100000ull + gpio * 4096u, 4096);
    if (!mem) return false;
    auto *map = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
    mem->release();
    if (!map) return false;
    auto *cfg = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
    uint32_t before = *cfg;
    bool ok = before != UINT32_MAX;
    if (ok) {
        uint32_t owner = (before & (1u << 11)) ? 1u << 12 : 0;
        bool reset = gpio == 128 || gpio == 28;
        if (reset) Bus::store(cfg + 1, high ? 2 : 0);
        uint32_t mode = reset ? (1u << 9) : ((3u << 6) | (1u << 2));
        Bus::store(cfg, owner | mode);
        ok = (*cfg & 0x3ffu) == mode;
    }
    map->release();
    return ok;
}
bool resetPins(bool high)
{
    bool first = pin(128, high);
    return pin(28, high) && first;
}
}

bool Tb520fuAudioDevice::loadAcf()
{
    char why[96] = {};
    acfLength = 5216;
    if (tb710fu_a750_addon_extract("Adsp/aw882xx_acf.bin", acfLength, &acfBytes) ||
        tb520fu_acf_open(&acf, acfBytes, acfLength, why, sizeof why)) {
        printf("lapis AW: ACF load failed %s\n", why);
        return false;
    }
    for (auto &s : speakers) {
        auto *r = tb520fu_acf_find(&acf, s.channel, 0);
        if (!r || r->pairs != 75) return false;
    }
    return true;
}

bool Tb520fuAudioDevice::bringUpAmps()
{
    if (!loadAcf() || !resetPins(false)) return false;
    IOSleep(2);
    bool ok = resetPins(true);
    IOSleep(3);
    for (unsigned i = 0; ok && i < kAmpCount; ++i) {
        auto &s = speakers[i];
        auto *r = tb520fu_acf_find(&acf, s.channel, 0);
        Tb520fuAmpBus bus = {ampWrite, ampRead, &s};
        int rc = tb520fu_amp_probe(&amp[i], &bus, s.address, s.channel, r->identity);
        printf("lapis AW SE%u addr=%x ch=%u id=%x rc=%d\n",
               6+s.bus, s.address, s.channel, amp[i].probe[0], rc);
        if (!rc) __atomic_fetch_add(&native_tb520fu_audio_stats[2], 1, __ATOMIC_RELAXED);
    }
    ok = native_tb520fu_audio_stats[2] == kAmpCount;
    if (ok && options.stage >= Tb520fuAudioAmpInit) {
        for (auto &part : amp) {
            auto *r = tb520fu_acf_find(&acf, part.channel, 0);
            int rc = tb520fu_amp_load(&part, &acf, r, 8);
            native_tb520fu_audio_stats[4] += part.writes;
            native_tb520fu_audio_stats[5] += part.write_errors + (part.readback_bad << 16);
            printf("lapis AW ch=%u pairs=%u bad=%u rc=%d\n",
                   part.channel, part.pairs, part.readback_bad, rc);
            if (rc || part.readback_bad) { ok = false; break; }
            __atomic_fetch_add(&native_tb520fu_audio_stats[3], 1, __ATOMIC_RELAXED);
        }
    }
    if (ok && options.stage >= Tb520fuAudioGraphOpen)
        for (unsigned gpio = 121; gpio <= 124; ++gpio) ok = ok && pin(gpio, false);
    if (!ok || options.stage == Tb520fuAudioI2cProbe) resetPins(false);
    if (!ok) { lastError = Tb520fuAudioErrorAmp; return false; }
    stage = options.stage == Tb520fuAudioI2cProbe ? Tb520fuAudioI2cProbe : Tb520fuAudioAmpInit;
    return true;
}

// Called with stateLock held. A failed mute must not leave a live output.
extern "C" volatile uint32_t lapis_audio_active_mask;
void Tb520fuAudioDevice::silenceAmps()
{
    for (auto &part : amp) {
        if (part.output_enabled && tb520fu_amp_mute(&part, 1)) {
            resetPins(false);
            for (auto &other : amp) other.output_enabled = other.present = 0;
            lastError = Tb520fuAudioErrorAmp;
            streamMask = 0;
            break;
        }
    }
    lapis_audio_active_mask = 0;
    ampEnableAttempts = 0;
    ampEnableAfterUs = 0;
    completedAtStart = graph.write_done;
}
