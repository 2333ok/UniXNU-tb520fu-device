// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-tb710fu@4c507c1 GopDisplaySupport.cpp (40c3fb3).
// One boot-time switch before publication. No GPIO, reset, PLL or bias writes.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include "LapisScanout.h"
#include "LapisRefresh.h"

extern "C" volatile uint32_t native_ufs_dpu_state;
namespace {
using namespace lapis_refresh;
unsigned effectiveHz = 60;
// Board-reserved splash is mapped 1:1 by the display SMMU. Preserve the
// first 72 bytes of the page after the visible linear GOP surface.
constexpr uint32_t scratch = (lapis_scan::base + lapis_scan::stride*1840 + 0x3fff) & ~0x3fffu;
static_assert(scratch+0x4000 <= 0xd7c00000, "outside splash");

struct Region {
    IOMemoryMap *view = nullptr;
    volatile uint32_t *open(uint32_t base,unsigned size) {
        auto *mem=IODeviceMemory::withRange(base,size);
        if (!mem) return nullptr;
        view=mem->map(kIOMapAnywhere|kIOMapInhibitCache);
        mem->release();
        return view ? reinterpret_cast<volatile uint32_t *>(view->getVirtualAddress()) : nullptr;
    }
    ~Region() { if(view) view->release(); }
};

static bool dsiSendRefreshBatch(volatile uint32_t *dsi0, volatile uint32_t *dsi1,
                                volatile uint8_t *buf, uint32_t pa,
                                bool fast)
{
    commands(reinterpret_cast<volatile uint32_t *>(buf),fast);
    __asm__ volatile("dsb sy" ::: "memory");

    /* Linux 0713: commit DSI1 first, then trigger DSI0. */
    dsi1[0x0110u / 4u] = 3u;
    dsi0[0x0110u / 4u] = 3u;
    volatile uint32_t *const hosts[2] = {dsi1, dsi0};
    for (unsigned h = 0; h < 2u; ++h) {
        hosts[h][0x0048u / 4u] = pa;
        hosts[h][0x004cu / 4u] = commandBytes;
        hosts[h][0x01ccu / 4u] = hosts[h][0x01ccu / 4u] | 7u;
        __asm__ volatile("dsb sy" ::: "memory");
        hosts[h][0x0090u / 4u] = 1u;
    }
    __asm__ volatile("dsb sy" ::: "memory");

    for (unsigned i = 0; i < 5000u; ++i) {
        if ((dsi0[0x0110u / 4u] & 1u) != 0u) {
            dsi0[0x0110u / 4u] = 3u;
            dsi1[0x0110u / 4u] = 3u;
            return true;
        }
        IODelay(10);
    }
    return false;
}

static unsigned dsiSendRefreshDcsPair(volatile uint32_t *dsi0, volatile uint32_t *dsi1,
                                      bool fast, volatile uint8_t *buf, uint32_t pa)
{
    const uint32_t origCtrl0 = dsi0[0x0004u / 4u], origCtrl1 = dsi1[0x0004u / 4u];
    const uint32_t origDma0 = dsi0[0x003cu / 4u], origDma1 = dsi1[0x003cu / 4u];
    const uint32_t sched0 = dsi0[0x100u / 4u], sched1 = dsi1[0x100u / 4u];
    const uint32_t origTrig0 = dsi0[0x0084u / 4u], origTrig1 = dsi1[0x0084u / 4u];
    const uint32_t origIntr0 = dsi0[0x0110u / 4u], origIntr1 = dsi1[0x0110u / 4u];
    const uint32_t origClk0 = dsi0[0x011cu / 4u], origClk1 = dsi1[0x011cu / 4u];

    dsi0[0x011cu / 4u] = origClk0 | 0x23fu;
    dsi1[0x011cu / 4u] = origClk1 | 0x23fu;
    dsi0[0x0004u / 4u] = origCtrl0 | 7u;
    dsi1[0x0004u / 4u] = origCtrl1 | 7u;
    dsi0[0x003cu / 4u] = 0x90000000u; /* BROADCAST_EN | EMBEDDED_MODE | HS */
    dsi1[0x003cu / 4u] = 0x90000000u;
    // SM8650 dsi_ctrl_hw_22_schedule_dma_cmd: bit 28 enables line scheduling.
    dsi1[0x100u / 4u] = ((sched1 & ~0xffffu) | 0x10000001u);
    dsi0[0x100u / 4u] = ((sched0 & ~0xffffu) | 0x10000001u);
    dsi0[0x0084u / 4u] = 4u;
    dsi1[0x0084u / 4u] = 4u;
    dsi0[0x0110u / 4u] = origIntr0 | 3u;
    dsi1[0x0110u / 4u] = origIntr1 | 3u;
    __asm__ volatile("dsb sy" ::: "memory");

    const bool ok = dsiSendRefreshBatch(dsi0, dsi1, buf, pa, fast);

    dsi0[0x0110u / 4u] = (origIntr0 & ~3u) | 1u;
    dsi1[0x0110u / 4u] = (origIntr1 & ~3u) | 1u;
    dsi0[0x003cu / 4u] = origDma0;
    dsi1[0x003cu / 4u] = origDma1;
    dsi0[0x100u / 4u] = sched0;
    dsi1[0x100u / 4u] = sched1;
    dsi0[0x0084u / 4u] = origTrig0;
    dsi1[0x0084u / 4u] = origTrig1;
    dsi0[0x0004u / 4u] = origCtrl0;
    dsi1[0x0004u / 4u] = origCtrl1;
    dsi0[0x011cu / 4u] = origClk0;
    dsi1[0x011cu / 4u] = origClk1;
    __asm__ volatile("dsb sy" ::: "memory");
    return ok ? 1u : 5u;
}

static void dsiApplyHfpDfps(volatile uint32_t *dsi, volatile uint32_t *ctl,
                            uint32_t vtotal, uint32_t targetHtotal)
{
    const uint32_t newTiming = ((vtotal - 1u) << 16) | (targetHtotal - 1u);
    dsi[0x01e8u / 4u] = 1u; /* DSI_TIMING_DB_MODE */
    dsi[0x21e8u / 4u] = 1u;
    dsi[0x002cu / 4u] = newTiming; /* DSI_VIDEO_MODE_TOTAL */
    dsi[0x202cu / 4u] = newTiming;

    static constexpr uint32_t kIntfBase[2] = {0x35000u, 0x36000u};
    for (unsigned i = 0; i < 2u; ++i) {
        const uint32_t base = kIntfBase[i];
        const uint32_t hsyncCtl = ctl[(base + 0x008u) / 4u];
        const uint32_t oldH = hsyncCtl >> 16;
        if (!oldH) continue;
        const uint32_t skew = ctl[(base + 0x04cu) / 4u];
        const uint32_t vsaLines = ctl[(base + 0x014u) / 4u] / oldH;
        const uint32_t dispVStartLines = (ctl[(base + 0x01cu) / 4u] - skew) / oldH;
        const uint32_t dispVEndLines = (ctl[(base + 0x024u) / 4u] + 1u - skew) / oldH;
        const uint32_t actVStartLines = (ctl[(base + 0x02cu) / 4u] - skew) / oldH;
        const uint32_t actVEndLines = (ctl[(base + 0x034u) / 4u] + 1u - skew) / oldH;

        ctl[(base + 0x008u) / 4u] = (targetHtotal << 16) | (hsyncCtl & 0xffffu);
        ctl[(base + 0x00cu) / 4u] = vtotal * targetHtotal;
        ctl[(base + 0x014u) / 4u] = vsaLines * targetHtotal;
        ctl[(base + 0x01cu) / 4u] = dispVStartLines * targetHtotal + skew;
        ctl[(base + 0x024u) / 4u] = dispVEndLines * targetHtotal + skew - 1u;
        ctl[(base + 0x02cu) / 4u] = actVStartLines * targetHtotal + skew;
        ctl[(base + 0x034u) / 4u] = actVEndLines * targetHtotal + skew - 1u;
        if (ctl[(base + 0x004u) / 4u] & (1u << 31)) {
            const uint32_t curFetch = ctl[(base + 0x170u) / 4u];
            if (curFetch > 1u) {
                ctl[(base + 0x170u) / 4u] = ((curFetch - 1u) / oldH) * targetHtotal + 1u;
            }
        }
    }

    uint32_t intfMask = ctl[0x150f4u / 4u];
    // Route 0x6 was checked before the transaction.
    __asm__ volatile("dsb sy" ::: "memory");
    dsi[0x01e4u / 4u] = 1u; /* DSI_TIMING_FLUSH */
    dsi[0x21e4u / 4u] = 1u;
    ctl[0x15110u / 4u] = intfMask; /* CTL_INTF_FLUSH */
    __asm__ volatile("dsb sy" ::: "memory");
    ctl[0x15018u / 4u] = (1u << 31); /* CTL_FLUSH INTF_IDX */
    __asm__ volatile("dsb sy" ::: "memory");
}
unsigned measure(volatile uint32_t *ctl) {
    // Require both INTF frame counters to progress together.
    uint32_t first=0, right=0, last=ctl[0x350ac/4];
    uint64_t begin=0;
    for(unsigned i=0;i<300;++i) {
        IOSleep(1);
        uint32_t frame=ctl[0x350ac/4], other=ctl[0x360ac/4];
        if (frame==last) continue;
        last=frame;
        uint64_t now=mach_absolute_time();
        if (!begin) { begin=now; first=frame; right=other; continue; }
        if (frame-first<20) continue;
        uint64_t ns=0;
        absolutetime_to_nanoseconds(now-begin,&ns);
        if (frame-first!=other-right) return 0;
        return rate(frame-first,ns);
    }
    return 0;
}

bool apply(volatile uint32_t *ctl, volatile uint32_t *dsi,
           volatile uint32_t *buf, unsigned h) {
    unsigned i=0;
    for (;i<600;++i) {
        const unsigned line=ctl[0x350b0/4]&0xffff;
        if (line>=300 && line<1500) break;
        IODelay(25);
    }
    if (i==600) return false;
    const uint32_t prev=ctl[0x350ac/4];
    dsiApplyHfpDfps(dsi,ctl,2050,h);
    unsigned rc=dsiSendRefreshDcsPair(dsi,dsi+0x2000/4,h==510,
        reinterpret_cast<volatile uint8_t *>(buf),scratch);
    for(i=0;i<400 && ctl[0x350ac/4]==prev;++i) IODelay(50);
    dsi[0x1e8/4]=0;
    dsi[0x21e8/4]=0;
    __asm__ volatile("dsb sy" ::: "memory");
    const unsigned actual=measure(ctl);
    printf("lapis refresh: h=%u dcs=%u measured=%u\n",h,rc,actual);
    return rc==1 && actual==(h==510 ? fastHz : nativeHz);
}

bool switchPanel() {
    Region control,hosts,buffer;
    auto *ctl=control.open(0xae01000,0x37000);
    if (!lapis_scan::ready(ctl) || native_ufs_dpu_state!=0x80000003u) {
        printf("lapis refresh: unqualified scanout %x\n",native_ufs_dpu_state);
        return false;
    }
    auto *dsi=hosts.open(0xae94000,0x3000);
    if (!dsi || measure(ctl)!=nativeHz) return false;
    for (unsigned i=0;i<2;++i) {
        auto *p=ctl+(0x35000+4096*i)/4;
        auto *host=dsi+8192*i/4;
        if (p[2]!=0x2640010 || p[3]!=612*2050 || p[7]!=612*184 ||
            p[9]!=612*2024-1 || host[1]!=0x1f7 || host[9]!=0x1d90050 ||
            host[10]!=0x7e800b8 || host[11]!=0x8010263 || host[0x1e8/4]) {
            printf("lapis refresh: unexpected timing link=%u\n",i);
            return false;
        }
    }
    auto *buf=buffer.open(scratch,0x4000);
    if (!buf) return false;
    uint32_t save[commandBytes/4];
    for (unsigned i=0;i<commandBytes/4;++i) save[i]=buf[i];
    // Both links have an active end of 473. At constant PLL and vtotal,
    // 612 * 120 / 144 = 510 leaves 37 cycles of HFP. Shrinking VFP instead
    // would require 1708 lines, less than the 1840 active rows.
    bool ok=apply(ctl,dsi,buf,510);
    if (!ok && !apply(ctl,dsi,buf,612)) printf("lapis refresh: restore unconfirmed\n");
    for (unsigned i=0;i<commandBytes/4;++i) buf[i]=save[i];
    __asm__ volatile("dsb sy" ::: "memory");
    return ok;
}
}

extern "C" unsigned lapis_refresh_hz() { return effectiveHz; }

extern "C" void lapis_prepare_refresh() {
    unsigned want=60;
    PE_parse_boot_argn("vsync",&want,sizeof(want));
    if (want==120 || want==144) effectiveHz=120;
    if (want==144 && switchPanel()) effectiveHz=144;
    printf("lapis refresh: requested=%u effective=%u\n",want,effectiveHz);
}
