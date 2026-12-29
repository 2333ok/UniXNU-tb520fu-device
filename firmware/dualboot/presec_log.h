// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "presec.h"
#include "diag_log.h"

// Serialize a previously captured record in the later reporting phase.
// No console address, allocation, or firmware service in this adapter.
static inline int pre_format(DiagReport *out, const PreRecord *r, uint32_t epoch) {
    if (!out || out->used || out->truncated || !epoch || !pre_valid(r) ||
        r->epoch!=epoch) return 0;
    out->status=r->state;
    append(out,"LAPIS PRESEC ");
    const uint8_t *p=(const uint8_t *)r;
    for (unsigned i=0;i<sizeof(*r);i++) {
        char digits[]={"0123456789abcdef"[p[i]>>4],"0123456789abcdef"[p[i]&15],0};
        append(out,digits);
    }
    append(out,"\r\n");
    return !out->truncated;
}
