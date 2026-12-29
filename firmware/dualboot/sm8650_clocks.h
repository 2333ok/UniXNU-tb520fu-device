// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

enum { LAPIS_GCC = 0x177000, LAPIS_HCI = 0x1d84000, LAPIS_IOVA = 0x40000000 };
#define LAPIS_AHB_HWCG_OFF 0x80000003u

// Linux gcc-sm8650.c: ufs_phy_gdsc, AXI, AHB (observed HWCG/OFF 0x80000003 on HA2437CC)
// and aggre_ufs_phy_axi, with stability re-read across all four registers.
static int clocks(uint32_t (*readGcc)(unsigned)) {
    uint32_t power = readGcc(0x04);
    uint32_t axi   = readGcc(0x18);
    uint32_t ahb   = readGcc(0x24);
    uint32_t aggr  = readGcc(0xe4);
    if (power == UINT32_MAX || axi == UINT32_MAX || ahb == UINT32_MAX || aggr == UINT32_MAX) return 0;
    if (!(power >> 31)) return 0;
    if (!(axi & 1u) || (axi >> 31)) return 0;
    if (!(aggr & 1u) || (aggr >> 31)) return 0;
    if (ahb != LAPIS_AHB_HWCG_OFF && (!(ahb & 1u) || (ahb >> 31))) return 0;
    return readGcc(0x04) == power && readGcc(0x18) == axi &&
           readGcc(0x24) == ahb && readGcc(0xe4) == aggr;
}
