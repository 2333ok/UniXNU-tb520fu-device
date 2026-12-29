// SPDX-License-Identifier: BSD-2-Clause-Patent
// Linux process only. No firmware, device handles or physical pointers.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ufs_diag.h"
#include "diag_log.h"

typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef unsigned EFI_DXE_SERVICES;
static DiagReport report;
static void logText(const char *s) { append(&report,s); }
static unsigned mode, second, reads;
static int mapped(unsigned *flags, UINT64 base, UINT64 size) {
    assert((base == LAPIS_GCC && size == 4096) ||
           (base == LAPIS_HCI && size == 0x3000) ||
           (base == SMMU_BASE && size == 0xd0000));
    return !(*flags == 1 && base == LAPIS_HCI) &&
           !(*flags == 2 && base == SMMU_BASE);
}
static UINT32 sample(unsigned addr) {
    if (addr == LAPIS_GCC+4) return mode == 3 ? 0 : 0x80000000;
    if (addr < LAPIS_HCI) return 3;
    if (addr < SMMU_BASE) {
        assert(mode != 1 && mode != 3);
        switch (addr-LAPIS_HCI) {
        case 8: return 0x400;
        case 0x34: return 1;
        case 0x30: return 15;
        case 0x58: return mode == 4;
        default: return 0;
        }
    }
    assert(mode != 2);
    switch (addr-SMMU_BASE) {
    case 0x20: return (1u<<27)|64;
    case 0x24: return (5u<<28)|16;
    case 0x48: return mode == 10;
    case 0x800:
        if (mode == 8 && (++reads%2)==0) return 0;
        return mode == 9 ? 0 : 0x80000060;
    case 0x804: return mode == 5 ? 0x80000070 : mode == 6 ? 0x80100070 : 0;
    case 0xc00: return mode == 7 && second ? 14 : 15;
    case 0xc04: return 15;
    case 78*4096: case 79*4096: return 1;
    default: return 0;
    }
}
#include "snapshot.inc"

int main(void) {
    static uint32_t storage[(sizeof(Console)+RECORD_TOTAL)/4];
    Console *c=(Console *)storage;
    for (mode=0;mode<=12;mode++) {
        memset(&report,0,sizeof(report));
        memset(storage,0,sizeof(storage));
        logText("SYNTHETIC\r\n");
        line("DIAG","v1 hex");
        second=0;
        if (mode == 11) line("MMIO","SKIP");
        else snapshot(&mode,"before");
        if (mode == 12) {
            line("BIO","scan paths=0 unknown=0");
            line("UFSDXE","UNCONFIRMED files=0 owners=0");
            line("READ","SKIP\r\n");
            report.status=0x800000000000000eULL;
            line("RESULT","CHECK");
        } else {
            line("LU0","QCOM block=1000"); field("last",LAST);
            logText(" align=4 present=1 ro=0");
            line("BIO","scan paths=1 unknown=0");
            line("UFSDXE","FV_CALLBACK_MATCH files=1 owners=1");
            second=1;
            if (mode != 11) snapshot(&mode,"after");
            line("READ","OK LBA1");
            line("GPT","HEADER_OK"); logText("\r\n");
            line("RESULT","OK");
        }
        field("status",report.status); logText("\r\n");
        assert(retain(c,RECORD_TOTAL,&report));
        assert(fwrite(c->bytes,1,RECORD_TOTAL,stdout)==RECORD_TOTAL);
    }
    return fflush(stdout)!=0;
}
