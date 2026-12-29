// SPDX-License-Identifier: BSD-2-Clause-Patent
// Explicit board handoff, never dispatched automatically. This unit is linked
// only into the optional warm driver, not LapisUfs.efi or the production FV.
// Updated with HA2437CC B-140..B-142 hardware fixes: quiesce live UTRLRSR=1,
// 7-page (4 table + 3 DMA) SMMU stage-1 mapping, W-LUN 0xD0 active wake, and
// QHEE-safe teardown on ExitBootServices / abort.
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include "sm8650_queue.h"

extern int mapStream(uint64_t phys);
extern int unmapStream(void);
static EFI_BOOT_SERVICES *services;
static EFI_EVENT exitEvent;
static SavedList list;
static EFI_PHYSICAL_ADDRESS pages;
static UINT32 cacheLine = 64;
static int online;

static UINT32 mmio(UINTN base, unsigned off) {
    UINT32 v = *(volatile UINT32 *)(base+off);
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
}
static UINT32 gcc(unsigned off) { return mmio(LAPIS_GCC,off); }
static int get(UINT32 off, UINT32 *v) {
    *v = mmio(LAPIS_HCI,off);
    return 1;
}
static int put(UINT32 off, UINT32 v) {
    if (off != 0x20 && off != 0x50 && off != 0x54 && off != 0x58 && off != 0x60) return 0;
    *(volatile UINT32 *)(UINTN)(LAPIS_HCI+off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
    return 1;
}
static void syncDma(int before) {
    for (UINTN i=pages+16384; i<pages+22u*4096u; i+=cacheLine) {
        if (before) __asm__ volatile("dc civac, %0" :: "r"(i) : "memory");
        else __asm__ volatile("dc ivac, %0" :: "r"(i) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
static void delay(unsigned us) { services->Stall(us); }
static UfsQueue u = {.bus=LAPIS_IOVA,.get=get,.put=put,.sync=syncDma,.delay=delay};

static int stop(void) {
    online = 0;
    // Never free pages under a live doorbell, even after timeout.
    return (!list.owned || clocks(gcc)) && endList(&u,&list) && unmapStream();
}
static void EFIAPI leave(EFI_EVENT event, VOID *ctx) {
    (void)event; (void)ctx;
    if (online) stop();
}

int warmReadBlocks(UINT32 lba, UINT16 blocks, VOID *dst) {
    if (!online || !clocks(gcc)) return 0;
    EFI_TPL old = services->RaiseTPL(TPL_NOTIFY);
    int ok = transferBlocks(&u,lba,blocks,dst) == UfsOk;
    services->RestoreTPL(old);
    return ok;
}

int warmRead(UINT32 lba, VOID *dst) {
    return warmReadBlocks(lba,1,dst);
}

EFI_STATUS warmAbort(void) {
    services->CloseEvent(exitEvent);
    if (!stop()) return EFI_DEVICE_ERROR;
    services->FreePages(pages,22);
    return EFI_SUCCESS;
}

EFI_STATUS warmStart(EFI_HANDLE image, EFI_BOOT_SERVICES *bs) {
    EFI_GUID loaded = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_LOADED_IMAGE_PROTOCOL *li;
    // Board loader must provide this contract explicitly: MMIO mapped as
    // device memory, identity-mapped RAM, exclusive controller, clocks held.
    static const CHAR8 contract[] = "lapis-sm8650-exclusive-warm-v1";
    if (EFI_ERROR(bs->HandleProtocol(image,&loaded,(VOID **)&li)) ||
        !li->LoadOptions || li->LoadOptionsSize != sizeof(contract)) return EFI_ACCESS_DENIED;
    for (UINTN i=0; i<sizeof(contract); i++)
        if (((CHAR8 *)li->LoadOptions)[i] != contract[i]) return EFI_ACCESS_DENIED;
    UINT64 ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    cacheLine = 4u << ((ctr>>16)&15u);
    if (cacheLine < 16u || cacheLine > 256u || !clocks(gcc) || !warm(&u)) return EFI_NOT_READY;
    services = bs;
    pages = (1ULL<<36)-1;
    EFI_STATUS s = bs->AllocatePages(AllocateMaxAddress,EfiReservedMemoryType,22,&pages);
    if (EFI_ERROR(s)) return s;
    s = bs->CreateEvent(EVT_SIGNAL_EXIT_BOOT_SERVICES,TPL_NOTIFY,leave,NULL,&exitEvent);
    if (EFI_ERROR(s)) {
        bs->FreePages(pages,22);
        return s;
    }
    u.cpu = (void *)(pages+16384);
    s = EFI_NOT_READY;
    if (quiesceList(&u,&list) && mapStream(pages) && beginList(&u,&list)) {
        enum UfsResult r = ufsNop(&u);
        if (r == UfsOk) r = ufsWakeActive(&u);
        if (r == UfsOk) r = capacityCheck(&u);
        if (r == UfsOk) {
            online = 1;
            return EFI_SUCCESS;
        }
        s = r == UfsSleep ? EFI_NOT_READY : r == UfsTimeout ? EFI_TIMEOUT : EFI_DEVICE_ERROR;
    }
    return EFI_ERROR(warmAbort()) ? EFI_DEVICE_ERROR : s;
}
