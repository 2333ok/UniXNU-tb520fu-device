// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuWifi/WifiBoard.h"
#include "../package/Tb520fuWifi/LapisPhy.h"
#include <cassert>
#include <cstring>

int main()
{
    struct tb520fu_wifi_pin_plan pins{};
    tb520fu_wifi_pin_plan(&pins);
    assert(pins.perst_cfg == 0x201 && pins.sleep_cfg == 0x201);
    assert(pins.wlan_cfg == 0x3c2 && pins.wake_cfg == 2 && pins.clkreq_cfg == 6);
    assert(TB520FU_WIFI_GPIO_PERST == 94 && TB520FU_WIFI_GPIO_CLKREQ == 95 &&
           TB520FU_WIFI_GPIO_WAKE == 96 && TB520FU_WIFI_GPIO_WLAN_EN == 16);
    const unsigned mv[] = {940, 1800, 1200, 976, 916, 1316, 1864};
    static_assert(sizeof(lapisRails) / sizeof(lapisRails[0]) == 7);
    for (unsigned i = 0; i < 7; i++) {
        assert(lapisRails[i].mv == mv[i]);
        for (unsigned j = 0; j < i; j++) assert(strcmp(lapisRails[i].name, lapisRails[j].name));
    }
    static_assert(sizeof(lapisPhy) / sizeof(lapisPhy[0]) == 115);
    for (auto step : lapisPhy)
        assert(!(step.offset & 3) && step.offset < TB520FU_WIFI_PCIE_PHY_BYTES);
    assert(lapisPhy[0].offset == 0x240 && lapisPhy[0].value == 3);
    assert(lapisPhy[113].offset == 0x200 && lapisPhy[113].value == 0);
    assert(lapisPhy[114].offset == 0x244 && lapisPhy[114].value == 3);
    struct tb520fu_wifi_gcc_plan votes{};
    tb520fu_wifi_gcc_plan(&votes);
    assert(votes.vote8_mask == 127 && votes.vote0_mask == 0x581800 && votes.collapse_clear == 9);
    struct tb520fu_wifi_atu_region r{};
    tb520fu_wifi_atu_config(&r, TB520FU_WIFI_PCIE_CFG_BASE, 0x100000, TB520FU_WIFI_PCI_BUS);
    assert(r.base == 0x60100000 && r.limit == 0x601fffff && r.target == 0x01000000);
    assert(r.ctrl1 == 4 && r.ctrl2 == 0x80000000);
    uint64_t a = 0;
    assert(!tb520fu_wifi_bar_size(0) && !tb520fu_wifi_bar_size(UINT32_MAX));
    assert(!tb520fu_wifi_bar_size(0xff500000) && !tb520fu_wifi_bar_size(0xffff0001));
    assert(tb520fu_wifi_bar_size(0xffe00004) == 0x200000);
    assert(tb520fu_wifi_bar_place(0x200000, &a, TB520FU_WIFI_PCIE_MMIO_BASE, TB520FU_WIFI_PCIE_MMIO_BYTES));
    assert(a == 0x60400000);
    assert(!tb520fu_wifi_bar_place(0x4000000, &a, 0x60300000, 0x3d00000));
    assert(!tb520fu_wifi_bar_place(3, &a, 0, 16));
    assert(!tb520fu_wifi_bar_place(16, &a, UINT64_MAX - 7, 8));
}
