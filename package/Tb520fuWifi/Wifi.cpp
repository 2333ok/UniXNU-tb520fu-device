/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8650 PCIe0 adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuWifi.
 * Board inputs: lapis live.dts qcom,pcie@1c00000 and qcom,cnss-kiwi@b0000000. */
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include "../Tb520fuA750/Tb710fuAddon.h"
#include "WifiMhi.h"
#include "WifiDma.h"
#include "WifiService.h"
#include "WifiScan.h"
#include "Station.h"
extern "C" void tb520fu_wifi_mac(uint8_t *);

extern "C" IOLock *lapis_apps_smmu_lock(void);
extern "C" int tb710fu_cdc_smmu_settled(void) __attribute__((weak_import));
#include <pexpert/pexpert.h>
#include "WifiBoard.h"
#include "LapisPhy.h"
#include "../Tb520fuA750/QcomRpmh.h"

#define WIFI_STEP(s) IOLog("TB520FU WiFi: %s\n", (s))

extern "C" uint32_t tb710fu_rpmh_irq_update(uintptr_t, uint32_t, uint32_t);

namespace {
struct Tb520fuWifiPcie {
    IOMemoryMap *gccMap, *tlmmMap, *tcsrMap, *parfMap, *dbiMap, *atuMap, *cfgMap, *phyMap;
    volatile uint32_t *gcc, *tlmm, *tcsr, *parf, *dbi, *atu, *cfg, *phy;

    uint32_t gdsc_word, gdsc_phy_word, branch_votes;
    uint32_t ltssm, port_debug0, port_debug1, link_control;
    uint32_t endpoint_id;      /* vendor | device << 16, as configuration space returns it */
    uint32_t bar0_mask;
    uint32_t bar0_size;
    uint64_t bar0;             /* CPU address of the endpoint's BAR0 (identity-mapped PCI memory window) */
    bool pinsTaken;
    uint8_t link_up;
    uint8_t config_window;     /* outbound iATU region 0 points at bus 1 */
    uint8_t used_clkref;
};

/* Negative returns name the step that failed; the struct keeps the last values read for the boot log. */
enum {
    TB520FU_WIFI_PCIE_OK = 0,
    TB520FU_WIFI_PCIE_ERR_MAP = -1,
    TB520FU_WIFI_PCIE_ERR_PINS = -2,
    TB520FU_WIFI_PCIE_ERR_GDSC = -3,
    TB520FU_WIFI_PCIE_ERR_CLOCKS = -4,
    TB520FU_WIFI_PCIE_ERR_CLKREF = -5,
    TB520FU_WIFI_PCIE_ERR_RESET = -6,
    TB520FU_WIFI_PCIE_ERR_PHY = -8,
    TB520FU_WIFI_PCIE_ERR_LINK = -10,
    TB520FU_WIFI_PCIE_ERR_CONFIG = -11,
    TB520FU_WIFI_PCIE_ERR_ENDPOINT = -12,
    TB520FU_WIFI_PCIE_ERR_BAR = -13,
    TB520FU_WIFI_PCIE_ERR_RAILS = -15,
    TB520FU_WIFI_PCIE_ERR_THREAD = -16,
};

constexpr uint32_t kGccSize = 0x70000;
constexpr uint32_t kTlmmSize = 0x61000; // GPIO 0..96
constexpr uint32_t kParfSize = TB520FU_WIFI_PCIE_PARF_BYTES;
constexpr uint32_t kDbiSize = TB520FU_WIFI_PCIE_DBI_BYTES;
constexpr uint32_t kAtuSize = TB520FU_WIFI_PCIE_ATU_BYTES;
constexpr uint32_t kCfgMapSize = TB520FU_WIFI_PCIE_CFG_BYTES;
constexpr uint32_t kCfgWindow = 0x100000; /* DTS reg[4] length: bus 0..255 config space, we use bus 1 only */
constexpr uint32_t kPhySize = TB520FU_WIFI_PCIE_PHY_BYTES;

inline uint32_t regRead(volatile uint32_t *base, uint32_t offset)
{
    return base[offset >> 2];
}

inline void regWrite(volatile uint32_t *base, uint32_t offset, uint32_t value)
{
    base[offset >> 2] = value;
}

inline void ioBarrier(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

IOMemoryMap *mapPhysical(uint64_t address, uint32_t bytes)
{
    IODeviceMemory *desc = IODeviceMemory::withRange(address, bytes);
    if (!desc) {
        return nullptr;
    }
    // Uncached polling is required for CLK, GDSC and LTSSM transitions.
    IOMemoryMap *map = desc->map(kIOMapAnywhere | kIOMapInhibitCache);
    desc->release();
    return map;
}

bool pollValue(volatile uint32_t *base, uint32_t offset, uint32_t mask, uint32_t want, unsigned us)
{
    for (unsigned i = 0; i < us; ++i) {
        if ((regRead(base, offset) & mask) == want) {
            return true;
        }
        IODelay(1);
    }
    return false;
}

void pulseReset(volatile uint32_t *gcc, uint32_t bcr)
{
    regWrite(gcc, bcr, regRead(gcc, bcr) | 1u);
    ioBarrier();
    IODelay(1000);
    regWrite(gcc, bcr, regRead(gcc, bcr) & ~1u);
    ioBarrier();
    IODelay(1000);
}

void padWrite(volatile uint32_t *tlmm, uint32_t pin, uint32_t cfg, int level)
{
    const uint32_t offset = pin * TB520FU_WIFI_TLMM_STRIDE;
    if (regRead(tlmm, offset) & (1u << 11)) cfg |= 1u << 12;
    if (level >= 0) regWrite(tlmm, offset + 4, tb520fu_wifi_tlmm_level(level));
    ioBarrier();
    regWrite(tlmm, offset, cfg);
    ioBarrier();
}

uint8_t crc8Bdf(uint16_t bdf)
{
    uint8_t crc = 0;
    const uint8_t bytes[2] = { (uint8_t)(bdf >> 8), (uint8_t)bdf };
    for (unsigned i = 0; i < 2; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 7) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

uint32_t tb520fu_wifi_pcie_cfg_read(struct Tb520fuWifiPcie *pci, uint32_t offset)
{
    if (!pci || !pci->cfg || offset >= kCfgMapSize) {
        return 0xffffffffu;
    }
    return regRead(pci->cfg, offset);
}

void tb520fu_wifi_pcie_cfg_write(struct Tb520fuWifiPcie *pci, uint32_t offset, uint32_t value)
{
    if (!pci || !pci->cfg || offset >= kCfgMapSize) {
        return;
    }
    regWrite(pci->cfg, offset, value);
    ioBarrier();
}

struct Region {
    IOMemoryMap *mapping = nullptr;
    uintptr_t va = 0;
    ~Region() { if (mapping) mapping->release(); }

    bool map(uint64_t addr, unsigned size = 4096)
    {
        auto *mem = IODeviceMemory::withRange(addr, size);
        if (!mem) return false;
        mapping = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
        mem->release();
        if (mapping) va = mapping->getVirtualAddress();
        return va != 0;
    }

    uint32_t read(unsigned offset) const
    {
        return *reinterpret_cast<volatile uint32_t *>(va + offset);
    }

    void write(unsigned offset, uint32_t value)
    {
        *reinterpret_cast<volatile uint32_t *>(va + offset) = value;
        __asm__ volatile("dmb osh" ::: "memory");
    }

};

// Bootstrap runs synchronously between Pogo and ADSP, the other TCS1 users.
bool vote(Region &rsc, uint32_t address, uint32_t mv)
{
    constexpr unsigned tcs = 1, base = 0xd00;
    auto l = qcom_rsc_layout(rsc.read(0));
    const unsigned slot = base + tcs * l.tcs_stride;
    constexpr unsigned bit = 1u << tcs;
    unsigned wait = rsc.read(slot + l.wait_for_cmpl);
    if (rsc.read(slot + l.status) != 1 || rsc.read(slot + l.control) ||
        rsc.read(slot + l.cmd_enable) || (rsc.read(base + l.irq_status) & bit)) return false;
    const uint32_t addresses[] = {address + 8, address, address + 4};
    const uint32_t values[] = {7, mv, 1};
    QcomRpmhWrite writes[15];
    unsigned n = qcom_rpmh_active_request(&l, tcs, addresses, values, 3, writes, 15);
    if (!n) return false;
    uintptr_t irqReg = rsc.va + base;
    unsigned irq = tb710fu_rpmh_irq_update(irqReg, bit, bit);
    if (irq == UINT32_MAX) return false;
    for (unsigned i = 0; i < n; ++i) rsc.write(base + writes[i].offset, writes[i].value);
    unsigned elapsed = 0;
    for (; elapsed < 20000 && !(rsc.read(base + l.irq_status) & bit); elapsed += 10) IODelay(10);
    constexpr uint32_t response = (1u << 16) | (1u << 8);
    bool completed = true;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned status = rsc.read(slot + l.cmd_data + 4 + i * l.cmd_stride);
        completed &= (status & response) == response;
    }
    rsc.write(slot + l.control, 1u << 16);
    n = qcom_rpmh_finish(&l, tcs, writes, 15);
    for (unsigned i = 0; i < n; ++i) rsc.write(base + writes[i].offset, writes[i].value);
    rsc.write(slot + l.wait_for_cmpl, wait);
    if (!(irq & bit)) tb710fu_rpmh_irq_update(irqReg, bit, 0);
    return elapsed < 20000 && completed;
}

unsigned railsReady;
bool enableRails()
{
    Region db, rsc;
    constexpr unsigned bytes = 0x20000, count = sizeof(lapisRails) / sizeof(lapisRails[0]);
    if (!db.map(0x81c60000, bytes) || !rsc.map(0x17a20000, 0x10000)) return false;
    auto *copy = static_cast<uint32_t *>(IOMallocData(bytes));
    if (!copy) return false;
    for (unsigned i = 0; i < bytes / 4; ++i) copy[i] = db.read(i * 4);
    QcomRpmhResource rails[count] = {};
    bool ok = true;
    for (unsigned i = 0; i < count; ++i) {
        if (qcom_cmd_db_find(reinterpret_cast<uint8_t *>(copy), bytes, lapisRails[i].name, &rails[i]) ||
            !rails[i].address || rails[i].address > UINT32_MAX - 8) ok = false;
        for (unsigned j = 0; j < i; ++j)
            if (rails[j].address == rails[i].address) ok = false;
    }
    IOFreeData(copy, bytes);
    if (!ok) return false;
    for (unsigned i = 0; i < count; ++i) {
        if (!vote(rsc, rails[i].address, lapisRails[i].mv)) return false;
        ++railsReady;
    }
    return true;
}

int tb520fu_wifi_pcie_power(struct Tb520fuWifiPcie *pci)
{
    if (!pci) {
        return TB520FU_WIFI_PCIE_ERR_MAP;
    }
    memset(pci, 0, sizeof(*pci));

    pci->gccMap = mapPhysical(TB520FU_WIFI_GCC_BASE, kGccSize);
    pci->tlmmMap = mapPhysical(TB520FU_WIFI_TLMM_BASE, kTlmmSize);
    pci->tcsrMap = mapPhysical(TB520FU_WIFI_TCSR_BASE, TB520FU_WIFI_TCSR_BYTES);
    pci->parfMap = mapPhysical(TB520FU_WIFI_PCIE_PARF_BASE, kParfSize);
    pci->dbiMap = mapPhysical(TB520FU_WIFI_PCIE_DBI_BASE, kDbiSize);
    if (!pci->gccMap || !pci->tlmmMap || !pci->tcsrMap || !pci->parfMap || !pci->dbiMap) {
        return TB520FU_WIFI_PCIE_ERR_MAP;
    }
    pci->gcc = (volatile uint32_t *)pci->gccMap->getVirtualAddress();
    pci->tlmm = (volatile uint32_t *)pci->tlmmMap->getVirtualAddress();
    pci->tcsr = (volatile uint32_t *)pci->tcsrMap->getVirtualAddress();
    pci->parf = (volatile uint32_t *)pci->parfMap->getVirtualAddress();
    pci->dbi = (volatile uint32_t *)pci->dbiMap->getVirtualAddress();
    if (!pci->gcc || !pci->tlmm || !pci->tcsr || !pci->parf || !pci->dbi) {
        return TB520FU_WIFI_PCIE_ERR_MAP;
    }

    /* WLAN_EN stays low while the PMIC rails settle; PERST# is held asserted across the whole power-up (the 100 ms
     * minimum is covered by the 150 ms below). */
    WIFI_STEP("pins");
    pci->pinsTaken = true;
    struct tb520fu_wifi_pin_plan pins;
    tb520fu_wifi_pin_plan(&pins);
    padWrite(pci->tlmm, TB520FU_WIFI_GPIO_PERST, pins.perst_cfg, 0);
    padWrite(pci->tlmm, TB520FU_WIFI_GPIO_WLAN_EN, pins.sleep_cfg, 0);
    padWrite(pci->tlmm, TB520FU_WIFI_GPIO_CLKREQ, pins.clkreq_cfg, -1);
    padWrite(pci->tlmm, TB520FU_WIFI_GPIO_WAKE, pins.wake_cfg, -1);
    if ((regRead(pci->tlmm, TB520FU_WIFI_GPIO_PERST * TB520FU_WIFI_TLMM_STRIDE) & 0x3ffu) !=
        (pins.perst_cfg & 0x3ffu)) {
        return TB520FU_WIFI_PCIE_ERR_PINS;
    }
    if ((regRead(pci->tlmm, TB520FU_WIFI_GPIO_WLAN_EN * TB520FU_WIFI_TLMM_STRIDE) & 0x3ffu) != pins.sleep_cfg ||
        (regRead(pci->tlmm, TB520FU_WIFI_GPIO_CLKREQ * TB520FU_WIFI_TLMM_STRIDE) & 0x3ffu) != pins.clkreq_cfg)
        return TB520FU_WIFI_PCIE_ERR_PINS;
    if (!enableRails()) return TB520FU_WIFI_PCIE_ERR_RAILS;
    return 0;
}

int train(Tb520fuWifiPcie *pci)
{
    struct tb520fu_wifi_pin_plan pins;
    tb520fu_wifi_pin_plan(&pins);
    IOSleep(100);
    padWrite(pci->tlmm, TB520FU_WIFI_GPIO_WLAN_EN, pins.wlan_cfg, 1);
    constexpr unsigned wlan = TB520FU_WIFI_GPIO_WLAN_EN * TB520FU_WIFI_TLMM_STRIDE;
    if ((regRead(pci->tlmm, wlan) & 0x3ffu) != pins.wlan_cfg ||
        !(regRead(pci->tlmm, wlan + 4) & 2u)) return TB520FU_WIFI_PCIE_ERR_PINS;
    IOSleep(150);

    /* pcie_0_gdsc / pcie_0_phy_gdsc (gcc-sm8650.c 0x6b004 / 0x6c000, POLL_CFG_GDSCR|RETAIN_FF|VOTABLE): follow
     * gdsc_enable() in drivers/clk/qcom/gdsc.c exactly. gdsc_toggle_logic() drops the collapse bit, then
     * gdsc_enable() sleeps 1 us and, because both GDSCs carry RETAIN_FF_ENABLE, calls gdsc_retain_ff_on(),
     * which sets GDSC_RETAIN_FF_ENABLE (BIT(11)) in the GDSCR itself (not in CFG_GDSCR). Only then is
     * GDSC_POWER_UP_COMPLETE (BIT(16) of CFG_GDSCR at +4) meaningful. Setting the retention bit is what
     * the previous sequence skipped. */
    WIFI_STEP("gdsc");
    struct tb520fu_wifi_gcc_plan gcc;
    tb520fu_wifi_gcc_plan(&gcc);
    regWrite(pci->gcc, TB520FU_WIFI_GCC_COLLAPSE,
             regRead(pci->gcc, TB520FU_WIFI_GCC_COLLAPSE) & ~gcc.collapse_clear);
    ioBarrier();
    IODelay(1); /* gdsc_enable(): udelay(1) before the retention bits are set */
    regWrite(pci->gcc, TB520FU_WIFI_GCC_PCIE0_GDSC,
             regRead(pci->gcc, TB520FU_WIFI_GCC_PCIE0_GDSC) | TB520FU_WIFI_GCC_GDSC_RETAIN_FF_ENABLE);
    regWrite(pci->gcc, TB520FU_WIFI_GCC_PCIE0_PHY_GDSC,
             regRead(pci->gcc, TB520FU_WIFI_GCC_PCIE0_PHY_GDSC) | TB520FU_WIFI_GCC_GDSC_RETAIN_FF_ENABLE);
    ioBarrier();
    pci->gdsc_word = regRead(pci->gcc, TB520FU_WIFI_GCC_PCIE0_GDSC + TB520FU_WIFI_GCC_GDSC_CFG_DELTA);
    pci->gdsc_phy_word = regRead(pci->gcc, TB520FU_WIFI_GCC_PCIE0_PHY_GDSC + TB520FU_WIFI_GCC_GDSC_CFG_DELTA);
    if (!pollValue(pci->gcc, TB520FU_WIFI_GCC_PCIE0_GDSC + TB520FU_WIFI_GCC_GDSC_CFG_DELTA, 1u << 16, 1u << 16, 100)) {
        return TB520FU_WIFI_PCIE_ERR_GDSC;
    }
    if (!pollValue(pci->gcc, TB520FU_WIFI_GCC_PCIE0_PHY_GDSC + TB520FU_WIFI_GCC_GDSC_CFG_DELTA, 1u << 16, 1u << 16, 100)) {
        return TB520FU_WIFI_PCIE_ERR_GDSC;
    }

    /* AUX clock source: TCXO/1 (cmd_rcgr 0x6b074, mnd_width 16), so the +4 MND word is zero; rchng: GPLL0_EVEN/3 = 100
     * MHz (0x6b058, source 6 and HID divider 5). Poll CMD update until it self-clears. */
    WIFI_STEP("clocks");
    regWrite(pci->gcc, TB520FU_WIFI_GCC_RCG_AUX + 4, 0);
    regWrite(pci->gcc, TB520FU_WIFI_GCC_RCG_AUX, regRead(pci->gcc, TB520FU_WIFI_GCC_RCG_AUX) | 1u);
    regWrite(pci->gcc, TB520FU_WIFI_GCC_RCG_RCHNG + 4, (6u << 8) | 5u);
    regWrite(pci->gcc, TB520FU_WIFI_GCC_RCG_RCHNG, regRead(pci->gcc, TB520FU_WIFI_GCC_RCG_RCHNG) | 1u);
    ioBarrier();
    if (!pollValue(pci->gcc, TB520FU_WIFI_GCC_RCG_AUX, 1u, 0u, 100)) {
        return TB520FU_WIFI_PCIE_ERR_CLOCKS;
    }
    if (!pollValue(pci->gcc, TB520FU_WIFI_GCC_RCG_RCHNG, 1u, 0u, 100)) {
        return TB520FU_WIFI_PCIE_ERR_CLOCKS;
    }
    /* Pipe mux: 2 = TCXO before the PHY can drive it; later the PHY step clears it to select the PHY's pipe. */
    regWrite(pci->gcc, TB520FU_WIFI_GCC_PIPE_MUX,
             (regRead(pci->gcc, TB520FU_WIFI_GCC_PIPE_MUX) & ~3u) | 2u);

    regWrite(pci->gcc, TB520FU_WIFI_GCC_VOTE8, regRead(pci->gcc, TB520FU_WIFI_GCC_VOTE8) | gcc.vote8_mask);
    regWrite(pci->gcc, TB520FU_WIFI_GCC_VOTE0, regRead(pci->gcc, TB520FU_WIFI_GCC_VOTE0) | gcc.vote0_mask);
    ioBarrier();
    IODelay(200);
    pci->branch_votes = regRead(pci->gcc, TB520FU_WIFI_GCC_VOTE8) & 0x7fu;
    if (tb520fu_wifi_branch_halted(regRead(pci->gcc, TB520FU_WIFI_GCC_HALT_SLV)) ||
        tb520fu_wifi_branch_halted(regRead(pci->gcc, TB520FU_WIFI_GCC_HALT_MSTR)) ||
        tb520fu_wifi_branch_halted(regRead(pci->gcc, TB520FU_WIFI_GCC_HALT_CFG)) ||
        tb520fu_wifi_branch_halted(regRead(pci->gcc, TB520FU_WIFI_GCC_HALT_AUX))) {
        return TB520FU_WIFI_PCIE_ERR_CLOCKS;
    }

    /* TCSR PCIE_0_CLKREF_EN (tcsrcc-sm8650.c 0x31100 bit0; TCSR base from sm8650.dtsi tcsr@1fc0000). */
    if (!(regRead(pci->tcsr, TB520FU_WIFI_TCSR_CLKREF_OFF) & 1u)) {
        regWrite(pci->tcsr, TB520FU_WIFI_TCSR_CLKREF_OFF,
                 regRead(pci->tcsr, TB520FU_WIFI_TCSR_CLKREF_OFF) | TB520FU_WIFI_TCSR_CLKREF_EN);
        ioBarrier();
    }
    pci->used_clkref = (regRead(pci->tcsr, TB520FU_WIFI_TCSR_CLKREF_OFF) & 1u) ? 1 : 0;
    if (!pci->used_clkref) {
        return TB520FU_WIFI_PCIE_ERR_CLKREF;
    }

    pulseReset(pci->gcc, TB520FU_WIFI_GCC_PCIE0_BCR);
    pulseReset(pci->gcc, TB520FU_WIFI_GCC_PCIE0_PHY_BCR);
    if ((regRead(pci->gcc, TB520FU_WIFI_GCC_PCIE0_BCR) & 1u) ||
        (regRead(pci->gcc, TB520FU_WIFI_GCC_PCIE0_PHY_BCR) & 1u)) {
        return TB520FU_WIFI_PCIE_ERR_RESET;
    }

    /* PARF (pcie@1c00000 + 0x3000): device type 4 = root complex, DBI/ATU CPU base addresses, slave space aperture. */
    regWrite(pci->parf, TB520FU_WIFI_PARF_DEVICE_TYPE, TB520FU_WIFI_PARF_DEVICE_TYPE_RC);
    regWrite(pci->parf, TB520FU_WIFI_PARF_PHY_CTRL,
             regRead(pci->parf, TB520FU_WIFI_PARF_PHY_CTRL) & ~TB520FU_WIFI_PARF_PHY_TEST_PWR_DOWN);
    regWrite(pci->parf, TB520FU_WIFI_PARF_DBI_BASE_V2, (uint32_t)TB520FU_WIFI_PCIE_DBI_BASE);
    regWrite(pci->parf, TB520FU_WIFI_PARF_DBI_BASE_V2_HI, (uint32_t)(TB520FU_WIFI_PCIE_DBI_BASE >> 32));
    regWrite(pci->parf, TB520FU_WIFI_PARF_ATU_BASE, (uint32_t)TB520FU_WIFI_PCIE_ATU_BASE);
    regWrite(pci->parf, TB520FU_WIFI_PARF_ATU_BASE_HI, (uint32_t)(TB520FU_WIFI_PCIE_ATU_BASE >> 32));
    regWrite(pci->parf, TB520FU_WIFI_PARF_SLV_SPACE_V2, 0);
    regWrite(pci->parf, TB520FU_WIFI_PARF_SLV_SPACE_V2_HI, 0x80000000u);
    regWrite(pci->parf, TB520FU_WIFI_PARF_SYS_CTRL,
             regRead(pci->parf, TB520FU_WIFI_PARF_SYS_CTRL) & ~(1u << 29));
    regWrite(pci->parf, TB520FU_WIFI_PARF_MHI_CLOCK_RESET_CTRL,
             regRead(pci->parf, TB520FU_WIFI_PARF_MHI_CLOCK_RESET_CTRL) | TB520FU_WIFI_PARF_MHI_AHB_CLK_EN);
    regWrite(pci->parf, TB520FU_WIFI_PARF_PM_CTRL,
             regRead(pci->parf, TB520FU_WIFI_PARF_PM_CTRL) & ~(1u << 5));
    regWrite(pci->parf, TB520FU_WIFI_PARF_AXI_MSTR_WR_ADDR_HALT_V2,
             regRead(pci->parf, TB520FU_WIFI_PARF_AXI_MSTR_WR_ADDR_HALT_V2) | (1u << 31));
    ioBarrier();

    /* PHY: qmp_pcie_power_on order (power down, serdes, both lanes' tx/rx, pcs, pcs_misc, pipe mux to the PHY, out of
     * sw reset, start, poll PHYSTATUS). Tables are the v5 configuration reused below in LapisPhy.h. */
    WIFI_STEP("phy");
    pci->phyMap = mapPhysical(TB520FU_WIFI_PCIE_PHY_BASE, kPhySize);
    if (!pci->phyMap) {
        return TB520FU_WIFI_PCIE_ERR_PHY;
    }
    pci->phy = (volatile uint32_t *)pci->phyMap->getVirtualAddress();
    if (!pci->phy) {
        return TB520FU_WIFI_PCIE_ERR_PHY;
    }
    volatile uint32_t *ph = pci->phy;
    constexpr unsigned count = sizeof(lapisPhy) / sizeof(lapisPhy[0]);
    for (unsigned i = 0; i < count; ++i) {
        if (i == count - 2) {
            regWrite(pci->gcc, TB520FU_WIFI_GCC_PIPE_MUX, regRead(pci->gcc, TB520FU_WIFI_GCC_PIPE_MUX) & ~3u);
            ioBarrier();
        }
        regWrite(ph, lapisPhy[i].offset, lapisPhy[i].value);
    }
    ioBarrier();
    IODelay(1000);
    if (!pollValue(ph, 0x214, 1u << 6, 0, 1000)) return TB520FU_WIFI_PCIE_ERR_PHY;

    /* qcom_pcie_config_sid_1_9_0: 256-entry requester-ID hash (BDF << 16 | stream offset << 8 | next), CRC-8 poly 7
     * over the requester's two bytes high-first. iommu-map: bus 1 requester 0x100 -> SID 0x1401. */
    WIFI_STEP("sid");
    for (unsigned i = 0; i < 256; ++i) {
        regWrite(pci->parf, TB520FU_WIFI_PARF_BDF_TO_SID + 4 * i, 0);
    }
    regWrite(pci->parf, TB520FU_WIFI_PARF_BDF_TO_SID_CFG,
             regRead(pci->parf, TB520FU_WIFI_PARF_BDF_TO_SID_CFG) & ~TB520FU_WIFI_PARF_BDF_TO_SID_BYPASS);
    const uint8_t hash = crc8Bdf((uint16_t)((TB520FU_WIFI_PCI_BUS << 8) |
                                            (TB520FU_WIFI_PCI_DEV << 3) | TB520FU_WIFI_PCI_FN));
    regWrite(pci->parf, TB520FU_WIFI_PARF_BDF_TO_SID + 4 * hash, (0x100u << 16) | (1u << 8));
    ioBarrier();

    /* Root port DBI: primary 0, secondary 1, subordinate 1; memory decode and bus master on. */
    WIFI_STEP("dbi");
    regWrite(pci->dbi, TB520FU_WIFI_PCI_BUS_NUMBERS, 0x00010100u);
    regWrite(pci->dbi, TB520FU_WIFI_PCI_COMMAND,
             (regRead(pci->dbi, TB520FU_WIFI_PCI_COMMAND) & 0xffffu) | TB520FU_WIFI_PCI_COMMAND_MEM_EN |
             TB520FU_WIFI_PCI_COMMAND_BUS_MASTER);
    ioBarrier();

    /* qcom_ep_reset_deassert: PERST# high, 1 ms, then LTSSM enable; wait for L0 (port_debug0 5:0 = 0x11, debug1 bit4). */
    WIFI_STEP("perst-release");
    padWrite(pci->tlmm, TB520FU_WIFI_GPIO_PERST, pins.perst_cfg, 1);
    IODelay(1000);
    regWrite(pci->parf, TB520FU_WIFI_PARF_LTSSM,
             regRead(pci->parf, TB520FU_WIFI_PARF_LTSSM) | TB520FU_WIFI_PARF_LTSSM_EN);
    ioBarrier();
    pci->ltssm = regRead(pci->parf, TB520FU_WIFI_PARF_LTSSM);
    for (unsigned ms = 0; ms < 1000; ++ms) {
        pci->port_debug0 = regRead(pci->dbi, TB520FU_WIFI_PCI_PORT_DEBUG0);
        pci->port_debug1 = regRead(pci->dbi, TB520FU_WIFI_PCI_PORT_DEBUG1);
        if ((pci->port_debug1 & (1u << 4)) &&
            ((pci->port_debug0 & TB520FU_WIFI_PARF_LTSSM_STATE_MASK) == 0x11u)) {
            pci->link_up = 1;
            break;
        }
        IOSleep(1);
    }
    pci->link_control = regRead(pci->dbi, TB520FU_WIFI_PCI_LINK_CONTROL);
    if (!pci->link_up) {
        return TB520FU_WIFI_PCIE_ERR_LINK;
    }
    return TB520FU_WIFI_PCIE_OK;
}

int tb520fu_wifi_pcie_config_window(struct Tb520fuWifiPcie *pci)
{
    if (!pci) {
        return TB520FU_WIFI_PCIE_ERR_MAP;
    }
    if (!pci->atu || !pci->cfg) {
        pci->atuMap = mapPhysical(TB520FU_WIFI_PCIE_ATU_BASE, kAtuSize);
        if (pci->atuMap) {
            pci->atu = (volatile uint32_t *)pci->atuMap->getVirtualAddress();
        }
        pci->cfgMap = mapPhysical(TB520FU_WIFI_PCIE_CFG_BASE, kCfgMapSize);
        if (pci->cfgMap) {
            pci->cfg = (volatile uint32_t *)pci->cfgMap->getVirtualAddress();
        }
    }
    if (!pci->atu || !pci->cfg) {
        return TB520FU_WIFI_PCIE_ERR_MAP;
    }

    /* Region 0: 1 MiB of config space at CPU 0x60100000 becomes type-0 config cycles to bus 1, device 0. */
    struct tb520fu_wifi_atu_region r0;
    tb520fu_wifi_atu_config(&r0, TB520FU_WIFI_PCIE_CFG_BASE, kCfgWindow, TB520FU_WIFI_PCI_BUS);
    volatile uint32_t *a = pci->atu;
    regWrite(a, TB520FU_WIFI_ATU_CTRL1, r0.ctrl1);
    regWrite(a, TB520FU_WIFI_ATU_CTRL2, 0);
    regWrite(a, TB520FU_WIFI_ATU_LOWER_BASE, (uint32_t)r0.base);
    regWrite(a, TB520FU_WIFI_ATU_UPPER_BASE, (uint32_t)(r0.base >> 32));
    regWrite(a, TB520FU_WIFI_ATU_LOWER_LIMIT, (uint32_t)r0.limit);
    regWrite(a, TB520FU_WIFI_ATU_UPPER_LIMIT, (uint32_t)(r0.limit >> 32));
    regWrite(a, TB520FU_WIFI_ATU_LOWER_TARGET, (uint32_t)r0.target);
    regWrite(a, TB520FU_WIFI_ATU_UPPER_TARGET, (uint32_t)(r0.target >> 32));
    regWrite(a, TB520FU_WIFI_ATU_CTRL2, r0.ctrl2);
    ioBarrier();
    if (!pollValue(a, TB520FU_WIFI_ATU_CTRL2, TB520FU_WIFI_ATU_CTRL2_ENABLE,
                   TB520FU_WIFI_ATU_CTRL2_ENABLE, 100)) {
        return TB520FU_WIFI_PCIE_ERR_CONFIG;
    }
    pci->config_window = 1;

    pci->endpoint_id = tb520fu_wifi_pcie_cfg_read(pci, 0);
    if ((pci->endpoint_id & 0xffffu) != TB520FU_WIFI_PCI_VENDOR ||
        ((pci->endpoint_id >> 16) & 0xffffu) != TB520FU_WIFI_PCI_DEVICE) {
        return TB520FU_WIFI_PCIE_ERR_ENDPOINT;
    }
    return TB520FU_WIFI_PCIE_OK;
}


void tb520fu_wifi_pcie_release(struct Tb520fuWifiPcie *pci)
{
    if (!pci) {
        return;
    }
    IOMemoryMap *maps[] = { pci->phyMap, pci->cfgMap, pci->atuMap, pci->dbiMap,
                            pci->parfMap, pci->tcsrMap, pci->tlmmMap, pci->gccMap };
    for (unsigned i = 0; i < sizeof(maps) / sizeof(maps[0]); ++i) {
        if (maps[i]) {
            maps[i]->release();
        }
    }
    pci->phyMap = pci->cfgMap = pci->atuMap = pci->dbiMap = nullptr;
    pci->parfMap = pci->tcsrMap = pci->tlmmMap = pci->gccMap = nullptr;
    pci->phy = pci->cfg = pci->atu = pci->dbi = pci->parf = pci->tcsr = pci->tlmm = pci->gcc = nullptr;
}

// Stage 1 only sizes BAR0. No endpoint bus mastering, MSI, SMMU or firmware.
int sizeBar(Tb520fuWifiPcie *pci)
{
    const uint32_t command = tb520fu_wifi_pcie_cfg_read(pci, TB520FU_WIFI_PCI_COMMAND);
    const uint32_t prior = tb520fu_wifi_pcie_cfg_read(pci, TB520FU_WIFI_PCI_BAR0);
    if ((command & 7u) || (prior & 1u)) return TB520FU_WIFI_PCIE_ERR_BAR;
    tb520fu_wifi_pcie_cfg_write(pci, TB520FU_WIFI_PCI_BAR0, UINT32_MAX);
    pci->bar0_mask = tb520fu_wifi_pcie_cfg_read(pci, TB520FU_WIFI_PCI_BAR0);
    tb520fu_wifi_pcie_cfg_write(pci, TB520FU_WIFI_PCI_BAR0, prior);
    if (tb520fu_wifi_pcie_cfg_read(pci, TB520FU_WIFI_PCI_BAR0) != prior)
        return TB520FU_WIFI_PCIE_ERR_BAR;
    pci->bar0_size = (uint32_t)tb520fu_wifi_bar_size(pci->bar0_mask);
    return tb520fu_wifi_bar_place(pci->bar0_size, &pci->bar0, TB520FU_WIFI_PCIE_MMIO_BASE,
                                  TB520FU_WIFI_PCIE_MMIO_BYTES) ? 0 : TB520FU_WIFI_PCIE_ERR_BAR;
}

Tb520fuWifiPcie probe;
int result;
bool finished;

#include "Boot.inc"

void finish(int rc)
{
    if (boot::requested) {
        boot::shutdown();
        if (!rc && (!boot::stopped || (boot::fsr & LapisWifi::faultMask))) rc = -35;
    }
    // Leave the radio in reset after this diagnostic. Shared supply votes
    // remain active until reboot, without attempting to disable other clients.
    if (probe.pinsTaken) {
        struct tb520fu_wifi_pin_plan pins;
        tb520fu_wifi_pin_plan(&pins);
        padWrite(probe.tlmm, TB520FU_WIFI_GPIO_PERST, pins.perst_cfg, 0);
        padWrite(probe.tlmm, TB520FU_WIFI_GPIO_WLAN_EN, pins.sleep_cfg, 0);
    }
    tb520fu_wifi_pcie_release(&probe);
    result = rc;
    __atomic_store_n(&finished, true, __ATOMIC_RELEASE);
    IOLog("TB520FU WiFi: probe rc=%d rails=%u link=%u id=%08x bar0=%x\n",
          rc, railsReady, probe.link_up, probe.endpoint_id, probe.bar0_size);
}

void worker(void *, wait_result_t)
{
    int rc = 0;
    if (boot::requested && tb710fu_cdc_smmu_settled) {
        for (unsigned n = 0; n < 150 && !tb710fu_cdc_smmu_settled(); ++n) IOSleep(100);
        if (!tb710fu_cdc_smmu_settled()) rc = -20;
    }
    if (!rc) rc = train(&probe);
    if (!rc) rc = tb520fu_wifi_pcie_config_window(&probe);
    if (!rc) rc = sizeBar(&probe);
    if (!rc && boot::requested) rc = boot::run();
    if (!rc && boot::resident) rc = boot::serve();
    finish(rc);
    thread_terminate(current_thread());
}
} // namespace

extern "C" void tb520fu_wifi_start(void)
{
    unsigned mode = 0;
    if (!PE_parse_boot_argn("wifi", &mode, sizeof mode) || (mode < 1 || mode > 6)) return;
    boot::requested = mode >= 2;
    boot::resident = mode >= 3;
    boot::service.scanning = mode >= 4;
    boot::stationMode = mode >= 5;
    boot::nativeMenu = mode == 6;
    if (boot::requested) {
        // Extract before the boot addon is reclaimed by the exec path.
        boot::addon = tb710fu_a750_addon_extract("Wifi/amss.bin", LapisWifi::imageBytes, &boot::firmware);
        if (boot::addon || !boot::firmware) return finish(-19);
        auto &s = boot::service;
        if (boot::resident &&
            (tb710fu_a750_addon_extract("Wifi/board.elf", LapisWifi::boardBytes, &s.board) || !s.board ||
             tb710fu_a750_addon_extract("Wifi/regdb.bin", LapisWifi::regdbBytes, &s.regdb) || !s.regdb ||
             tb710fu_a750_addon_extract("Wifi/m3.bin", LapisWifi::m3Bytes, &s.m3) || !s.m3)) return finish(-40);
    }
    const int rc = tb520fu_wifi_pcie_power(&probe);
    if (rc) return finish(rc);
    thread_t thread;
    if (kernel_thread_start(worker, nullptr, &thread) != KERN_SUCCESS) return finish(TB520FU_WIFI_PCIE_ERR_THREAD);
    thread_deallocate(thread);
}

#if defined(XNU_TB520FU_CDC) && XNU_TB520FU_CDC
extern "C" void tb520fu_wifi_report(const char *arg)
{
    if (arg && *arg) return boot::scanCommand(arg);
    const bool live = boot::report();
    if (boot::nativeMenu) air::report();
    if (!__atomic_load_n(&finished, __ATOMIC_ACQUIRE)) {
        if (!live) printf("TB520FU WiFi: no completed probe (wifi=1/2/3/4/5/6)\n");
        return;
    }
    printf("TB520FU WiFi: rc=%d rails=%u/7 gdsc=%x/%x votes=%x clkref=%u ltssm=%x debug=%x/%x "
           "link=%u ctl=%x cfg=%u id=%08x bar0_mask=%x size=%x candidate=%llx\n",
           result, railsReady, probe.gdsc_word, probe.gdsc_phy_word, probe.branch_votes,
           probe.used_clkref, probe.ltssm, probe.port_debug0, probe.port_debug1,
           probe.link_up, probe.link_control, probe.config_window, probe.endpoint_id,
           probe.bar0_mask, probe.bar0_size, (unsigned long long)probe.bar0);
    if (boot::requested) {
        using namespace boot;
        printf("TB520FU WiFi: reuse=%u prior=%x/%x bank_ctl=%x bank_fsr=%x\n",
               route.reuse, route.priorSmr, route.priorS2cr, boot::trace.sctlr, boot::trace.fsr);
        if (result == -26) {
            const auto &t = boot::trace;
            printf("TB520FU WiFi: route=%u scr0=%x id=%x/%x/%x width=%u groups=%u banks=%u "
                   "index=%u smr=%x used=%u gr1=%u(%x/%x) busy=%u(%x) fault=%u(%x)\n",
                   t.reason, geometry.scr0, geometry.id0, geometry.id1, geometry.id2,
                   geometry.address_bits, geometry.groups, geometry.banks, t.index, t.smr,
                   t.used, t.configured, t.cbar, t.cba2r, t.enabled, t.sctlr, t.faulted, t.fsr);
        }
        printf("TB520FU WiFi: addon=%d BAR=%u MHI=%x/%x/%x/%x phase=%u failed=%u err=%u "
               "ee=%u state=%u status=%x bhierr=%x SMR=%u CB=%u pinned=%u FSR=%x FAR=%x "
               "MSI=%x polls=%u stopped=%u\n",
               addon, decoded, layout, mhi.reglen, mhi.bhi, mhi.bhie, mhi.phase, mhi.failed_phase,
               mhi.error, mhi.ee, mhi.state, mhi.last_status, mhi.errcode, route.group, route.bank,
               pinned, fsr, far, seen, messages, stopped);
    }
}
#endif
