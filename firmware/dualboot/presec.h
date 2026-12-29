// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// SEC diagnostic contract. The provider supplies relative offsets only, and must
// independently verify the execution level, mapping and access permissions.
typedef int (*PreRead)(void *, uint32_t, uint32_t *);
enum { PRE_GROUPS=128, PRE_MAGIC=0x3153504c, PRE_GR0=1, PRE_CB=2 };
enum PreState {
    PRE_DENIED, PRE_GEOMETRY, PRE_INVALID, PRE_CHANGED, PRE_NONE,
    PRE_MULTIPLE, PRE_BYPASS, PRE_FAULT, PRE_ROUTE_ONLY, PRE_DISABLED,
    PRE_TRANSLATED, PRE_SHARED, PRE_MASKED, PRE_GLOBAL_FAULT
};

typedef struct { uint32_t smr, route; } PreSlot;
typedef struct {
    uint32_t magic, bytes, epoch, el, state, cr, id0, id1, id2, gfsr;
    uint32_t matches, first, bank, peers, displayPeers, displayAlias, ctl;
    PreSlot slot[PRE_GROUPS];
    uint32_t checksum;
} PreRecord;

typedef struct {
    PreRead read;
    void *context;
    uint32_t epoch, el, access, span;
} PreInput;

void pre_capture(PreRecord *, const PreInput *);
int pre_valid(const PreRecord *);
