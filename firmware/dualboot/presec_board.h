// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "presec.h"
#include "presec_hci.h"
#include "diag_crc.h"
#define LAPIS_PRE_GUID {0x8347db54,0xb023,0x4e29,{0xa1,0x04,0x93,0x43,0x73,0x23,0x5a,0x77}}
typedef struct {
    uint32_t version, el, sctlr, reads, failed, sum;
    PreRecord record;
    UfsTrace ufs;
} LapisHandoff;
_Static_assert(sizeof(LapisHandoff)==1320,"HOB size");
static inline uint32_t pre_meta(const LapisHandoff *h) {
    return crc((const uint8_t *)h,20)^h->record.checksum^h->ufs.sum;
}
