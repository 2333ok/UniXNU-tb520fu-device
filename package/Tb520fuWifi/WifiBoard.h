/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8650 PCIe0 adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuWifi.
 * Board inputs: lapis live.dts qcom,pcie@1c00000 and qcom,cnss-kiwi@b0000000. */
#pragma once
#include "WifiRegs.h"

// RPMh votes in mV from the seven CNSS supply phandles and PDC upvals.
static const struct { const char *name; unsigned mv; } lapisRails[] = {
    {"smpi4", 940}, {"ldob15", 1800}, {"ldoc3", 1200}, {"smpc2", 976},
    {"smpc3", 916}, {"smpc1", 1316}, {"smpc6", 1864}
};

struct tb520fu_wifi_pin_plan {
    uint32_t perst_cfg, wlan_cfg, sleep_cfg, wake_cfg, clkreq_cfg;
};
struct tb520fu_wifi_gcc_plan {
    uint32_t vote0_mask, vote8_mask, collapse_clear;
};
struct tb520fu_wifi_atu_region {
    uint32_t ctrl1, ctrl2;
    uint64_t base, limit, target;
};
#define TB520FU_WIFI_PULL_DOWN 1u
#define TB520FU_WIFI_PULL_UP 2u
#define TB520FU_WIFI_FUNC_GPIO 0u

static inline uint32_t tb520fu_wifi_tlmm_config(unsigned function, unsigned drive_ma, unsigned pull, int output)
{
    unsigned drive = 0;
    if (drive_ma >= 2u) {
        drive = (drive_ma / 2u) - 1u;
        if (drive > 7u) drive = 7u;
    }
    return (pull & 3u) | ((function & 0xfu) << 2) | (drive << 6) | (output ? (1u << 9) : 0u);
}

static inline uint32_t tb520fu_wifi_tlmm_level(int high)
{
    return high ? 2u : 0u;
}

static inline void tb520fu_wifi_pin_plan(struct tb520fu_wifi_pin_plan *plan)
{
    if (!plan) return;
    /* sm8650.dtsi pcie0_default_state: perst gpio94 2 mA pull-down; wake gpio96 2 mA pull-up; clkreq gpio95 function 1. */
    plan->perst_cfg = tb520fu_wifi_tlmm_config(TB520FU_WIFI_FUNC_GPIO, 2, TB520FU_WIFI_PULL_DOWN, 1);
    plan->wlan_cfg = tb520fu_wifi_tlmm_config(0, 16, TB520FU_WIFI_PULL_UP, 1);
    plan->sleep_cfg = tb520fu_wifi_tlmm_config(0, 2, TB520FU_WIFI_PULL_DOWN, 1);
    /* board &pcie0 wake: gpio96 2 mA pull-up, input. */
    plan->wake_cfg = tb520fu_wifi_tlmm_config(TB520FU_WIFI_FUNC_GPIO, 2, TB520FU_WIFI_PULL_UP, 0);
    /* pinctrl-sm8650.c: PINGROUP(95, pcie0_clk_req_n, cmu_rng, phase_flag, ...). */
    plan->clkreq_cfg = tb520fu_wifi_tlmm_config(1, 2, TB520FU_WIFI_PULL_UP, 0);
}

static inline void tb520fu_wifi_gcc_plan(struct tb520fu_wifi_gcc_plan *plan)
{
    if (!plan) return;
    plan->vote0_mask = (1u << 11) | (1u << 12) | (1u << 19) | (1u << 20) | (1u << 22);
    plan->vote8_mask = 0x7fu; /* slv, mstr, cfg, aux, pipe, q2a, cnoc_sf are bits 0..6 */
    plan->collapse_clear = (1u << 0) | (1u << 3);
}

static inline int tb520fu_wifi_branch_halted(uint32_t halt)
{
    return (halt & (1u << 31)) != 0;
}

static inline void tb520fu_wifi_atu_config(struct tb520fu_wifi_atu_region *region, uint64_t cpu_base, uint64_t bytes,
                             unsigned bus)
{
    if (!region) return;
    if (!bytes) bytes = 1;
    region->ctrl1 = TB520FU_WIFI_ATU_CTRL1_CFG0;
    region->ctrl2 = TB520FU_WIFI_ATU_CTRL2_ENABLE;
    region->base = cpu_base;
    region->limit = cpu_base + bytes - 1;
    region->target = (uint64_t)(bus & 0xffu) << 24; /* CFG0 target: bus number in bits 31:24 */
}

static inline uint64_t tb520fu_wifi_bar_size(uint32_t mask)
{
    const uint32_t bits = mask & ~0xfu;
    if (!bits || (mask & 1u) || mask == UINT32_MAX) return 0;
    uint64_t size = 1;
    uint32_t probe = bits;
    while (!(probe & 1u)) {
        probe >>= 1;
        size <<= 1;
    }
    return bits == (uint32_t)(0ull - size) ? size : 0;
}

static inline int tb520fu_wifi_bar_place(uint64_t size, uint64_t *address, uint64_t window_base, uint64_t window_bytes)
{
    if (!size || !address || window_bytes > UINT64_MAX - window_base || (size & (size - 1)) != 0) return 0;
    uint64_t base = (window_base + size - 1) & ~(size - 1);
    if (base < window_base || base - window_base > window_bytes || size > window_bytes - (base - window_base)) return 0;
    *address = base;
    return 1;
}
