// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included inside Wifi.cpp's private namespace. WCN7850 reset, iMSI and
// MHI sequence adapted from UniXNU-tb710fu@4c507c1 Tb710fuWifiDriver.cpp.
namespace boot {
using namespace LapisWifi;
bool resident;
Service service{};
unsigned dmaSize;
uint8_t *firmware;
int addon;
bool requested, windowActive, decoded, pinned, receiver, stopped;
IOMemoryMap *barMap, *smmuMap;
volatile uint32_t *bar, *smmu;
IOBufferMemoryDescriptor *tables, *arena;
Route route;
RouteTrace trace;
tb710fu_apps_smmu_geometry geometry;
uint32_t windowCache, msiCap, saved[4], seen, messages, fsr, far, layout, command;
Tb520fuWifiMhi mhi;
Tb520fuWifiMhiPlan plan;

uint32_t cfg(unsigned offset) { return tb520fu_wifi_pcie_cfg_read(&probe, offset); }
void setCfg(unsigned offset, uint32_t value) { tb520fu_wifi_pcie_cfg_write(&probe, offset, value); }

bool enableBar()
{
    if (probe.endpoint_id != 0x110717cb || probe.bar0_mask != 0xffe00004 ||
        probe.bar0 != 0x60400000 || probe.bar0_size != 0x200000) return false;
    volatile uint32_t *a = probe.atu + 0x200/4;
    if (regRead(a, TB520FU_WIFI_ATU_CTRL2) & TB520FU_WIFI_ATU_CTRL2_ENABLE) return false;
    const uint32_t address = (uint32_t)probe.bar0;
    regWrite(a, TB520FU_WIFI_ATU_CTRL1, 0);
    regWrite(a, TB520FU_WIFI_ATU_LOWER_BASE, address);
    regWrite(a, TB520FU_WIFI_ATU_UPPER_BASE, 0);
    regWrite(a, TB520FU_WIFI_ATU_LOWER_LIMIT, address + probe.bar0_size - 1);
    regWrite(a, TB520FU_WIFI_ATU_UPPER_LIMIT, 0);
    regWrite(a, TB520FU_WIFI_ATU_LOWER_TARGET, address);
    regWrite(a, TB520FU_WIFI_ATU_UPPER_TARGET, 0);
    regWrite(a, TB520FU_WIFI_ATU_CTRL2, TB520FU_WIFI_ATU_CTRL2_ENABLE);
    windowActive = true;
    ioBarrier();
    if (!pollValue(a, TB520FU_WIFI_ATU_CTRL2, 1u << 31, 1u << 31, 100) ||
        regRead(a, TB520FU_WIFI_ATU_LOWER_TARGET) != address) return false;
    command = cfg(4) & 0xffff;
    if (command & 7) return false;
    setCfg(0x14, 0);
    setCfg(0x10, address);
    if (cfg(0x14) || cfg(0x10) != (address | 4)) return false;
    decoded = true;
    setCfg(4, command | 2);
    if ((cfg(4) & 7) != 2) return false;
    barMap = mapPhysical(address, probe.bar0_size);
    if (barMap) bar = (volatile uint32_t *)barMap->getVirtualAddress();
    return bar != nullptr;
}
// WCN7850 dynamic window. The MHI core below uses the fixed BAR aperture.
uint32_t chipOffset(volatile uint32_t *regs, uint32_t offset)
{
    if (offset < TB520FU_WIFI_CHIP_WINDOW_BASE) return offset;
    const uint32_t select = 0x40000000u | ((offset >> 19) & 63);
    if (windowCache != select) {
        regWrite(regs, TB520FU_WIFI_CHIP_WINDOW_REG, select);
        ioBarrier();
        windowCache = regRead(regs, TB520FU_WIFI_CHIP_WINDOW_REG);
        if (windowCache != select) return UINT32_MAX;
    }
    return TB520FU_WIFI_CHIP_WINDOW_BASE + (offset & 0x7ffff);
}

uint32_t chipRead(volatile uint32_t *regs, uint32_t off)
{
    const unsigned at = chipOffset(regs, off);
    return at == UINT32_MAX ? UINT32_MAX : regRead(regs, at);
}

void chipWrite(volatile uint32_t *regs, uint32_t off, uint32_t value)
{
    const unsigned at = chipOffset(regs, off);
    if (at != UINT32_MAX) regWrite(regs, at, value);
    ioBarrier();
}

/* ath12k_pci_sw_reset(power on): LTSSM reset word, hot reset, stale interrupts, warm-boot marker, reset cause. */
bool chipPowerUp(volatile uint32_t *bar)
{
    windowCache = 0xffffffffu;
    uint32_t v = chipRead(bar, TB520FU_WIFI_CHIP_LTSSM_RESET);
    for (unsigned i = 0; v != TB520FU_WIFI_CHIP_LTSSM_VALUE && i < 5; ++i) {
        if (v == 0xffffffffu) {
            IOSleep(5);
        }
        chipWrite(bar, TB520FU_WIFI_CHIP_LTSSM_RESET, TB520FU_WIFI_CHIP_LTSSM_VALUE);
        v = chipRead(bar, TB520FU_WIFI_CHIP_LTSSM_RESET);
    }
    if (v != TB520FU_WIFI_CHIP_LTSSM_VALUE) return false;
    v = chipRead(bar, TB520FU_WIFI_CHIP_HOT_RESET);
    if (v == UINT32_MAX) return false;
    chipWrite(bar, TB520FU_WIFI_CHIP_HOT_RESET, v | 0x10u);
    IOSleep(5);
    chipWrite(bar, TB520FU_WIFI_CHIP_IRQ_CLR, 0xffffffffu);
    v = chipRead(bar, TB520FU_WIFI_CHIP_WARM_CTRL);
    if (v == UINT32_MAX) return false;
    chipWrite(bar, TB520FU_WIFI_CHIP_WARM_CTRL, v & ~4u);
    chipWrite(bar, 0x360u, 0);
    chipWrite(bar, 0x368u, 0);
    chipWrite(bar, 0x394u, 0);
    chipWrite(bar, 0x39cu, 0); /* BHIe doorbells and status left from a previous boot */
    IOSleep(10);
    chipWrite(bar, TB520FU_WIFI_CHIP_WARM_ENTRY, 0); /* keep the Q6 off the warm-boot path */
    IOSleep(10);
    (void)chipRead(bar, TB520FU_WIFI_CHIP_WARM_ENTRY);
    (void)chipRead(bar, TB520FU_WIFI_CHIP_RESET_CAUSE);
    v = chipRead(bar, TB520FU_WIFI_CHIP_GLOBAL_RESET);
    if (v == UINT32_MAX) return false;
    chipWrite(bar, TB520FU_WIFI_CHIP_GLOBAL_RESET, v | 1u);
    IOSleep(2);
    v = chipRead(bar, TB520FU_WIFI_CHIP_GLOBAL_RESET);
    if (v == UINT32_MAX) return false;
    chipWrite(bar, TB520FU_WIFI_CHIP_GLOBAL_RESET, v & ~1u);
    IOSleep(2);
    return chipRead(bar, TB520FU_WIFI_CHIP_GLOBAL_RESET) != UINT32_MAX;
}
void cleanToPoc(const void *start, size_t length)
{
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = (uintptr_t)4 << ((ctr >> 16) & 15);
    for (uintptr_t a = (uintptr_t)start & ~(line - 1); a < (uintptr_t)start + length; a += line) {
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

IOBufferMemoryDescriptor *allocate(unsigned size, IOOptionBits cache)
{
    IOOptionBits flags = (IOOptionBits)kIODirectionInOut | (IOOptionBits)kIOMemoryMapperNone | cache;
    auto *mem = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, flags, size, 16384);
    if (mem && mem->prepare() != kIOReturnSuccess) {
        mem->release();
        return nullptr;
    }
    return mem;
}

bool prepareDma(uint64_t &root)
{
    dmaSize = resident ? residentBytes : bytes;
    const unsigned pages = 2 + (dmaSize >> 21), tableSize = (pages * 4096 + 16383) & ~16383u;
    tables = allocate(tableSize, 0);
    arena = allocate(dmaSize, kIOMapWriteCombineCache);
    if (!tables || !arena) return false;
    auto *words = (uint64_t *)tables->getBytesNoCopy();
    auto *data = (uint8_t *)arena->getBytesNoCopy();
    if (!words || !data) return false;
    bzero(words, tableSize);
    if (!makeTables(words, [pages](unsigned i) -> uint64_t {
        IOByteCount len = 0;
        auto *mem = i < pages ? tables : arena;
        const uint64_t pa = mem->getPhysicalSegment((i < pages ? i : i - pages) * 4096, &len, kIOMemoryMapperNone);
        return len >= 4096 ? pa : 0;
    }, root, dmaSize)) return false;
    cleanToPoc(words, tableSize);
    bzero(data, dmaSize);
    if (!tb520fu_wifi_mhi_plan_make(base + contexts, &plan) ||
        !tb520fu_wifi_mhi_contexts(data + contexts, vectors - contexts, base + contexts, 1, &plan)) return false;
    if (resident && !service.plan(data, dmaSize, plan)) return false;
    uint64_t addresses[segments];
    for (unsigned i = 0; i < segments; ++i) addresses[i] = base + image + i * segment;
    auto *vec = (Tb520fuWifiBhieEntry *)(data + vectors);
    if (tb520fu_wifi_bhie_table(vec, segments, addresses, imageBytes, segment) != segments) return false;
    memcpy(data + image, firmware, imageBytes);
    ioBarrier();
    return true;
}

uint32_t readSmmu(void *, unsigned off) { return regRead(smmu, off); }

bool bind(uint64_t root)
{
    trace.reason = 1;
    auto rd = [](unsigned off) { return regRead(smmu, off); };
    auto wr = [](unsigned off, uint32_t value) { regWrite(smmu, off, value); ioBarrier(); };
    if (!tb710fu_apps_smmu_geometry_read(readSmmu, nullptr, &geometry) ||
        !selectRoute(geometry, rd, route, trace)) return false;
    trace.reason = 7;
    const unsigned cb = route.cb, bank = 4 * route.bank, slot = 4 * route.group;
    auto unchanged = [&]() {
        return rd(0x800 + slot) == route.priorSmr && rd(0xc00 + slot) == route.priorS2cr &&
               cfg(0) == probe.endpoint_id && (cfg(4) & 7) == 2;
    };
    if (!unchanged() || rd(0x1000 + bank) || rd(0x1800 + bank) ||
        (rd(cb + 0x58) & faultMask) || rd(cb) != trace.sctlr ||
        (trace.sctlr & translationEnabled)) return false;
    // Like the board CDC path, explicitly initialize the disabled, unrouted
    // context and verify it before publishing any table address.
    trace.reason = 11;
    wr(cb, 0);
    if (rd(cb)) return false;
    // Keep the pages wired once this bank can reference them. PERST alone
    // is not a completion fence for posted DMA. This probe runs once per boot.
    // SM8650 high ASIDs follow Tb710fuIris. Use the ArmSmmu4KProgram
    // ordering, 64-bit TTBR writes, and poll FSR with fault IRQs disabled.
    const uint64_t tag = (uint64_t)(128 + route.bank) << 48;
    auto *ttbr = (volatile uint64_t *)(smmu + (cb + 0x20)/4);
    const uint32_t tcr2 = (7u << 15) | (1u << 4) | 1u; // 36-bit PA
    const uint32_t tcr = (2u << 30) | (1u << 23) | 0x2020; // lower 32-bit, 4K, NC
    trace.reason = 8;
    pinned = true;
    wr(0x1800 + bank, 1);
    wr(0x1000 + bank, 0x1f300);
    wr(cb + 0x10, tcr2);
    wr(cb + 0x30, tcr);
    ttbr[0] = tag | root;
    ttbr[1] = tag;
    ioBarrier();
    wr(cb + 0x38, 0xff44);
    wr(cb + 0x3c, 0);
    wr(cb + 0x610, 128 + route.bank);
    wr(cb + 0x7f0, 0);
    if (!pollValue(smmu, cb + 0x7f4, 1, 0, 1000)) return false;
    trace.reason = 12;
    trace.cba2r = rd(0x1800 + bank);
    trace.cbar = rd(0x1000 + bank);
    if (trace.cba2r != 1 || trace.cbar != 0x1f300) return false;
    trace.reason = 13;
    if (rd(cb + 0x30) != tcr || (rd(cb + 0x10) & ~0x60u) != tcr2) return false;
    trace.reason = 14;
    if (rd(cb + 0x38) != 0xff44 || rd(cb + 0x3c) ||
        ttbr[0] != (tag | root) || ttbr[1] != tag || rd(cb)) return false;
    trace.reason = 9;
    wr(cb, 0x1127); // ASIDPNE may read zero. HUPCF, CFRE, AFE, TRE, M.
    if ((rd(cb) & ~0x1000u) != 0x127 || (rd(cb + 0x58) & faultMask)) return false;
    trace.reason = 10;
    // The endpoint is still quiescent. Publish only the validated private
    // translation. Keep it pinned through reset, never switch DMA to bypass.
    if (!unchanged()) return false;
    wr(0xc00 + slot, route.bank);
    if (rd(0xc00 + slot) != route.bank) return false;
    if (!route.reuse) wr(0x800 + slot, (1u << 31) | sid);
    return rd(0x800 + slot) == ((1u << 31) | sid) && rd(0xc00 + slot) == route.bank &&
           !(rd(0) & 9) && (rd(cb) & ~0x1000u) == 0x127;
}

// Use the private DesignWare MSI receiver for this bounded poll. No GIC/ITS programming.
bool enableMsi()
{
    unsigned cap = cfg(0x34) & 255, link = 0, msi = 0;
    for (unsigned n = 0; cap && n < 48; ++n) {
        if (cap < 0x40 || (cap & 3)) return false;
        const uint32_t hdr = cfg(cap);
        if ((hdr & 255) == 0x10) link = cap;
        if ((hdr & 255) == 5) msi = cap;
        cap = (hdr >> 8) & 255;
    }
    if (cap || !link || !msi || link > 0xec || msi > 0xe8) return false;
    const uint32_t ctl = cfg(msi), lc = cfg(link + 16);
    if (lc == UINT32_MAX || (ctl & (1u << 16)) || ((ctl >> 17) & 7) < 2) return false;
    setCfg(link + 16, lc & 0xfffc);
    if (cfg(link + 16) & 3) return false;
    for (unsigned i = 0; i < 4; ++i) saved[i] = regRead(probe.dbi, 0x820 + 4*i);
    if (saved[2] || regRead(probe.dbi, 0x830)) return false;
    receiver = true;
    regWrite(probe.dbi, 0x820, base);
    regWrite(probe.dbi, 0x824, 0);
    regWrite(probe.dbi, 0x82c, 0);
    regWrite(probe.dbi, 0x828, 15);
    ioBarrier();
    if (regRead(probe.dbi, 0x820) != base || regRead(probe.dbi, 0x824) ||
        regRead(probe.dbi, 0x828) != 15 || regRead(probe.dbi, 0x82c)) return false;
    msiCap = msi;
    const bool wide = ctl & (1u << 23);
    const unsigned data = msi + (wide ? 12 : 8);
    setCfg(msi + 4, base);
    if (wide) setCfg(msi + 8, 0);
    setCfg(data, 0);
    if (ctl & (1u << 24)) setCfg(data + 4, cfg(data + 4) & ~15u);
    setCfg(msi, (ctl & ~(0x70u << 16)) | (0x21u << 16));
    return cfg(msi + 4) == base && (!wide || !cfg(msi + 8)) && !(cfg(data) & 0xffff) &&
           ((cfg(msi) >> 16) & 0x71) == 0x21;
}

bool pollMsi()
{
    uint32_t bits = regRead(probe.dbi, 0x830);
    if (bits == UINT32_MAX) return false;
    if ((bits &= 15)) {
        seen |= bits;
        ++messages;
        regWrite(probe.dbi, 0x830, bits);
        ioBarrier();
    }
    return true;
}

uint32_t readMhi(void *, uint32_t off) { return regRead(bar, layout + off); }
void writeMhi(void *, uint32_t off, uint32_t v)
{
    regWrite(bar, layout + off, v);
    ioBarrier();
}

bool publish()
{
    const uint32_t db = readMhi(nullptr, TB520FU_WIFI_MHI_ERDB);
    const uint32_t conf = readMhi(nullptr, TB520FU_WIFI_MHI_CFG);
    if (db < 0x100 || db > 0xfff0 || (db & 7) || conf == UINT32_MAX) return false;
    writeMhi(nullptr, TB520FU_WIFI_MHI_CFG, (conf & ~0xff0000u) | (2u << 16));
    auto pair = [](unsigned offset, uint32_t value) {
        writeMhi(nullptr, offset + 4, 0);
        writeMhi(nullptr, offset, value);
    };
    pair(TB520FU_WIFI_MHI_CTX_CH_BASE, base + contexts + plan.ch_off);
    pair(TB520FU_WIFI_MHI_CTX_EV_BASE, base + contexts + plan.ev_off);
    pair(TB520FU_WIFI_MHI_CTX_CMD_BASE, base + contexts + plan.cmd_off);
    pair(TB520FU_WIFI_MHI_CTRL_BASE, base);
    pair(TB520FU_WIFI_MHI_CTRL_LIMIT, base + dmaSize - 1);
    pair(TB520FU_WIFI_MHI_DATA_BASE, base);
    pair(TB520FU_WIFI_MHI_DATA_LIMIT, base + dmaSize - 1);
    for (unsigned i = 0; i < 2; ++i)
        pair(db + 8*i, (uint32_t)plan.ev_base[i] + plan.ev_bytes[i] - TB520FU_WIFI_MHI_ELEM_BYTES);
    return true;
}

int run()
{
    WIFI_STEP("bar");
    if (!enableBar()) return -21;
    if (!chipPowerUp(bar)) return -22;
    const Tb520fuWifiMhiIo io = {nullptr, readMhi, writeMhi};
    const unsigned offsets[] = {0, 0x100, 0x1000};
    for (unsigned off : offsets) {
        layout = off;
        if (!tb520fu_wifi_mhi_open(&mhi, &io)) break;
    }
    if (mhi.error) return -23;
    uint64_t root = 0;
    WIFI_STEP("dma");
    if (!prepareDma(root)) return -24;
    smmuMap = mapPhysical(TB710FU_APPS_SMMU_BASE, TB710FU_APPS_SMMU_BYTES);
    if (smmuMap) smmu = (volatile uint32_t *)smmuMap->getVirtualAddress();
    IOLock *lock = lapis_apps_smmu_lock();
    if (!smmu || !lock) return -25;
    WIFI_STEP("smmu");
    IOLockLock(lock);
    const bool bound = bind(root);
    IOLockUnlock(lock);
    if (bound) trace.reason = 0;
    if (!bound) return -26;
    WIFI_STEP("msi");
    if (!enableMsi()) return -27;
    if ((regRead(probe.parf, TB520FU_WIFI_PARF_BDF_TO_SID_CFG) & TB520FU_WIFI_PARF_BDF_TO_SID_BYPASS) ||
        regRead(probe.parf, TB520FU_WIFI_PARF_BDF_TO_SID + 4 * crc8Bdf(0x100)) != 0x1000100 ||
        cfg(0) != probe.endpoint_id || (cfg(4) & 7) != 2) return -28;
    setCfg(4, command | 6);
    if ((cfg(4) & 7) != 6) return -29;
    writeMhi(nullptr, TB520FU_WIFI_MHI_CTRL, TB520FU_WIFI_MHI_CTRL_RESET);
    IOSleep(10);
    WIFI_STEP("bhi");
    tb520fu_wifi_mhi_begin(&mhi, 0, base + image, segment, base + vectors,
                            segments * sizeof(Tb520fuWifiBhieEntry), 1);
    for (unsigned i = 0; i < 10000; ++i) {
        if (!pollMsi() || (regRead(smmu, route.cb + 0x58) & faultMask)) return -30;
        uint32_t phase = tb520fu_wifi_mhi_step(&mhi);
        if (phase == TB520FU_WIFI_MHI_NEED_CONTEXTS) {
            if (!publish()) return -31;
            phase = tb520fu_wifi_mhi_contexts_done(&mhi);
        }
        if (phase == TB520FU_WIFI_MHI_FAILED) return -32;
        if (phase == TB520FU_WIFI_MHI_DONE) {
            IOSleep(10);
            if (!pollMsi() || (regRead(smmu, route.cb + 0x58) & faultMask)) return -30;
            return seen ? 0 : -34;
        }
        IOSleep(1);
    }
    tb520fu_wifi_mhi_timeout(&mhi);
    return -33;
}

#include "Resident.inc"

void shutdown()
{
    if (decoded) {
        setCfg(4, command);
        stopped = !(cfg(4) & 7);
        if (msiCap && stopped) setCfg(msiCap, cfg(msiCap) & ~(1u << 16));
        ioBarrier();
    }
    if (receiver) {
        regWrite(probe.dbi, 0x828, 0);
        pollMsi();
        for (unsigned i = 0; i < 4; ++i) regWrite(probe.dbi, 0x820 + 4*i, saved[i]);
    }
    if (windowActive) regWrite(probe.atu, 0x200 + TB520FU_WIFI_ATU_CTRL2, 0);
    ioBarrier();
    if (pinned) {
        fsr = regRead(smmu, route.cb + 0x58);
        far = regRead(smmu, route.cb + 0x60);
    } else {
        if (tables) { tables->complete(); tables->release(); }
        if (arena) { arena->complete(); arena->release(); }
    }
    if (smmuMap) smmuMap->release();
    if (barMap) barMap->release();
    releaseImages();
    releaseBoard();
}
} // namespace boot
