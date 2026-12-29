// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exclusive warm handoff only. No PHY, UIC, link reset, clock or power changes.
#pragma once
#include "ufs_io.h"

enum { LAPIS_GCC = 0x177000, LAPIS_HCI = 0x1d84000, LAPIS_IOVA = 0x40000000 };

static int branch(uint32_t v) {
    return v != UINT32_MAX && (v & 3) && (!(v >> 31) || (v & 2));
}

// Linux gcc-sm8650.c: ufs_phy_gdsc, AXI, AHB and aggre_ufs_phy_axi.
static int clocks(uint32_t (*readGcc)(unsigned)) {
    uint32_t power = readGcc(4);
    return power != UINT32_MAX && (power >> 31) && branch(readGcc(0x18)) &&
        branch(readGcc(0x24)) && branch(readGcc(0xe4));
}

static int warm(UfsQueue *u) {
    uint32_t cap;
    return u->get(0,&cap) && cap != UINT32_MAX &&
        (!(cap & (1u<<30)) || bits(u,0x300,1,0)) &&
        bits(u,0x34,1,1) && bits(u,0x30,15,15) && idle(u) &&
        bits(u,0x24,~0u,0) && bits(u,0x60,1,0) && bits(u,0x80,1,0);
}

typedef struct { uint32_t lo, hi; int owned; } SavedList;

static int beginList(UfsQueue *u, SavedList *saved) {
    if (u->poisoned || saved->owned || u->bus != LAPIS_IOVA || !warm(u) ||
        !u->get(0x50,&saved->lo) || !u->get(0x54,&saved->hi)) return 0;
    saved->owned = 1;
    return u->put(0x50,LAPIS_IOVA) && u->put(0x54,0) &&
        bits(u,0x50,~0u,LAPIS_IOVA) && bits(u,0x54,~0u,0) &&
        u->put(0x60,1) && bits(u,0x60,1,1);
}

static int endList(UfsQueue *u, SavedList *saved) {
    if (!saved->owned) return 1;
    if (!bits(u,0x58,~0u,0) || !bits(u,0x78,~0u,0) || !u->put(0x60,0)) return 0;
    for (unsigned i = 0; i < 1000; i++) {
        if (bits(u,0x60,1,0)) {
            if (!u->put(0x50,saved->lo) || !u->put(0x54,saved->hi) ||
                !bits(u,0x50,~0u,saved->lo) || !bits(u,0x54,~0u,saved->hi)) return 0;
            saved->owned = 0;
            return 1;
        }
        u->delay(100);
    }
    return 0;
}
