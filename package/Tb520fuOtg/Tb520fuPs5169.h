// SPDX-License-Identifier: BSD-2-Clause-Patent
// Parade PS5169 USB-C 3.2 Gen 2 Redriver (I2C 0x30 on QUP1_SE6, live.dts line 17039).
// Register sequence adapted from SteamOS-ARM-Port-TB520FU ps5169.c (GPL/reference).
// Pure register helpers are host-testable; kernel I/O acquires lapis_qup::lock()
// on QUP1_SE6 (GPIOs 56/57) shared with KTZ8866 backlight & AW88461 amps, never
// touching LCD bias GPIOs 72/73.
#pragma once
#include <stdint.h>
#ifdef KERNEL
#include "../LapisQup1.h"
#endif

namespace tb520fu_ps5169 {

constexpr uint8_t  kI2cAddr      = 0x30u;
constexpr uint8_t  kChipIdReg    = 0xacu;
constexpr uint16_t kChipIdExpect = 0x6987u;

struct RegWrite {
    uint8_t reg;
    uint8_t val;
};

// Base equalization/tuning init sequence (ps5169_configure after soft reset).
static constexpr RegWrite kInitSeq[] = {
    {0x40u, 0x80u}, {0x04u, 0x44u}, {0xa0u, 0x02u}, {0x8du, 0x01u}, {0x90u, 0x01u},
    {0x51u, 0x87u}, {0x50u, 0x00u}, {0x54u, 0x01u}, {0x5du, 0x66u}, {0x52u, 0x10u},
    {0x55u, 0x00u}, {0x56u, 0x00u}, {0x57u, 0x00u}, {0x58u, 0x00u}, {0x59u, 0x00u},
    {0x5au, 0x00u}, {0x5bu, 0x00u}, {0x5eu, 0x05u}, {0x5fu, 0x00u}, {0x60u, 0x00u},
    {0x61u, 0x03u}, {0x65u, 0x40u}, {0x66u, 0x00u}, {0x67u, 0x03u}, {0x75u, 0x0cu},
    {0x77u, 0x00u}, {0x78u, 0x7cu},
};

// Pure state machine over any 8-bit I2C read/write callbacks (host-testable).
template <class ReadReg>
bool detect(ReadReg rd, uint16_t *idOut = nullptr)
{
    uint8_t lo = 0, hi = 0;
    if (!rd(kChipIdReg, lo) || !rd(static_cast<uint8_t>(kChipIdReg + 1u), hi))
        return false;
    const uint16_t id = static_cast<uint16_t>(lo | (static_cast<uint16_t>(hi) << 8));
    if (idOut) *idOut = id;
    return id == kChipIdExpect;
}

template <class WriteReg, class DelayMs>
bool configure(WriteReg wr, DelayMs delayMs)
{
    if (!wr(0x9du, 0x80u)) return false;
    delayMs(10u);
    if (!wr(0x9du, 0x00u)) return false;
    for (const auto &entry : kInitSeq) {
        if (!wr(entry.reg, entry.val)) return false;
    }
    return true;
}

template <class WriteReg>
bool setUsb3(WriteReg wr, bool reverse)
{
    return wr(0x40u, reverse ? 0xd0u : 0xc0u) &&
           wr(0x8du, 0x01u) &&
           wr(0x90u, 0x01u);
}

template <class WriteReg>
bool setSafe(WriteReg wr)
{
    return wr(0x40u, 0x80u) &&
           wr(0xa0u, 0x02u) &&
           wr(0x8du, 0x00u) &&
           wr(0x90u, 0x00u) &&
           wr(0xa1u, 0x00u);
}

#ifdef KERNEL

struct KernelPs5169 {
    bool probed = false;
    bool present = false;
    uint16_t chipId = 0;

    bool applyUsb3(bool enable, bool reverse)
    {
        IOLock *lock = lapis_qup::lock();
        if (!lock) return false;
        IOLockLock(lock);
        bool ok = false;
        {
            lapis_qup::Bus bus;
            if (bus.open(0)) { // QUP1_SE6 (GPIOs 56/57)
                auto rd = [&bus](uint8_t reg, uint8_t &val) -> bool {
                    return bus.master.writeRead(kI2cAddr, &reg, 1, &val, 1) == lapis_i2c::I2c::ok;
                };
                auto wr = [&bus](uint8_t reg, uint8_t val) -> bool {
                    const uint8_t buf[2] = {reg, val};
                    return bus.master.write(kI2cAddr, buf, 2) == lapis_i2c::I2c::ok;
                };
                auto delayMs = [](unsigned ms) { IOSleep(ms); };

                if (!probed) {
                    probed = true;
                    present = detect(rd, &chipId);
                    if (present) {
                        (void)configure(wr, delayMs);
                    }
                    printf("TB520FU OTG: PS5169@0x30 probe present=%u id=0x%04x\n",
                           present ? 1u : 0u, chipId);
                }
                if (present) {
                    ok = enable ? setUsb3(wr, reverse) : setSafe(wr);
                }
            }
        }
        IOLockUnlock(lock);
        return ok;
    }
};
#endif

} // namespace tb520fu_ps5169
