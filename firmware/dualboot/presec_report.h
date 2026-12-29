// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <PiDxe.h>
#include <Guid/HobList.h>
#include "presec_epoch.h"
#include "presec.c"
#include "presec_board.h"
#include "presec_log.h"
#if defined(LAPIS_WARM_GPT) && defined(LAPIS_BOARD_RAMOOPS)
#include "warm_gpt.h"
#endif
#if defined(LAPIS_DUALBOOT_DXE) && defined(LAPIS_BOARD_RAMOOPS)
#include "../overlay/Platforms/Lenovo/tb520fuPkg/Drivers/LapisUfsDxe/LapisUfsStatus.h"
#endif

static EFI_SYSTEM_TABLE *sys;
static EFI_BOOT_SERVICES *bs;
static DiagReport report, envelope;
static void logText(const char *s) { append(&report,s); }
static void show(const char *key, UINT32 v) {
    char hex[9]={0};
    hex8(hex,v);
    logText(key);
    logText(hex);
}
static int equalGuid(const EFI_GUID *a,const EFI_GUID *b) {
    for (unsigned i=0;i<16;i++) if (((const UINT8 *)a)[i]!=((const UINT8 *)b)[i]) return 0;
    return 1;
}
static const LapisHandoff *findSample(const void *list, UINTN bound) {
    EFI_GUID key=LAPIS_PRE_GUID;
    const LapisHandoff *found=NULL;
    const UINT8 *ptr=list;
    if (!ptr || ((UINTN)ptr&7)) return NULL;
    for (unsigned i=0;i<16384 && bound>=8;i++) {
        const EFI_HOB_GENERIC_HEADER *hdr=(const void *)ptr;
        UINTN n=hdr->HobLength;
        if (n<8 || n>bound || (n&7)) return NULL;
        if (hdr->HobType==EFI_HOB_TYPE_END_OF_HOB_LIST) return n==8 ? found : NULL;
        if (hdr->HobType==EFI_HOB_TYPE_GUID_EXTENSION) {
            const EFI_HOB_GUID_TYPE *g=(const void *)ptr;
            if (n<sizeof(*g)) return NULL;
            if (equalGuid(&g->Name,&key)) {
                if (found || n!=sizeof(*g)+sizeof(*found)) return NULL;
                found=(const void *)(g+1);
            }
        }
        ptr+=n;
        bound-=n;
    }
    return NULL;
}

static int render(const LapisHandoff *h, volatile Console *c, unsigned capacity) {
    logText("TB520FU / PRE-SEC   SID 0060   UFS HCI   /   Android menu in 8s\r\n");
    show("Build ",PRE_EPOCH);
    report.status=EFI_NOT_FOUND;
    if (!h) { logText("   NO HOB\r\n"); return 0; }
    const PreRecord *r=&h->record;
    report.status=EFI_COMPROMISED_DATA;
    if (!pre_valid(r) || h->version!=3 || h->ufs.sum!=crc((const uint8_t *)&h->ufs,sizeof(h->ufs)-4) || h->sum!=pre_meta(h) ||
        (r->epoch && r->epoch!=PRE_EPOCH)) {
        logText("   INVALID HOB\r\n");
        return 0;
    }
    show("   EL ",h->el); show("   SCTLR ",h->sctlr);
    show("\r\nReads ",h->reads); show("   failed offset ",h->failed);
    static const char *const names[]={"DENIED","GEOMETRY","INVALID","CHANGED",
        "NONE","MULTIPLE","BYPASS","FAULT","ROUTE_ONLY","DISABLED","TRANSLATED",
        "SHARED","MASKED","GLOBAL_FAULT"};
    logText("\r\nLAPIS PRESEC "); logText(names[r->state]);
    show("   CR ",r->cr); show("   GFSR ",r->gfsr);
    show(" MA ",(r->cr>>16)&15);
    show(" MT ",(r->cr>>20)&1);
    show("\r\nID0 ",r->id0); show("   ID1 ",r->id1); show("   ID2 ",r->id2);
    if (r->state>=PRE_NONE && r->epoch==PRE_EPOCH && r->el==h->el) {
        show("\r\nMatches ",r->matches); show("   slot ",r->first);
        if (r->matches==1 && r->first<PRE_GROUPS) {
            show("   CB ",r->bank);
            show("\r\nSMR ",r->slot[r->first].smr); show("   S2CR ",r->slot[r->first].route);
            show("   display alias ",r->displayAlias);
            show("\r\nPeers ",r->peers); show("   Lanai display peers ",r->displayPeers);
        }
        if (r->ctl!=UINT32_MAX) {
            show("\r\nCB0 SCTLR ",r->ctl);
            logText((r->ctl&1)?"   M=1":"   M=0");
        } else logText(h->failed==0x80000?"\r\nCB0 READ FAILED":"\r\nCB0 NOT SAMPLED");
        unsigned total=0,printed=0;
        for (unsigned i=0;i<PRE_GROUPS;i++) total+=r->slot[i].smr>>31;
        show("\r\nValid ",total);
        logText("   SLOT SMR S2CR");
        for (unsigned i=0;i<PRE_GROUPS;i++) {
            PreSlot slot=r->slot[i];
            if (!(slot.smr>>31)) continue;
            char index[9]={0};
            hex8(index,i);
            logText(printed++%(total<=10?1:6)?" ":"\r\n");
            logText(index+6);
            show(" ",slot.smr); show(" ",slot.route);
        }
        report.status=EFI_SUCCESS;
    }
    static const char *const states[]={"SKIP","CLOCK","DENIED","INVALID","HCE_OFF",
        "FATAL","MCQ","PENDING","RUNNING","STOPPED","NOT_READY","CHANGED"};
    for (unsigned i=0;i<2;i++) {
        const UfsPoint *p=&h->ufs.point[i];
        const uint32_t *w=p->word;
        logText(i?"\r\nHCI B ":"\r\nHCI A ");
        logText(p->state<=U_CHANGE?states[p->state]:"BAD");
        if (w[AHB]==AHB_AUTO_OFF) logText(" AHB HWCG/OFF");
        if (p->failed) show(" at ",p->failed);
        if (p->state==U_SKIP) continue;
        show("\r\nGDSC ",w[GDSC]); show(" AXI ",w[AXI]); show(" AHB ",w[AHB]);
        show(" AGGR ",w[AGGR]); show(" ICE ",w[ICE_CLK]);
        if (w[CAP]==UINT32_MAX) {
            if (w[VER]!=UINT32_MAX) show(" VER ",w[VER]);
            continue;
        }
        show("\r\nCAP ",w[CAP]); show(" VER ",w[VER]); show(" HCE ",w[HCE]);
        show(" HCS ",w[HCS]); show(" CFG ",w[CFG]);
        show("\r\nIS ",w[IRQ]); show(" IE ",w[IE]); show(" DB ",w[DB]); show(" TM ",w[TM]);
        show(" RUN ",w[RUN]); show(" TMR ",w[TMRUN]);
        show("\r\nRING ",w[UTRLBAU]); show(":",w[UTRLBA]);
        show(" TM ",w[UTMRLBAU]); show(":",w[UTMRLBA]);
        show(" AHIT ",w[AHIT]); show(" CNR ",w[UTRLCNR]);
    }
    show("\r\nDelta ",h->ufs.changed);
    logText("   DMA ownership unknown.");
    if (!pre_format(&envelope,r,PRE_EPOCH)) { logText(" FORMAT SKIP\r\n"); return 0; }
    append(&envelope,"LAPIS HCI2 ");
    const uint8_t *raw=(const uint8_t *)&h->ufs;
    for (unsigned i=0;i<sizeof(h->ufs);i++) {
        char digits[]={"0123456789abcdef"[raw[i]>>4],"0123456789abcdef"[raw[i]&15],0};
        append(&envelope,digits);
    }
    append(&envelope,"\r\n");
    uint32_t sig=c->sig,start=c->start,n=c->size;
    show("\r\nConsole sig ",sig); show(" start ",start); show(" size ",n);
    show("\r\nFree ",n<=capacity?capacity-n:0); show(" need ",RECORD_TOTAL);
    static const char *const reasons[]={"READY","BAD_SIG","BOUNDS","FULL","RING","SPACE","FRAME"};
    enum LogGate gate=log_gate(sig,start,n,capacity,&envelope);
    logText("   "); logText(reasons[gate]); logText("\r\n");
    if (gate!=LOG_READY) return 0;
    if (!retain(c,capacity,&envelope)) { logText("RECHECK FAILED\r\n"); return 0; }
    return 1;
}

#if defined(LAPIS_WARM_GPT) && defined(LAPIS_BOARD_RAMOOPS)
static uint32_t wg_mmio_r(UINTN base, uint32_t off) {
    uint32_t v = *(volatile uint32_t *)(base + off);
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
}
static void wg_mmio_w(UINTN base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(base + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}
static uint32_t wg_gcc_r(void *ctx, uint32_t off) { (void)ctx; return wg_mmio_r(0x00177000u, off); }
static uint32_t wg_hci_r(void *ctx, uint32_t off) { (void)ctx; return wg_mmio_r(0x01d84000u, off); }
static void wg_hci_w(void *ctx, uint32_t off, uint32_t v) { (void)ctx; wg_mmio_w(0x01d84000u, off, v); }
static uint32_t wg_smmu_r(void *ctx, uint32_t off) { (void)ctx; return wg_mmio_r(0x15000000u, off); }
static void wg_smmu_w(void *ctx, uint32_t off, uint32_t v) { (void)ctx; wg_mmio_w(0x15000000u, off, v); }
static void wg_cache_clean(void *ctx, void *addr, uint32_t bytes) {
    uint32_t line = *(uint32_t *)ctx;
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)(line - 1u);
    uintptr_t end = (uintptr_t)addr + bytes;
    for (; p < end; p += line) __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}
static void wg_cache_inv(void *ctx, void *addr, uint32_t bytes) {
    uint32_t line = *(uint32_t *)ctx;
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)(line - 1u);
    uintptr_t end = (uintptr_t)addr + bytes;
    for (; p < end; p += line) __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}
static void wg_delay(void *ctx, uint32_t us) { (void)ctx; bs->Stall(us); }
static void show64(const char *key, UINT64 v) {
    logText(key);
    if (v >> 32) { show("", (UINT32)(v >> 32)); logText(":"); }
    show("", (UINT32)v);
}
static int runWarmGpt(const LapisHandoff *h, volatile Console *c, unsigned capacity) {
    int eligible = 1;
    if (h) {
        const PreRecord *r = &h->record;
        logText("TB520FU / WARM-GPT   READ-ONLY LUN0   /   Android menu in 8s\r\n");
        show("Build ", PRE_EPOCH); show("   EL ", h->el); show("   CR ", r->cr);
        show("   CB0 ", r->ctl);
        show("\r\nPRE RING ", h->ufs.point[0].word[UTRLBA]);
        show(" TM ", h->ufs.point[0].word[UTMRLBA]);
        show(" RUN ", h->ufs.point[0].word[RUN]);
        show(" DELTA ", h->ufs.changed);
        eligible = (r->state == PRE_DISABLED && r->ctl == 0x0a9f00e0u &&
                    h->ufs.changed == 0u &&
                    (h->ufs.point[0].state == U_RUNNING || h->ufs.point[0].state == U_STOPPED) &&
                    h->ufs.point[1].state == h->ufs.point[0].state);
    } else {
        logText("TB520FU / WARM-STD (STOCK SEC + DETACH)   /   Android menu in 8s\r\n");
        show("Build ", PRE_EPOCH);
        show("   SMR0 ", wg_smmu_r(NULL, 0x800u));
        show("   S2CR0 ", wg_smmu_r(NULL, 0xc00u));
        show("   CR0 ", wg_smmu_r(NULL, 0x00u));
    }
    if (!eligible) {
        logText("\r\nWARM GPT SKIPPED (presec gate)\r\n");
        report.status = EFI_NOT_READY;
    } else {
        uint64_t ctr = 0;
        __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
        uint32_t line = 4u << ((ctr >> 16) & 15u);
        EFI_PHYSICAL_ADDRESS pages = (1ULL << 36) - 1ULL;
        UINT8 *scratch = NULL;
        if (line < 16u || line > 256u ||
            EFI_ERROR(bs->AllocatePages(AllocateMaxAddress, EfiReservedMemoryType, 7, &pages)) ||
            EFI_ERROR(bs->AllocatePool(EfiBootServicesData, WG_PAGE * (WG_TABLE_BLKS + 1u), (VOID **)&scratch))) {
            logText("\r\nWARM GPT ALLOC FAILED\r\n");
            report.status = EFI_OUT_OF_RESOURCES;
        } else {
            WarmOps ops = {
                wg_gcc_r, wg_hci_r, wg_hci_w, wg_smmu_r, wg_smmu_w,
                wg_cache_clean, wg_cache_inv, wg_delay, &line,
                (uint64_t *)(uintptr_t)pages, (uint64_t)pages,
                (uint8_t *)(uintptr_t)(pages + 4u * WG_PAGE), (uint64_t)(pages + 4u * WG_PAGE)
            };
            static WarmResult res;
            wg_run(&ops, &res, scratch);
            bs->FreePool(scratch);
            if (res.teardown_ok && !res.poisoned) bs->FreePages(pages, 7);
            logText("\r\nWARM "); logText(res.ok ? "PASS" : "FAIL");
            logText(" stage="); logText(res.stage ? res.stage : "?");
            logText(res.teardown_ok ? " TD=OK" : " TD=FAIL");
            show(" slot=", res.smmu_slot); show(" cb=", res.smmu_bank);
            show("\r\nFSR ", res.smmu_fsr); show(" GFSR ", res.smmu_gfsr);
            show(" PWR ", res.pwr_mode); show("->", res.pwr_after);
            if (res.sense_key != UINT32_MAX) {
                show(" SK ", res.sense_key); show(" ASC ", res.sense_asc); show(" Q ", res.sense_ascq);
            }
            show("\r\nCAP10 last=", res.last_lba); show(" blk=", res.block_bytes);
            logText(res.pmbr_ok ? " PMBR=OK" : " PMBR=NO");
            logText(res.gpt1_ok ? " GPT1=OK" : " GPT1=NO");
            logText(res.entries_ok ? " ARR=OK" : " ARR=NO");
            logText(res.gpt2_ok ? " GPT2=OK" : " GPT2=NO");
            if (res.gpt1_ok) {
                show("\r\nGPT ent=", res.gpt_entries); show(" esz=", res.gpt_entry_size);
                show(" active=", res.active_parts); show(" crc=", res.gpt_arr_crc);
                show64(" usable=", res.gpt_first_usable); show64("..", res.gpt_last_usable);
            }
            for (uint32_t i = 0; i < res.shown_parts; i++) {
                logText(i % 2 ? "   " : "\r\n");
                logText(res.parts[i].name);
                show64(" ", res.parts[i].first);
                show64("..", res.parts[i].last);
            }
            logText("\r\n");
            report.status = (res.ok && res.teardown_ok) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
        }
    }
    uint32_t sig = c->sig, start = c->start, n = c->size;
    show("Console sig ", sig); show(" start ", start); show(" size ", n);
    static const char *const reasons[] = {"READY","BAD_SIG","BOUNDS","FULL","RING","SPACE","FRAME"};
    enum LogGate gate = log_gate(sig, start, n, capacity, &report);
    logText(" "); logText(reasons[gate]); logText("\r\n");
    if (gate != LOG_READY) return 0;
    return retain(c, capacity, &report);
}
#endif

#if defined(LAPIS_DUALBOOT_DXE) && defined(LAPIS_BOARD_RAMOOPS)
static int runDualbootDxeReport(volatile Console *c, unsigned capacity) {
    (void)findSample; (void)render; (void)envelope;
    logText("TB520FU / DUALBOOT LapisUfsDxe (IN-FV APRIORI)   /   Android menu in 8s\r\n");
    show("Build ", PRE_EPOCH);
    EFI_GUID key = LAPIS_UFS_STATUS_GUID;
    const LAPIS_UFS_STATUS *st = NULL;
    for (UINTN i = 0; i < sys->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *t = sys->ConfigurationTable + i;
        if (equalGuid(&t->VendorGuid, &key)) { st = t->VendorTable; break; }
    }
    if (!st || st->Magic != LAPIS_UFS_STATUS_MAGIC || st->Version != LAPIS_UFS_STATUS_VERSION) {
        logText("\r\nDXE STATUS MISSING OR INVALID\r\n");
        report.status = EFI_NOT_FOUND;
    } else {
        show("   SMR0 ", st->Smr0); show("   S2CR0 ", st->S2cr0); show("   CR0 ", st->Cr0);
        logText("\r\nDXE "); logText(st->Ok ? "PASS" : "FAIL");
        logText(" stage="); logText(st->Stage[0] ? st->Stage : "?");
        logText(st->TeardownOk ? " TD=OK" : " TD=NO");
        logText(st->MultiReadOk ? " MULTI16=OK" : " MULTI16=NO");
        logText(st->EspFound ? " ESP=YES" : " ESP=NO");
        logText(st->Published ? " PUB=YES" : " PUB=NO");
        show("\r\nslot=", st->SmmuSlot); show(" cb=", st->SmmuBank);
        show(" FSR=", st->Fsr); show(" GFSR=", st->Gfsr);
        show(" PWR=", st->PwrBefore); show("->", st->PwrAfter);
        show("\r\nCAP10 last=", st->LastLba); show(" blk=", st->BlockBytes);
        logText(st->PmbrOk ? " PMBR=OK" : " PMBR=NO");
        logText(st->Gpt1Ok ? " GPT1=OK" : " GPT1=NO");
        logText(st->ArrOk ? " ARR=OK" : " ARR=NO");
        logText(st->Gpt2Ok ? " GPT2=OK" : " GPT2=NO");
        show("\r\nGPT ent=", st->GptEntries); show(" esz=", st->GptEntrySize);
        show(" active=", st->ActiveParts); show(" crc=", st->GptArrCrc);
        if (st->EspFound) {
            show("\r\nESP first=", st->EspFirst); show(" count=", st->EspCount);
        }
        logText("\r\n");
        report.status = st->Ok ? EFI_SUCCESS : EFI_DEVICE_ERROR;
    }
    uint32_t sig = c->sig, start = c->start, n = c->size;
    show("Console sig ", sig); show(" start ", start); show(" size ", n);
    static const char *const reasons[] = {"READY","BAD_SIG","BOUNDS","FULL","RING","SPACE","FRAME"};
    enum LogGate gate = log_gate(sig, start, n, capacity, &report);
    logText(" "); logText(reasons[gate]); logText("\r\n");
    if (gate != LOG_READY) return 0;
    return retain(c, capacity, &report);
}
#endif

static int boardReport(void) {
#if defined(LAPIS_DUALBOOT_DXE) && defined(LAPIS_BOARD_RAMOOPS)
    return runDualbootDxeReport((volatile Console *)(UINTN)0xa2000000, 0x200000 - sizeof(Console));
#elif defined(LAPIS_WARM_STD) && defined(LAPIS_BOARD_RAMOOPS)
    (void)findSample; (void)render; (void)envelope;
    return runWarmGpt(NULL, (volatile Console *)(UINTN)0xa2000000, 0x200000 - sizeof(Console));
#else
    EFI_GUID hob=HOB_LIST_GUID;
    const void *list=NULL;
    for (UINTN i=0;i<sys->NumberOfTableEntries;i++) {
        EFI_CONFIGURATION_TABLE *t=sys->ConfigurationTable+i;
        if (equalGuid(&t->VendorGuid,&hob)) { list=t->VendorTable; break; }
    }
#if defined(LAPIS_WARM_GPT) && defined(LAPIS_BOARD_RAMOOPS)
    const LapisHandoff *h = findSample(list, 0x200000);
    if (!h || !pre_valid(&h->record) || h->version != 3 ||
        h->ufs.sum != crc((const uint8_t *)&h->ufs, sizeof(h->ufs) - 4) ||
        h->sum != pre_meta(h) || (h->record.epoch && h->record.epoch != PRE_EPOCH)) {
        return render(h, (volatile Console *)(UINTN)0xa2000000, 0x200000 - sizeof(Console));
    }
    return runWarmGpt(h, (volatile Console *)(UINTN)0xa2000000, 0x200000 - sizeof(Console));
#elif defined(LAPIS_BOARD_RAMOOPS)
    return render(findSample(list,0x200000),(volatile Console *)(UINTN)0xa2000000,
                  0x200000-sizeof(Console));
#else
    static UINT32 mock[4096];
    return render(findSample(list,0x200000),(volatile Console *)mock,sizeof(mock)-sizeof(Console));
#endif
#endif
}
