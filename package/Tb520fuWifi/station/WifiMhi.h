// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f Sm8750Wifi/WifiMhi.h. WCN7850 register map from Linux v6.16 ath12k.
#pragma once
#include "WifiHw.h"
namespace lapissta {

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
inline void mb()
{
#if defined(__aarch64__)
  __asm__ volatile("dsb sy" ::: "memory");
#else
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}
struct Arena {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t bytes = 0, used = 0, allocations = 0, failures = 0;
};
inline uint64_t arenaAlign(uint64_t n)
{
  uint64_t a = 64;
  while (a < n) a <<= 1;
  return a;
}
inline void arenaInit(Arena &a, uint8_t *va, uint64_t bus, uint32_t bytes)
{
  a = Arena{va, bus, bytes, 0, 0, 0};
}
inline uint8_t *arenaAlloc(Arena &a, uint32_t n, uint64_t *bus)
{
  if (!a.va || !n) { ++a.failures; return nullptr; }
  const uint64_t align = arenaAlign(n);
  const uint64_t at = (a.bus + a.used + align - 1) & ~(align - 1);
  const uint64_t offset = at - a.bus;
  if (offset + n > a.bytes) { ++a.failures; return nullptr; }
  a.used = uint32_t(offset + n);
  ++a.allocations;
  if (bus) *bus = at;
  uint8_t *p = a.va + offset;
  uint32_t i = 0;
  for (; i + 8 <= n; i += 8) *reinterpret_cast<uint64_t *>(p + i) = 0;
  for (; i < n; ++i) p[i] = 0;
  return p;
}
}
