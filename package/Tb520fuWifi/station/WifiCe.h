// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f Sm8750Wifi/WifiCe.h. WCN7850 register map from Linux v6.16 ath12k.
#pragma once
#include <stdint.h>
#include "WifiHw.h"
#include "WifiMhi.h"

namespace lapissta {

struct ChipIo {
  void *ctx = nullptr;
  uint32_t (*read)(void *ctx, uint32_t address) = nullptr;
  void (*write)(void *ctx, uint32_t address, uint32_t value) = nullptr;
};

enum CeEvent : uint32_t { kCeNothing = 0, kCeReceived, kCeSent };

struct CeRing {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t entries = 0, words = 0;        // descriptors in the ring, 32-bit words per descriptor
  uint32_t r0 = 0, r2 = 0;                // the chip's register blocks of this ring
  uint32_t ringId = 0;
  uint32_t ours = 0;                      // our own pointer: the next slot we write (producer) or read (the status ring)
  uint32_t taken = 0;                     // producer rings: the next slot whose completion we have not taken yet
  volatile uint32_t *theirs = nullptr;    // where the chip writes its own pointer (a byte offset into the ring)
  uint64_t theirsBus = 0;
};

struct RingIrq {
  uint64_t address = 0;
  uint32_t vector = 0, batch = 0, timerUs = 0;
};

namespace cedetail {

inline void put32(uint8_t *at, uint32_t v)
{
  for (unsigned i = 0; i < 4; ++i) at[i] = uint8_t(v >> (8 * i));
}
inline uint32_t get32(const uint8_t *at)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < 4; ++i) v |= uint32_t(at[i]) << (8 * i);
  return v;
}
inline uint32_t load(const volatile uint32_t *at)
{
  if (!at) return 0;
  const uint32_t value = *at;
  dmaRmb();
  return value;
}

inline bool planRing(CeRing &r, Arena &arena, uint32_t entries, uint32_t words, uint32_t r0, uint32_t r2, uint32_t ringId,
                     uint8_t *pointers, uint64_t pointersBus, uint32_t &pointerIndex)
{
  const uint32_t bytes = entries * words * 4;
  if (!entries || (entries & (entries - 1)) || entries * words > kCeRingSizeMaxWords) return false;
  uint64_t bus = 0;
  uint8_t *va = arenaAlloc(arena, bytes, &bus);
  if (!va) return false;
  r.va = va;
  r.bus = bus;
  r.entries = entries;
  r.words = words;
  r.r0 = r0;
  r.r2 = r2;
  r.ringId = ringId;
  r.ours = 0;
  r.taken = 0;
  r.theirs = reinterpret_cast<volatile uint32_t *>(pointers + 4 * pointerIndex);
  r.theirsBus = pointersBus + 4 * pointerIndex;
  ++pointerIndex;
  return true;
}

inline void programRing(uint32_t &writes, const ChipIo &io, CeRing &r, bool hostProduces, const RingIrq &irq, bool idleLink = false)
{
  auto write = [&](uint32_t address, uint32_t value) {
    ++writes;
    io.write(io.ctx, address, value);
  };
  const uint32_t sizeWords = r.entries * r.words;
  r.ours = 0;
  r.taken = 0;
  if (r.theirs) *r.theirs = 0;
  if (irq.address) {
    write(r.r0 + kRingMsiAddrLo, uint32_t(irq.address & kRingAddrLowMask));
    write(r.r0 + kRingMsiAddrHi, (uint32_t(irq.address >> kRingAddrHiShift) & kRingBaseMsbAddrHi) | kRingMsiEnable);
    write(r.r0 + kRingMsiData, irq.vector);
  }
  write(r.r0, uint32_t(r.bus & kRingAddrLowMask));
  write(r.r0 + kRingBaseMsb,
        uint32_t((r.bus >> kRingAddrHiShift) & kRingBaseMsbAddrHi) | (sizeWords & kRingBaseMsbSizeMask) << kRingBaseMsbSizeShift);
  write(r.r0 + kRingId, (r.words & kRingIdEntrySizeMask) | (hostProduces ? 0u : (r.ringId & 0xffu) << kRingIdRingIdShift));
  const uint32_t timer = hostProduces ? irq.timerUs : irq.timerUs >> kDstRingIntTimerUnitShift;
  write(r.r0 + (hostProduces ? kSrcRingConsumerInt0 : kDstRingProducerInt), timer << kRingIntTimerShift | irq.batch * r.words);
  if (hostProduces) {
    write(r.r0 + kSrcRingConsumerInt1, 0);
    if (!idleLink) {
      write(r.r0 + kSrcRingTpAddrLo, uint32_t(r.theirsBus & kRingAddrLowMask));
      write(r.r0 + kSrcRingTpAddrHi, uint32_t(r.theirsBus >> kRingAddrHiShift));
    }
  } else {
    write(r.r0 + kDstRingHpAddrLo, uint32_t(r.theirsBus & kRingAddrLowMask));
    write(r.r0 + kDstRingHpAddrHi, uint32_t(r.theirsBus >> kRingAddrHiShift));
  }
  write(r.r2, 0);
  write(r.r2 + 4, 0);
  write(r.r0 + kRingMisc,
        kRingMiscEnable | (hostProduces ? kRingMiscLoopCountDisable : 0u) | (idleLink ? kRingMiscNoRingId : 0u));
}

inline uint32_t pointerOf(const CeRing &r, uint32_t slot) { return slot * r.words; }
inline uint32_t slotOf(const CeRing &r, uint32_t pointer)
{
  const uint32_t size = r.entries * r.words;
  return size ? (pointer % size) / r.words : 0;
}

inline uint32_t freeEntries(const CeRing &r)
{
  if (!r.entries) return 0;
  const uint32_t theirs = slotOf(r, load(r.theirs));
  const uint32_t used = (r.ours + r.entries - theirs) % r.entries;
  return r.entries - used - 1;
}

}  // namespace cedetail
}
