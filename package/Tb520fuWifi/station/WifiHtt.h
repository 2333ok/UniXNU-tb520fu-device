// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f Sm8750Wifi/WifiHtt.h. WCN7850 register map from Linux v6.16 ath12k.
#pragma once
#include <stdint.h>
#include "WifiHw.h"
#include "WifiMhi.h"

namespace lapissta {

struct HttRing {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t entries = 0, entryWords = 0;
  uint32_t htt = 0, kind = 0, radio = 0;      // what the set-up message says: its identifier, kind and radio field
  volatile uint32_t *head = nullptr, *tail = nullptr;
  uint64_t headBus = 0, tailBus = 0;
  uint32_t ours = 0;                          // the slot this host writes next (a ring it produces into) or reads next
  bool planned = false, announced = false;
};

constexpr unsigned kHttRings = 6;             // refill, two radio buffer rings, errors, two status rings
enum HttRingIndex : unsigned { kHttRefill = 0, kHttMacBuf0 = 1, kHttMacBuf1 = 2, kHttErrDst = 3, kHttStatus0 = 4, kHttStatus1 = 5 };

struct HttPeerMap {
  uint32_t type = 0, vdevId = 0, peerId = 0, hwPeerId = 0, astHash = 0;
  uint8_t mac[6] = {};
  bool unmapped = false, hasSearch = false;
};
constexpr unsigned kHttPeerMapsKept = 16;

struct HttRx {
  HttRing ring[kHttRings];
  HttPeerMap peer[kHttPeerMapsKept];   // the last kHttPeerMapsKept peer maps/unmaps, newest at (peerEvents - 1) % kHttPeerMapsKept
  uint32_t peerEvents = 0, peerUnmaps = 0;
  uint64_t refillBus[kRxRefillEntries] = {};
  uint8_t *refillVa[kRxRefillEntries] = {};   // level 8 reads the received frames out of them
  static_assert(kRxRefillEntries - 1 <= UINT16_MAX && kRxRefillEntries - 1 <= kRxBufCookieMask);
  uint16_t returned[kRxRefillEntries] = {};
  bool held[kRxRefillEntries] = {};
  uint32_t returnFirst = 0, returnCount = 0;
  uint64_t statusBus[kRxRadios][kRxMonStatusEntries] = {};
  uint32_t statusSlotBuffer[kRxRadios][kRxMonStatusEntries] = {};   // status ring slot -> which of its buffers sits there
  uint32_t rbm = kRxBufRbmFw;
  bool versionSeen = false;
  uint32_t versionMajor = 0, versionMinor = 0;
  uint32_t t2hMessages = 0, t2hTypes[8] = {}, t2hTypeCount = 0, peerMaps = 0;
  uint32_t refillPosted = 0, refillTaken = 0, statusRecycled = 0, errorsSeen = 0, macBufFilled[kRxRadios] = {};
  uint32_t announced = 0;
  bool errDstOwnedByDp = false;   // AWDL receives: the non-monitor destination ring is the data path's (dpAwdlRx)
};

namespace httdetail {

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
inline uint32_t load(volatile uint32_t *p)
{
  if (!p) return 0;
  const uint32_t v = *p;
  dmaRmb();
  return v;
}
inline void store(volatile uint32_t *p, uint32_t v)
{
  if (p) *p = v;
}

inline void putBuffer(uint8_t *entry, uint64_t bus, uint32_t rbm, uint32_t cookie)
{
  put32(entry, uint32_t(bus & 0xffffffffu));
  put32(entry + 4, uint32_t((bus >> 32) & kRxBufAddrHiMask) | (rbm & 0xfu) << kRxBufRbmShift |
                       (cookie & kRxBufCookieMask) << kRxBufCookieShift);
}

inline bool planRing(HttRing &r, Arena &arena, uint32_t entries, uint32_t entryWords, uint32_t htt, uint32_t kind,
                     uint32_t radio, uint8_t *pointers, uint64_t pointersBus, uint32_t &pointerIndex)
{
  uint64_t bus = 0;
  uint8_t *va = arenaAlloc(arena, entries * entryWords * 4, &bus);
  if (!va) return false;
  r.va = va;
  r.bus = bus;
  r.entries = entries;
  r.entryWords = entryWords;
  r.htt = htt;
  r.kind = kind;
  r.radio = radio;
  r.head = reinterpret_cast<volatile uint32_t *>(pointers + 4 * pointerIndex);
  r.headBus = pointersBus + 4 * pointerIndex;
  ++pointerIndex;
  r.tail = reinterpret_cast<volatile uint32_t *>(pointers + 4 * pointerIndex);
  r.tailBus = pointersBus + 4 * pointerIndex;
  ++pointerIndex;
  store(r.head, 0);
  store(r.tail, 0);
  r.ours = 0;
  r.planned = true;
  return true;
}

inline uint32_t slotOf(const HttRing &r, uint32_t words) { return r.entryWords ? (words / r.entryWords) % r.entries : 0; }

}  // namespace httdetail

inline bool httPlan(HttRx &rx, Arena &arena, bool rbmSw1)
{
  using namespace httdetail;
  renew(rx);
  rx.rbm = rbmSw1 ? kRxBufRbmSw1 : kRxBufRbmFw;
  uint64_t pointersBus = 0;
  uint8_t *pointers = arenaAlloc(arena, 4 * 2 * kHttRings, &pointersBus);
  if (!pointers) return false;
  uint32_t index = 0;
  if (!planRing(rx.ring[kHttRefill], arena, kRxRefillEntries, kRxBufEntryWords, kHttRingHost1ToFwRxbuf, kHttSwToSw, 0, pointers,
                pointersBus, index))
    return false;
  for (uint32_t radio = 0; radio < kRxRadios; ++radio)
    if (!planRing(rx.ring[kHttMacBuf0 + radio], arena, kRxMacBufEntries, kRxBufEntryWords, kHttRingRxdmaHostBuf, kHttSwToHw,
                  radio + 1, pointers, pointersBus, index))
      return false;
  if (!planRing(rx.ring[kHttErrDst], arena, kRxErrDstEntries, kRxDmaDstEntryWords, kHttRingRxdmaNonMonitorDest, kHttHwToSw, 1,
                pointers, pointersBus, index))
    return false;
  for (uint32_t radio = 0; radio < kRxRadios; ++radio)
    if (!planRing(rx.ring[kHttStatus0 + radio], arena, kRxMonStatusEntries, kRxBufEntryWords, kHttRingRxdmaMonitorStatus,
                  kHttSwToHw, radio + 1, pointers, pointersBus, index))
      return false;
  for (uint32_t i = 0; i + 1 < kRxRefillEntries; ++i)
    if (!(rx.refillVa[i] = arenaAlloc(arena, kRxBufferBytes, &rx.refillBus[i]))) return false;
  for (uint32_t radio = 0; radio < kRxRadios; ++radio)
    for (uint32_t i = 0; i + 1 < kRxMonStatusEntries; ++i)
      if (!arenaAlloc(arena, kRxBufferBytes, &rx.statusBus[radio][i])) return false;
  return true;
}

inline void httFill(HttRx &rx)
{
  using namespace httdetail;
  HttRing &refill = rx.ring[kHttRefill];
  for (uint32_t i = 0; i + 1 < refill.entries; ++i) {
    putBuffer(refill.va + i * refill.entryWords * 4, rx.refillBus[i], rx.rbm, i);
    ++rx.refillPosted;
  }
  refill.ours = refill.entries - 1;
  dmaWmb();
  store(refill.head, refill.ours * refill.entryWords);
  for (uint32_t radio = 0; radio < kRxRadios; ++radio) {
    HttRing &status = rx.ring[kHttStatus0 + radio];
    for (uint32_t i = 0; i + 1 < status.entries; ++i) {
      putBuffer(status.va + i * status.entryWords * 4, rx.statusBus[radio][i], rx.rbm, 0x80000u | radio << 12 | i);
      rx.statusSlotBuffer[radio][i] = i;
    }
    status.ours = status.entries - 1;
    dmaWmb();
    store(status.head, status.ours * status.entryWords);
  }
}

inline uint32_t httBuildSrngSetup(uint8_t *at, uint32_t capacity, const HttRing &r)
{
  using namespace httdetail;
  const uint32_t bytes = kHttSrngSetupWords * 4;
  if (!at || capacity < bytes || !r.planned) return 0;
  for (uint32_t i = 0; i < bytes; ++i) at[i] = 0;
  put32(at + 0, kHttMsgSrngSetup | (r.radio & 0xffu) << 8 | (r.htt & 0xffu) << 16 | (r.kind & 0xffu) << 24);
  put32(at + 4, uint32_t(r.bus & 0xffffffffu));
  put32(at + 8, uint32_t(r.bus >> 32));
  put32(at + 12, ((r.entries * r.entryWords) & 0xffffu) | (r.entryWords & 0xffu) << 16 |
                     (r.kind == kHttSwToHw ? kHttSrngLoopCountDisable : 0u));
  put32(at + 16, uint32_t(r.headBus & 0xffffffffu));
  put32(at + 20, uint32_t(r.headBus >> 32));
  put32(at + 24, uint32_t(r.tailBus & 0xffffffffu));
  put32(at + 28, uint32_t(r.tailBus >> 32));
  return bytes;
}

inline uint32_t httBuildVersionReq(uint8_t *at, uint32_t capacity)
{
  using namespace httdetail;
  if (!at || capacity < 8) return 0;
  put32(at, kHttMsgVersionReq);
  put32(at + 4, kHttOptionTclMetadataVersion | kHttOptionTclMetadataLength << 8 | kHttTclMetadataV2 << 16);
  return 8;
}

inline void httReceive(HttRx &rx, const uint8_t *payload, uint32_t length)
{
  using namespace httdetail;
  if (!payload || length < 4) return;
  ++rx.t2hMessages;
  const uint32_t word0 = get32(payload);
  const uint32_t type = word0 & 0xffu;
  bool known = false;
  for (uint32_t i = 0; i < rx.t2hTypeCount; ++i) known = known || rx.t2hTypes[i] == type;
  if (!known && rx.t2hTypeCount < sizeof rx.t2hTypes / sizeof rx.t2hTypes[0]) rx.t2hTypes[rx.t2hTypeCount++] = type;
  if (type == kHttT2hVersionConf) {
    rx.versionSeen = true;
    rx.versionMinor = (word0 >> 8) & 0xffu;
    rx.versionMajor = (word0 >> 16) & 0xffu;
  } else if (type == kHttT2hPeerMap || type == kHttT2hPeerMap2 || type == kHttT2hPeerMap3 || type == kHttT2hPeerUnmap ||
             type == kHttT2hPeerUnmap2) {
    if (length < 12) return;
    const bool unmap = type == kHttT2hPeerUnmap || type == kHttT2hPeerUnmap2;
    HttPeerMap &p = rx.peer[rx.peerEvents % kHttPeerMapsKept];
    renew(p);
    p.type = type;
    p.unmapped = unmap;
    p.vdevId = (word0 >> 8) & 0xffu;
    p.peerId = (word0 >> 16) & 0xffffu;
    const uint32_t lo = get32(payload + 4), word2 = get32(payload + 8);
    for (unsigned i = 0; i < 4; ++i) p.mac[i] = uint8_t(lo >> (8 * i));
    p.mac[4] = uint8_t(word2 & 0xffu);
    p.mac[5] = uint8_t((word2 >> 8) & 0xffu);
    if (!unmap) {
      const uint32_t word3 = length >= 16 ? get32(payload + 12) : 0;
      if (type == kHttT2hPeerMap3) {
        p.hwPeerId = word3 & 0xffffu;
        p.astHash = word3 >> 16;
      } else {
        p.hwPeerId = (word2 >> 16) & 0xffffu;
        p.astHash = type == kHttT2hPeerMap2 ? (word3 & 0xffffu) : 0;
      }
      p.hasSearch = type != kHttT2hPeerMap && length >= 16;
      ++rx.peerMaps;
    } else {
      ++rx.peerUnmaps;
    }
    ++rx.peerEvents;
  }
}

inline uint32_t httRefillFree(const HttRx &rx)
{
  using namespace httdetail;
  const HttRing &r = rx.ring[kHttRefill];
  if (!r.planned || !r.entries) return 0;
  const uint32_t tail = r.announced ? slotOf(r, load(r.tail)) : 0;
  const uint32_t used = (r.ours + r.entries - tail) % r.entries;
  return r.entries - 1 - used;
}

inline bool httRefillReturn(HttRx &rx, uint32_t cookie, uint64_t bus)
{
  if (cookie + 1 >= kRxRefillEntries || !bus || bus != rx.refillBus[cookie] || rx.held[cookie]) return false;
  if (rx.errDstOwnedByDp && rx.refillVa[cookie]) httdetail::put32(rx.refillVa[cookie] + kRxDescInfo14, 0u);
  rx.held[cookie] = true;
  rx.returned[(rx.returnFirst + rx.returnCount++) % kRxRefillEntries] = uint16_t(cookie);
  return true;
}

inline uint32_t httRefillFlush(HttRx &rx, bool *deferred = nullptr)
{
  using namespace httdetail;
  if (deferred) *deferred = false;
  if (!rx.returnCount) return 0;
  HttRing &r = rx.ring[kHttRefill];
  if (!r.planned) return 0;
  const uint32_t free = httRefillFree(rx);
  if (deferred && rx.returnCount > free) *deferred = true;
  const uint32_t count = rx.returnCount < free ? rx.returnCount : free;
  for (uint32_t i = 0; i < count; ++i) {
    const uint16_t cookie = rx.returned[rx.returnFirst];
    rx.returnFirst = (rx.returnFirst + 1) % kRxRefillEntries;
    rx.held[cookie] = false;
    if (rx.errDstOwnedByDp && rx.refillVa[cookie]) {
      put32(rx.refillVa[cookie] + kRxDescInfo14, 0u);
      put32(rx.refillVa[cookie] + kRxDescMpduInfo4, 0u);
    }
    putBuffer(r.va + r.ours * r.entryWords * 4, rx.refillBus[cookie], rx.rbm, cookie);
    r.ours = (r.ours + 1) % r.entries;
  }
  if (count) {
    dmaMb();
    store(r.head, r.ours * r.entryWords);
    rx.refillPosted += count;
    rx.returnCount -= count;
  }
  return count;
}

inline const HttPeerMap *httPeerMapOf(const HttRx &rx, uint32_t vdevId, const uint8_t *mac)
{
  const uint32_t kept = rx.peerEvents < kHttPeerMapsKept ? rx.peerEvents : kHttPeerMapsKept;
  for (uint32_t i = 0; i < kept; ++i) {
    const HttPeerMap &p = rx.peer[(rx.peerEvents - 1 - i) % kHttPeerMapsKept];
    bool same = p.vdevId == vdevId || p.unmapped;   // an unmap names no device
    for (unsigned k = 0; k < 6 && same; ++k) same = p.mac[k] == mac[k];
    if (same) return p.unmapped ? nullptr : &p;
  }
  return nullptr;
}

inline void httTurn(HttRx &rx)
{
  using namespace httdetail;
  HttRing &refill = rx.ring[kHttRefill];
  if (refill.announced) {
    const uint32_t tail = slotOf(refill, load(refill.tail));
    rx.refillTaken = tail;   // how far the firmware has read (it wraps only after the whole ring)
  }
  for (uint32_t radio = 0; radio < kRxRadios; ++radio) {
    HttRing &status = rx.ring[kHttStatus0 + radio];
    if (!status.announced) continue;
    const uint32_t tail = slotOf(status, load(status.tail));
    uint32_t moved = 0;
    while ((status.ours + 1) % status.entries != tail) {
      const uint32_t takenSlot = (status.ours + 1) % status.entries;
      const uint32_t buffer = rx.statusSlotBuffer[radio][takenSlot];
      putBuffer(status.va + status.ours * status.entryWords * 4, rx.statusBus[radio][buffer % (kRxMonStatusEntries - 1)],
                rx.rbm, 0x80000u | radio << 12 | buffer);
      rx.statusSlotBuffer[radio][status.ours] = buffer;
      status.ours = (status.ours + 1) % status.entries;
      ++moved;
      if (moved == status.entries) break;
    }
    if (moved) {
      dmaWmb();
      store(status.head, status.ours * status.entryWords);
      rx.statusRecycled += moved;
    }
  }
  HttRing &errors = rx.ring[kHttErrDst];
  if (errors.announced && !rx.errDstOwnedByDp) {
    const uint32_t head = slotOf(errors, load(errors.head));
    if (head != errors.ours) {
      rx.errorsSeen += (head + errors.entries - errors.ours) % errors.entries;
      errors.ours = head;
      dmaMb();
      store(errors.tail, errors.ours * errors.entryWords);
    }
  }
  for (uint32_t radio = 0; radio < kRxRadios; ++radio) {
    const HttRing &mac = rx.ring[kHttMacBuf0 + radio];
    if (mac.announced) rx.macBufFilled[radio] = slotOf(mac, load(mac.head));
  }
}

}  // namespace lapissta
