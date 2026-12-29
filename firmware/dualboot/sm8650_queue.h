// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exclusive warm handoff only. No PHY, UIC, link reset, clock or power changes.
// Verified on HA2437CC (B-140..B-142): ABL hands off UTRLRSR=1, DB=0, TM=0, IE=0.
#pragma once
#include "ufs_io.h"
#include "sm8650_clocks.h"

static int warm(UfsQueue *u) {
    uint32_t cap, ver;
    return u->get(0,&cap) && cap != UINT32_MAX &&
        u->get(8,&ver) && (ver == 0x400u || ver == 0x410u) &&
        (!(cap & (1u<<30)) || bits(u,0x300,1,0)) &&
        bits(u,0x34,1,1) && bits(u,0x30,15,15) && idle(u) &&
        bits(u,0x24,~0u,0) && bits(u,0x80,1,0);
}

typedef struct { uint32_t lo, hi, run; int quiesced, owned; } SavedList;

// Step 1 (before SMMU attach): verify idle controller, snapshot UTRLBA/UTRLRSR,
// and stop a live firmware request list (UTRLRSR=1 -> 0).
static int quiesceList(UfsQueue *u, SavedList *saved) {
    uint32_t run = 0;
    if (u->poisoned || saved->quiesced || saved->owned || u->bus != LAPIS_IOVA ||
        !warm(u) || !u->get(0x50,&saved->lo) || !u->get(0x54,&saved->hi) ||
        !u->get(0x60,&run)) return 0;
    saved->run = run & 1u;
    if (saved->run) {
        if (!u->put(0x60,0)) return 0;
        for (unsigned i = 0; i < 1000; i++) {
            if (bits(u,0x60,1,0)) break;
            u->delay(100);
        }
        if (!bits(u,0x60,1,0) || !bits(u,0x58,~0u,0) || !bits(u,0x78,~0u,0)) return 0;
    }
    saved->quiesced = 1;
    return 1;
}

// Step 2 (after SMMU attach): point UTRLBA at our private IOVA, clear stale IS,
// and start UTRLRSR=1.
static int beginList(UfsQueue *u, SavedList *saved) {
    uint32_t is = 0;
    if (u->poisoned || saved->owned || u->bus != LAPIS_IOVA) return 0;
    if (!saved->quiesced && !quiesceList(u,saved)) return 0;
    if (!bits(u,0x60,1,0) || !u->get(0x20,&is)) return 0;
    saved->owned = 1;
    if (!u->put(0x50,LAPIS_IOVA) || !u->put(0x54,0) ||
        !bits(u,0x50,~0u,LAPIS_IOVA) || !bits(u,0x54,~0u,0) ||
        !u->put(0x20,is) || !u->put(0x60,1)) return 0;
    for (unsigned i = 0; i < 1000; i++) {
        if (bits(u,0x60,1,1) && bits(u,0x30,3,3)) return 1;
        u->delay(100);
    }
    return 0;
}

// Step 3 (teardown / ExitBootServices): stop our request list and restore UTRLBA.
static int endList(UfsQueue *u, SavedList *saved) {
    if (!saved->owned) {
        saved->quiesced = 0;
        return 1;
    }
    if (!bits(u,0x58,~0u,0) || !bits(u,0x78,~0u,0) || !u->put(0x60,0)) return 0;
    for (unsigned i = 0; i < 1000; i++) {
        if (bits(u,0x60,1,0)) {
            if (!u->put(0x50,saved->lo) || !u->put(0x54,saved->hi) ||
                !bits(u,0x50,~0u,saved->lo) || !bits(u,0x54,~0u,saved->hi)) return 0;
            saved->owned = 0;
            saved->quiesced = 0;
            return 1;
        }
        u->delay(100);
    }
    return 0;
}
