// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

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
