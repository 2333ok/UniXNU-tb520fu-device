// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f drivers/soc/wifi/Sm8750Wifi/WifiChannels.h.
// WCN7850 IPCR geometry from UniXNU-tb710fu@4c507c1 drivers/Ath12kWifi/src/nw_mhi.c.
// The channel contexts live inside the same arrays published before AMSS.
#pragma once
#include "WifiMhi.h"
#include "WifiDma.h"

namespace LapisWifi {
using MhiIo = Tb520fuWifiMhiIo;
constexpr uint32_t kMhiEventRings = 2, kMhiCommandElements = 8, kMhiElement = 16;
constexpr uint32_t kMhiErdbOff = TB520FU_WIFI_MHI_ERDB;
struct Arena {
    uint8_t *va;
    uint32_t next, limit;
};

inline uint8_t *arenaAlloc(Arena &a, uint32_t n, uint64_t *bus)
{
    if (!n || a.next > a.limit || n > a.limit - a.next) return nullptr;
    // Sm8750Wifi/WifiMhi.h arenaAlign: align the bus address, not the VA.
    // Keep small allocations on separate SMMU pages.
    uint64_t align = 4096;
    while (align < n) align <<= 1;
    const uint64_t addr = (uint64_t(base) + a.next + align - 1) & ~(align - 1);
    const uint64_t end = addr - base + ((uint64_t(n) + 4095) & ~4095ull);
    if (!a.va || !bus || end > a.limit) return nullptr;
    *bus = addr;
    auto *ptr = a.va + (addr - base);
    a.next = uint32_t(end);
    return ptr;
}

struct MhiContexts {
    uint8_t *va, *eventVa[2];
    uint64_t bus, commandBus, acked[2], eventBus[2];
    uint32_t eventBytes[2], evOff, cmdOff, acks;
};
inline uint8_t *mhiChannelCtx(MhiContexts &c, unsigned n) { return c.va + 44*n; }
inline uint8_t *mhiEventCtx(MhiContexts &c, unsigned n) { return c.va + c.evOff + 44*n; }
inline uint8_t *mhiCommandCtx(MhiContexts &c) { return c.va + c.cmdOff; }
inline void dmaRmb()
{
#if defined(__aarch64__)
  __asm__ volatile("dmb oshld" ::: "memory");
#else
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}
inline void dmaWmb()
{
#if defined(__aarch64__)
  __asm__ volatile("dmb oshst" ::: "memory");
#else
  __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}
inline void dmaMb()
{
#if defined(__aarch64__)
  __asm__ volatile("dmb osh" ::: "memory");
#else
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}
namespace mhidetail {
inline uint64_t load64(const uint8_t *at)
{
  uint64_t v = 0;
#if defined(__aarch64__)
  __asm__ volatile("ldr %0, [%1]" : "=r"(v) : "r"(at) : "memory");
#else
  __builtin_memcpy(&v, at, sizeof v);
#endif
  dmaRmb();
  return v;
}
inline void store64(uint8_t *at, uint64_t v)
{
#if defined(__aarch64__)
  __asm__ volatile("str %0, [%1]" : : "r"(v), "r"(at) : "memory");
#else
  __builtin_memcpy(at, &v, sizeof v);
#endif
}
}
constexpr uint32_t kMhiChdbOff = 0x18, kMhiCrdbLo = 0x70, kMhiCrdbHi = 0x74;
// A ring element (TRE) is 16 bytes: a 64-bit pointer and two words. The words' fields:
//   transfer:  word0 = length (15:0); word1 = type 2 (23:16) | bei (10) | ieot (9) | ieob (8) | chain (0)
//   command:   word1 = channel (31:24) | command (23:16); start channel = 18, stop = 17, reset = 16
//   event:     word0 = code (31:24) | length (15:0) — for a state change or an execution environment event the new value is in
//              31:24 instead; word1 = channel (31:24) | type (23:16); transfer completion 0x22, command completion 0x21,
//              state change 0x20, execution environment change 0x40. Completion codes: 1 success, 2 end of transfer, 3 the
//              buffer overflowed, 4 end of block, 5 out of buffers, 6 the channel went back to doorbell mode, 0x10 undefined
//              error, 0x11 a bad element.
//   An event's pointer: a command completion's is the command element's bus address on the command ring; a TRANSFER
//   completion's is the bus address of the transfer ring ELEMENT it completes — never the buffer that element names. The host
//   finds its buffer through the element (the MHI host keeps a buffer record per element and walks its own read pointer up to
//   the one the event names). An event with code 5 or 6 completes nothing: the host rings that channel's doorbell again if it
//   has elements the chip has not taken.
constexpr uint32_t kTreTypeTransfer = 2, kTreCmdStart = 18, kTreCmdStop = 17, kTreCmdReset = 16;
constexpr uint32_t kEvTypeTransfer = 0x22, kEvTypeCmdCompletion = 0x21, kEvTypeStateChange = 0x20, kEvTypeEeChange = 0x40;
constexpr uint32_t kEvCodeSuccess = 1, kEvCodeEot = 2, kEvCodeOverflow = 3, kEvCodeEob = 4, kEvCodeOob = 5, kEvCodeDbMode = 6;
constexpr uint32_t kEvCodeUndefined = 0x10, kEvCodeBadTre = 0x11;
constexpr uint32_t kTreIeot = 1u << 9, kTreIeob = 1u << 8, kTreChain = 1u << 0, kTreBei = 1u << 10;
// A channel context's words: configuration (channel state 7:0, burst mode 9:8, poll configuration 15:10), type (1 outbound to the
// device, 2 inbound), the event ring it reports on; then base, length, read and write pointers (64-bit each).
constexpr uint32_t kChanCfg = 0, kChanType = 4, kChanErIndex = 8, kChanRBase = 12, kChanRLen = 20, kChanRp = 28, kChanWp = 36;
constexpr uint32_t kChanStateDisabled = 0, kChanStateEnabled = 1, kChanStateRunning = 2;
constexpr uint32_t kChanBurstDisable = 2;   // in the burst mode field (9:8)
constexpr uint32_t kChanTypeOutbound = 1, kChanTypeInbound = 2;
// The two IPC router channels of this chip family, and how the vendor's own host sizes them: channel 20 carries packets to the
// device, 21 carries them back, 64 elements each, both reporting on the second event ring (the 256-element one level 4 already
// programs), burst mode disabled, and a receive buffer of 8 KiB per element (facts of the chip's MHI configuration).
constexpr uint32_t kChanIpcrOut = 20, kChanIpcrIn = 21;
constexpr uint32_t kIpcrElements = 64, kIpcrBufferBytes = 8 * 1024;
constexpr uint32_t kIpcrEventRing = 1;      // the data ring of WifiMhi.h's two
constexpr uint32_t kIpcrOutBuffers = 4;     // ours: at most one QMI request is in flight, three spare
constexpr uint32_t kIpcrRxBuffers = kIpcrElements - 1;   // a transfer ring is never filled completely: one element stays free

constexpr int8_t kIpcrNoBuffer = -1;

struct ChanRing {
  uint8_t *va = nullptr, *ctx = nullptr;
  uint64_t bus = 0;
  uint32_t chan = 0, elements = 0, wp = 0;   // wp: the element we fill next (the chip reads up to it)
  uint32_t rp = 0;                           // the oldest element the chip has not completed (ours, moved by its events)
  int8_t slot[kIpcrElements];                // the buffer each element carries (an index into rx or tx), kIpcrNoBuffer: none
  // for the log: transfer completions seen on this channel, the last one's code and length, doorbells rung
  uint32_t events = 0, lastCode = 0, lastLength = 0, doorbells = 0;
};

struct IpcrBuffer {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t bytes = 0, length = 0;
  bool busy = false;
};

enum IpcrEvent : uint32_t { kIpcrNothing = 0, kIpcrPacket, kIpcrTxDone, kIpcrCommand, kIpcrState, kIpcrEe };

struct Ipcr {
  ChanRing out, in;
  ChanRing cmd;                                  // the primary command ring level 4 planned
  IpcrBuffer rx[kIpcrRxBuffers];
  IpcrBuffer tx[kIpcrOutBuffers];
  uint32_t chdb = 0, erdb = 0, reglen = 0;
  bool started[2] = {false, false};               // the two channels' start commands completed
  uint64_t cmdPending = 0;                        // bus address of the command element waiting for its completion
  uint32_t cmdChannel = 0;
  // counters and the last things seen, for the log
  uint32_t sent = 0, received = 0, txDone = 0, commands = 0, commandErrors = 0, states = 0, ees = 0, dropped = 0, refused = 0;
  uint32_t dbModes = 0, transferErrors = 0, skipped = 0;   // doorbell-mode events, error codes, completed elements not delivered
  uint32_t lastState = 0, lastEe = 0, lastCode = 0;
  const char *error = nullptr;
};

namespace ipcrdetail {
inline void put32(uint8_t *at, uint32_t v)
{
  for (unsigned i = 0; i < 4; ++i) at[i] = uint8_t(v >> (8 * i));
}
inline void put64(uint8_t *at, uint64_t v)
{
  put32(at, uint32_t(v));
  put32(at + 4, uint32_t(v >> 32));
}
inline uint32_t get32(const uint8_t *at)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < 4; ++i) v |= uint32_t(at[i]) << (8 * i);
  return v;
}
inline uint64_t get64(const uint8_t *at)
{
  return uint64_t(get32(at)) | uint64_t(get32(at + 4)) << 32;
}
// A doorbell is a 64-bit address written as two words, the high half first (the chip latches on the low half).
inline void doorbell(const MhiIo &io, uint32_t reg, uint64_t value)
{
  dmaWmb();
  io.write(io.ctx, reg + 4, uint32_t(value >> 32));
  io.write(io.ctx, reg, uint32_t(value));
}
inline void element(uint8_t *at, uint64_t ptr, uint32_t word0, uint32_t word1)
{
  put64(at, ptr);
  put32(at + 8, word0);
  put32(at + 12, word1);
}
}  // namespace ipcrdetail

// The rings and buffers out of the arena (each ring aligned to its own 1 KiB length by the arena's rule), and the two channel
// contexts with their fixed fields only: state disabled, burst mode disabled, the type and the event ring, no ring yet. The command
// ring is the one level 4 planned (its address comes from the contexts). False when the arena has no room for all of it.
inline bool ipcrPlan(Ipcr &p, Arena &arena, MhiContexts &contexts)
{
  using namespace ipcrdetail;
  if (!contexts.va || !arena.va) return false;
  const uint32_t ringBytes = kIpcrElements * kMhiElement;
  struct Setup { ChanRing *ring; uint32_t chan, type; };
  const Setup setup[2] = {{&p.out, kChanIpcrOut, kChanTypeOutbound}, {&p.in, kChanIpcrIn, kChanTypeInbound}};
  for (const Setup &s : setup) {
    uint64_t bus = 0;
    uint8_t *va = arenaAlloc(arena, ringBytes, &bus);
    if (!va) return false;
    s.ring->va = va;
    s.ring->bus = bus;
    s.ring->chan = s.chan;
    s.ring->elements = kIpcrElements;
    s.ring->wp = s.ring->rp = 0;
    for (int8_t &e : s.ring->slot) e = kIpcrNoBuffer;
    s.ring->ctx = mhiChannelCtx(contexts, s.chan);
    put32(s.ring->ctx + kChanCfg, kChanStateDisabled | kChanBurstDisable << 8);
    put32(s.ring->ctx + kChanType, s.type);
    put32(s.ring->ctx + kChanErIndex, kIpcrEventRing);
  }
  for (IpcrBuffer &b : p.rx) {
    b.va = arenaAlloc(arena, kIpcrBufferBytes, &b.bus);
    if (!b.va) return false;
    b.bytes = kIpcrBufferBytes;
  }
  for (IpcrBuffer &b : p.tx) {
    b.va = arenaAlloc(arena, kIpcrBufferBytes, &b.bus);
    if (!b.va) return false;
    b.bytes = kIpcrBufferBytes;
  }
  // The primary command ring is level 4's: its context on the page mhiContextsPlan gave it, its elements where it put them.
  p.cmd.ctx = mhiCommandCtx(contexts);
  p.cmd.va = contexts.va + uint32_t(contexts.commandBus - contexts.bus);
  p.cmd.bus = contexts.commandBus;
  p.cmd.elements = kMhiCommandElements;
  p.cmd.wp = 0;
  return true;
}

// A channel about to be started: its ring into its context (base, length, both pointers at the base) and the state enabled, the
// burst mode and the other fixed fields kept, as the MHI host prepares a channel right before its start command.
inline bool ipcrPrepare(ChanRing &r)
{
  using namespace ipcrdetail;
  if (!r.ctx || !r.va) return false;
  r.wp = r.rp = 0;
  for (int8_t &e : r.slot) e = kIpcrNoBuffer;
  put64(r.ctx + kChanRBase, r.bus);
  put64(r.ctx + kChanRLen, uint64_t(r.elements) * kMhiElement);
  put64(r.ctx + kChanRp, r.bus);
  put64(r.ctx + kChanWp, r.bus);
  put32(r.ctx + kChanCfg, (get32(r.ctx + kChanCfg) & ~0xffu) | kChanStateEnabled);
  return true;
}

// The doorbell arrays, checked against the register space the owner mapped. False (and `error` set) when the chip reports them
// outside it, which would mean the register layout is not the one level 4 read.
inline bool ipcrOpen(Ipcr &p, const MhiIo &io, uint32_t reglen)
{
  p.reglen = reglen;
  p.chdb = io.read(io.ctx, kMhiChdbOff);
  p.erdb = io.read(io.ctx, kMhiErdbOff);
  const bool good = reglen >= 1024 && p.chdb >= 0x100 && !(p.chdb & 7) &&
                    p.chdb <= reglen - 8 * 128 && p.erdb >= 0x100 &&
                    !(p.erdb & 7) && p.erdb <= reglen - 8 * kMhiEventRings;
  if (!good) {
    p.error = "the channel or event doorbells are outside the register space";
    return false;
  }
  return true;
}

// One command on the primary command ring (one at a time: level 5 only ever starts two channels).
inline bool ipcrCommand(Ipcr &p, const MhiIo &io, uint32_t channel, uint32_t command)
{
  using namespace ipcrdetail;
  if (p.cmdPending) {
    p.error = "a command is already in flight";
    return false;
  }
  const uint64_t at = p.cmd.bus + uint64_t(p.cmd.wp) * kMhiElement;
  element(p.cmd.va + p.cmd.wp * kMhiElement, 0, 0, channel << 24 | command << 16);
  p.cmd.wp = (p.cmd.wp + 1) % p.cmd.elements;
  const uint64_t wp = p.cmd.bus + uint64_t(p.cmd.wp) * kMhiElement;
  dmaWmb();
  mhidetail::store64(p.cmd.ctx + kChanWp, wp);
  doorbell(io, kMhiCrdbLo, wp);
  p.cmdPending = at;
  p.cmdChannel = channel;
  return true;
}

// One of the two channels started: prepared (its ring and the enabled state), then its start command. False when nothing was
// queued (`error` says why).
inline bool ipcrStart(Ipcr &p, const MhiIo &io, uint32_t channel)
{
  ChanRing *r = channel == kChanIpcrOut ? &p.out : channel == kChanIpcrIn ? &p.in : nullptr;
  if (!r || !r->ctx || !r->va) {
    p.error = "not one of the two planned channels";
    return false;
  }
  if (p.cmdPending) {
    p.error = "a command is already in flight";
    return false;
  }
  ipcrPrepare(*r);
  // The ring starts empty: whatever its elements carried is the host's again (an inbound buffer is posted only once the start
  // has completed, ipcrPostRx; an outbound one only on a running channel, ipcrSubmitTx).
  if (r == &p.in) {
    p.started[1] = false;
    for (IpcrBuffer &b : p.rx) b.busy = false;
  } else {
    p.started[0] = false;
  }
  return ipcrCommand(p, io, channel, kTreCmdStart);
}

// What the MHI host does when the device reports M0 in mission mode: every event ring's doorbell rung again with the write pointer
// its context holds, the command ring's when a command waits, and each running channel's. Returns the number of doorbells.
inline unsigned ipcrRingAll(Ipcr &p, MhiContexts &contexts, const MhiIo &io)
{
  using namespace ipcrdetail;
  if (!contexts.va || !p.erdb || !p.chdb) return 0;
  unsigned rung = 0;
  for (unsigned r = 0; r < kMhiEventRings; ++r, ++rung) doorbell(io, p.erdb + 8 * r, get64(mhiEventCtx(contexts, r) + 36));
  if (p.cmdPending) {
    doorbell(io, kMhiCrdbLo, get64(p.cmd.ctx + kChanWp));
    ++rung;
  }
  if (p.started[0]) {
    doorbell(io, p.chdb + 8 * kChanIpcrOut, get64(p.out.ctx + kChanWp));
    ++rung;
  }
  if (p.started[1]) {
    doorbell(io, p.chdb + 8 * kChanIpcrIn, get64(p.in.ctx + kChanWp));
    ++rung;
  }
  return rung;
}

// How many elements of a ring the chip still owes a completion for.
inline uint32_t ipcrOutstanding(const ChanRing &r)
{
  return r.elements ? (r.wp + r.elements - r.rp) % r.elements : 0;
}

// The element a transfer completion's pointer names, -1 when it is not one of this ring's elements.
inline int ipcrSlotOf(const ChanRing &r, uint64_t ptr)
{
  const uint64_t bytes = uint64_t(r.elements) * kMhiElement;
  if (!r.elements || ptr < r.bus || ptr >= r.bus + bytes || (ptr - r.bus) % kMhiElement) return -1;
  return int((ptr - r.bus) / kMhiElement);
}

// Every free receive buffer on the inbound ring (one element always stays free, so at most kIpcrRxBuffers are posted), then one
// doorbell; only on a running inbound channel (its start completed). Returns how many were posted.
inline unsigned ipcrPostRx(Ipcr &p, const MhiIo &io)
{
  using namespace ipcrdetail;
  if (!p.started[1] || !p.in.va || !p.in.ctx || !p.chdb) return 0;
  unsigned posted = 0;
  for (uint32_t i = 0; i < kIpcrRxBuffers; ++i) {
    IpcrBuffer &b = p.rx[i];
    if (b.busy || !b.va) continue;
    const uint32_t slot = p.in.wp, next = (slot + 1) % p.in.elements;
    if (next == p.in.rp) break;   // the ring is full
    element(p.in.va + slot * kMhiElement, b.bus, b.bytes & 0xffffu, kTreTypeTransfer << 16 | kTreIeot);
    p.in.slot[slot] = int8_t(i);
    b.busy = true;
    b.length = 0;
    p.in.wp = next;
    ++posted;
  }
  if (!posted) return 0;
  const uint64_t wp = p.in.bus + uint64_t(p.in.wp) * kMhiElement;
  dmaMb();
  mhidetail::store64(p.in.ctx + kChanWp, wp);
  doorbell(io, p.chdb + 8 * kChanIpcrIn, wp);
  ++p.in.doorbells;
  return posted;
}

// How many receive buffers the chip holds (posted, not completed).
inline unsigned ipcrRxPosted(const Ipcr &p)
{
  unsigned n = 0;
  for (const IpcrBuffer &b : p.rx) n += b.busy ? 1 : 0;
  return n;
}

// A free outbound buffer to build a packet in (its bus address is the chip's); -1 when all four are in flight. The buffer is
// held from here until the chip's completion event frees it, so that nothing can hand out the same buffer twice — the owner
// builds a message in it over several calls (a download reads a file into it) while the router may need one of its own.
inline int ipcrClaimTx(Ipcr &p)
{
  for (unsigned i = 0; i < kIpcrOutBuffers; ++i)
    if (!p.tx[i].busy && p.tx[i].va) {
      p.tx[i].busy = true;
      p.tx[i].length = 0;
      return int(i);
    }
  ++p.refused;
  return -1;
}

// A claim the owner decided not to use.
inline void ipcrReleaseTx(Ipcr &p, unsigned index)
{
  if (index < kIpcrOutBuffers) p.tx[index].busy = false;
}

// The claimed buffer, `length` bytes of it, on the outbound ring; one doorbell. False when it was not claimed or the ring is
// full (the claim is then given back).
inline bool ipcrSubmitTx(Ipcr &p, const MhiIo &io, unsigned index, uint32_t length)
{
  using namespace ipcrdetail;
  if (index >= kIpcrOutBuffers || !p.tx[index].va || !p.tx[index].busy || !length || length > p.tx[index].bytes) return false;
  if (!p.started[0] || !p.out.va || !p.out.ctx) {   // not a running channel: nothing would ever complete it
    ipcrReleaseTx(p, index);
    return false;
  }
  const uint32_t slot = p.out.wp, next = (slot + 1) % p.out.elements;
  if (next == p.out.rp) {   // the ring would look empty to the chip again
    ipcrReleaseTx(p, index);
    return false;
  }
  element(p.out.va + slot * kMhiElement, p.tx[index].bus, length & 0xffffu, kTreTypeTransfer << 16 | kTreIeot);
  p.out.slot[slot] = int8_t(index);
  p.tx[index].length = length;
  p.out.wp = next;
  const uint64_t wp = p.out.bus + uint64_t(next) * kMhiElement;
  dmaWmb();
  mhidetail::store64(p.out.ctx + kChanWp, wp);
  doorbell(io, p.chdb + 8 * kChanIpcrOut, wp);
  ++p.out.doorbells;
  ++p.sent;
  return true;
}

// One event ring walked: every element the chip wrote since the last walk is handed to `deliver(kind, chan, code, length, va)`
// (va is the receive buffer for a packet, null otherwise), then the elements are given back to the chip (one doorbell). Returns how
// many events were seen. A received buffer is recycled by the caller's own ipcrPostRx after it has used the packet.
template <class Deliver>
inline unsigned ipcrPollRing(Ipcr &p, MhiContexts &contexts, const MhiIo &io, unsigned ring, Deliver deliver)
{
  using namespace ipcrdetail;
  if (ring >= kMhiEventRings || !contexts.va || !p.erdb) return 0;
  uint8_t *ctx = mhiEventCtx(contexts, ring);
  const uint64_t base = contexts.eventBus[ring], length = contexts.eventBytes[ring], rp = mhidetail::load64(ctx + 28);
  if (!length || rp < base || rp >= base + length || (rp - base) % kMhiElement) {
    p.error = "invalid event RP"; ++p.dropped;
    return 0;
  }
  unsigned seen = 0;
  uint64_t at = contexts.acked[ring];
  if (at < base || at >= base + length) at = base;
  while (at != rp && seen < kIpcrElements + kMhiCommandElements + 8) {
    const uint8_t *e = contexts.eventVa[ring] + (at - base);
    const uint64_t ptr = get64(e);
    const uint32_t word0 = get32(e + 8), word1 = get32(e + 12);
    const uint32_t type = (word1 >> 16) & 0xffu, chan = (word1 >> 24) & 0xffu;
    const uint32_t code = (word0 >> 24) & 0xffu, len = word0 & 0xffffu;
    switch (type) {
    case kEvTypeTransfer: {
      if (ring != kIpcrEventRing) { p.error = "transfer on control ring"; break; }
      p.lastCode = code;
      ChanRing *r = chan == kChanIpcrIn ? &p.in : chan == kChanIpcrOut ? &p.out : nullptr;
      if (!r || !r->elements) {
        ++p.dropped;
        break;
      }
      ++r->events;
      r->lastCode = code;
      r->lastLength = len;
      if (code == kEvCodeDbMode || code == kEvCodeOob) {
        // The channel is back in doorbell mode (or ran out of elements): nothing completed; the MHI host rings it again when it
        // has elements the chip has not taken.
        ++p.dbModes;
        if (r->wp != r->rp) {
          doorbell(io, p.chdb + 8 * r->chan, r->bus + uint64_t(r->wp) * kMhiElement);
          ++r->doorbells;
        }
        break;
      }
      const int slot = ipcrSlotOf(*r, ptr);
      if (slot < 0 || (uint32_t(slot) + r->elements - r->rp) % r->elements >= ipcrOutstanding(*r)) {   // not one the chip holds
        ++p.dropped;
        break;
      }
      const bool good = code == kEvCodeEot || code == kEvCodeEob || code == kEvCodeSuccess;
      if (!good) ++p.transferErrors;
      // Every element from our read pointer up to the one the event names is complete. With a completion asked for per element
      // (IEOT) the chip names each; a longer walk means completions were merged, and only the named element's length is known:
      // the others are given back without being delivered.
      for (;;) {
        const uint32_t at = r->rp;
        const int index = r->slot[at];
        r->slot[at] = kIpcrNoBuffer;
        r->rp = (at + 1) % r->elements;
        const bool named = at == uint32_t(slot);
        if (r == &p.in) {
          if (index >= 0 && uint32_t(index) < kIpcrRxBuffers) {
            IpcrBuffer &b = p.rx[index];
            b.busy = false;
            if (named && good && len <= b.bytes) {
              b.length = len;
              ++p.received;
              deliver(kIpcrPacket, chan, code, len, b.va);
            } else {
              ++p.skipped;
            }
          }
        } else if (index >= 0 && uint32_t(index) < kIpcrOutBuffers) {
          IpcrBuffer &b = p.tx[index];
          b.busy = false;
          ++p.txDone;
          deliver(kIpcrTxDone, chan, code, len, b.va);
        }
        if (named) break;
      }
      break;
    }
    case kEvTypeCmdCompletion:
      ++p.commands;
      p.lastCode = code;
      if (!ring && p.cmdPending && ptr == p.cmdPending) {
        p.cmdPending = 0;
        if (code == kEvCodeSuccess) {
          if (p.cmdChannel == kChanIpcrOut) p.started[0] = true;
          if (p.cmdChannel == kChanIpcrIn) p.started[1] = true;
        } else {
          ++p.commandErrors;
        }
      } else {
        ++p.dropped;
      }
      deliver(kIpcrCommand, p.cmdChannel, code, 0, nullptr);
      break;
    case kEvTypeStateChange:
      ++p.states;
      p.lastState = code;
      deliver(kIpcrState, chan, code, 0, nullptr);
      break;
    case kEvTypeEeChange:
      ++p.ees;
      p.lastEe = code;
      deliver(kIpcrEe, chan, code, 0, nullptr);
      break;
    default:
      ++p.dropped;
      break;
    }
    ++seen;
    at += kMhiElement;
    if (at >= base + length) at = base;
  }
  if (seen) {
    contexts.acked[ring] = at;
    const uint64_t give = at == base ? base + length - kMhiElement : at - kMhiElement;
    dmaMb();
    mhidetail::store64(ctx + 36, give);
    doorbell(io, p.erdb + 8 * ring, give);
    contexts.acks += 1;
  }
  return seen;
}

// Both rings: the control ring first (a state or environment change outranks a packet), then the data ring the channels report on.
// A received buffer is free again once its packet was delivered; the caller posts it back (ipcrPostRx) after the walk.
template <class Deliver>
inline unsigned ipcrPoll(Ipcr &p, MhiContexts &contexts, const MhiIo &io, Deliver deliver)
{
  unsigned seen = ipcrPollRing(p, contexts, io, 0, deliver);
  seen += ipcrPollRing(p, contexts, io, kIpcrEventRing, deliver);
  return seen;
}

inline bool ipcrRunning(const Ipcr &p) { return p.started[0] && p.started[1]; }

// The channel states as the contexts hold them, for the log.
inline uint32_t ipcrChanState(const ChanRing &r)
{
  return r.ctx ? (ipcrdetail::get32(r.ctx + kChanCfg) & 0xffu) : kChanStateDisabled;
}

}  // namespace LapisWifi
