// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <stddef.h>

// Adapt UniXNU-tb710fu d3e0879, NativeMetal patch 0043, to the existing
// binary Metal bundle. The BO import ABI has no IOSurface handle, only a
// page-aligned user range. Restrict this workaround to the two clients
// rendering Terminal windows. Run outside the GPU lock, before UPL wiring.
#if defined(__APPLE__) && defined(KERNEL)
#include <libkern/copyio.h>
#else
extern "C" int copyin(uint64_t, void *, size_t);
#endif
static inline void lapisSurfacePrefault(const char *client, uint64_t address, uint64_t bytes)
{
    if (__builtin_strcmp(client,"Terminal") && __builtin_strcmp(client,"WindowServer")) return;
    if (!address || !bytes || ((address | bytes) & 4095) || bytes > UINT64_MAX-address) return;
    // A write-combined surface wired before its first user fault can retain
    // dirty zero-fill lines in the cacheable kernel alias. Fault each page
    // through the caller's mapping. Never read the address directly in EL1.
    // On a failed read leave the original descriptor validation in charge.
    uint8_t sink;
    for (uint64_t offset=0; offset<bytes; offset+=4096)
        if (copyin(address+offset,&sink,1)) break;
}
