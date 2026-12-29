// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "presec_hci.h"
static unsigned hciReads;
static int fakeHci(uint32_t addr,uint32_t *value) {
    switch (addr) {
    case 0x177004: *value=0xf822f800; break;
    case 0x177024: *value=0x80000003; break;
    case 0x177018: case 0x1770e4: *value=1; break;
    case 0x177074: case 0x1d84000: case 0x1d84020: case 0x1d84024:
    case 0x1d84018: case 0x1d84054: case 0x1d84064: case 0x1d84074:
    case 0x1d84078: case 0x1d84060: case 0x1d84080: *value=0; break;
    case 0x1d84050: *value=0x88001000; break;
    case 0x1d84070: *value=0x88002000; break;
    case 0x1d84008: *value=0x400; break;
    case 0x1d84034: *value=1; break;
    case 0x1d84030: *value=15; break;
    case 0x1d84058: *value=(hciReads++==0); break;
    default: return 0;
    }
    return 1;
}
