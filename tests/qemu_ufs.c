// SPDX-License-Identifier: BSD-2-Clause-Patent
// AAVMF / QEMU virt ONLY. Identity-mapped coherent DMA, one slot, no hardware use.
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include "driver_bytes.h"
#ifdef TEST_DIAG
#include "diag_bytes.h"
#include <Protocol/LoadedImage.h>
enum { NORMAL, IO_ERROR, NEW_MEDIA, BAD_GPT };
static unsigned fault;
static unsigned diagReads;
static int diagActive;
#endif
#ifdef TEST_WARM_GATE
#include "warm_bytes.h"
#endif
#include "../firmware/dualboot/ufs_io.h"
#include <Protocol/PciIo.h>

enum { BLOCK = 4096, LAST = 60884991 };
static EFI_GUID bio = EFI_BLOCK_IO_PROTOCOL_GUID, dp = EFI_DEVICE_PATH_PROTOCOL_GUID;
static EFI_GUID part = EFI_PARTITION_INFO_PROTOCOL_GUID;
static UINT8 bounce[BLOCK];
static EFI_BOOT_SERVICES *bs;
static EFI_SYSTEM_TABLE *sys;
static EFI_PCI_IO_PROTOCOL *pci;
static EFI_PHYSICAL_ADDRESS dma;
static EFI_GUID pciId = EFI_PCI_IO_PROTOCOL_GUID;
static UINT8 ufsPath[] = {1,4,20,0,0xc1,0x45,0x08,0x86,9,0xbe,0x55,0x43,
    0x8b,0xc1,0x30,0xd6,0x4f,0xf8,0xe6,0x3a,127,255,4,0};

static void copy(UINT8 *dst, const void *src, UINTN n) {
    const UINT8 *p = src;
    while (n--) *dst++ = *p++;
}

static void say(CHAR16 *s) {
    sys->ConOut->OutputString(sys->ConOut,s);
}

static int reg(UINT32 off, UINT32 v) {
    return !EFI_ERROR(pci->Mem.Write(pci,EfiPciIoWidthUint32,0,off,1,&v));
}

static int poll(UINT32 off, UINT32 mask, UINT32 want) {
    for (unsigned i = 0; i < 1000; i++) {
        UINT32 v;
        if (EFI_ERROR(pci->Mem.Read(pci,EfiPciIoWidthUint32,0,off,1,&v))) return 0;
        if ((v & mask) == want) return 1;
        bs->Stall(100);
    }
    return 0;
}

static int init(void) {
    EFI_HANDLE *list;
    UINTN n;
    if (EFI_ERROR(bs->LocateHandleBuffer(ByProtocol,&pciId,NULL,&n,&list))) return 0;
    for (UINTN i = 0; i < n; i++) {
        EFI_PCI_IO_PROTOCOL *io;
        UINT32 h[3];
        if (!EFI_ERROR(bs->HandleProtocol(list[i],&pciId,(VOID **)&io)) &&
            !EFI_ERROR(io->Pci.Read(io,EfiPciIoWidthUint32,0,3,h)) &&
            h[0] == 0x00131b36 && h[2]>>16 == 0x109) pci = io;
    }
    bs->FreePool(list);
    if (!pci || EFI_ERROR(pci->Attributes(pci,EfiPciIoAttributeOperationEnable,
        EFI_PCI_IO_ATTRIBUTE_MEMORY|EFI_PCI_IO_ATTRIBUTE_BUS_MASTER,NULL)) ||
        EFI_ERROR(bs->AllocatePages(AllocateAnyPages,EfiBootServicesData,3,&dma))) return 0;
    return reg(0x34,1) && poll(0x34,1,1) && reg(0x90,0x16) && poll(0x20,1024,1024) &&
        reg(0x20,1024) && poll(0x30,1,1) && reg(0x50,dma) && reg(0x54,dma>>32) && reg(0x60,1);
}

static int getReg(UINT32 off, UINT32 *v) {
    return !EFI_ERROR(pci->Mem.Read(pci,EfiPciIoWidthUint32,0,off,1,v));
}

static void barrier(int before) {
    __asm__ volatile("dsb sy" ::: "memory");
    // QEMU 8.2 writes the sense segment length as host LE (14 00 for 20 bytes).
    UINT8 *r = (UINT8 *)dma+4224;
    if (!before && (r[10] == 20 || r[10] == 2) && !r[11]) { r[11] = r[10]; r[10] = 0; }
}

static void stall(unsigned us) { bs->Stall(us); }
static UfsQueue queue = {.get=getReg,.put=reg,.sync=barrier,.delay=stall};

static EFI_STATUS EFIAPI fetch(EFI_BLOCK_IO_PROTOCOL *io, UINT32 mid, EFI_LBA lba,
                                UINTN bytes, VOID *dst) {
    (void)io;
#ifdef TEST_DIAG
    if (diagActive) {
        if (diagReads++ || lba != 1 || bytes != BLOCK || !dst) return EFI_ACCESS_DENIED;
        if (fault == IO_ERROR) return EFI_DEVICE_ERROR;
        if (fault == NEW_MEDIA) { io->Media->MediaId++; return EFI_SUCCESS; }
        if (fault == BAD_GPT) { *(UINT8 *)dst = 0; return EFI_SUCCESS; }
    }
#endif
    if (mid || bytes != BLOCK || lba > LAST || !dst || ((UINTN)dst % BLOCK)) return EFI_INVALID_PARAMETER;
    return transfer(&queue,0,lba,dst) == UfsOk ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

static EFI_BLOCK_IO_MEDIA raw = {.MediaPresent=TRUE,.ReadOnly=TRUE,.BlockSize=BLOCK,.LastBlock=LAST};
static EFI_BLOCK_IO_PROTOCOL source = {EFI_BLOCK_IO_PROTOCOL_REVISION,&raw,NULL,fetch,NULL,NULL};

#define FILE_NAME L"\\EFI\\BOOT\\BOOTAA64.EFI"
static UINT8 filePath[256];

static EFI_STATUS load(EFI_HANDLE image) {
    EFI_HANDLE driver;
    EFI_STATUS s = bs->LoadImage(FALSE,image,NULL,LapisUfs_efi,LapisUfs_efi_len,&driver);
    if (EFI_ERROR(s)) return s;
    return bs->StartImage(driver,NULL,NULL);
}

#ifdef TEST_DIAG
static int diagnose(EFI_HANDLE image, EFI_STATUS expected, unsigned reads) {
    EFI_HANDLE app;
    if (EFI_ERROR(bs->LoadImage(FALSE,image,NULL,LapisDiag_efi,LapisDiag_efi_len,&app))) return 0;
    diagActive = 1;
    diagReads = 0;
    EFI_STATUS status = bs->StartImage(app,NULL,NULL);
    diagActive = 0;
    return status == expected && diagReads == reads;
}

// Controlled LoadedImage fixture: first outside, then inside the callback range.
// No vendor code is loaded. The fixture is removed before booting the menu.
static int checkDiag(EFI_HANDLE image) {
    EFI_GUID loaded = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_HANDLE mock = NULL;
    static UINT8 fv[] = {4,6,20,0,0x8e,0xcd,0x35,0x0d,0xea,0x97,0x9a,0x4f,
                         0x96,0xaf,0x0f,0x0d,0x89,0xf7,0x65,0x67,127,255,4,0};
    static EFI_LOADED_IMAGE_PROTOCOL fixture = {
        .Revision=EFI_LOADED_IMAGE_PROTOCOL_REVISION,.FilePath=(void *)fv,.ImageSize=4
    };
    say(L"LAPIS MOCK FV BEGIN\r\n");
    fixture.ImageBase = (void *)((UINTN)fetch+4);
    if (EFI_ERROR(bs->InstallMultipleProtocolInterfaces(&mock,&loaded,&fixture,NULL))) return 0;
    fault = IO_ERROR;
    if (!diagnose(image,EFI_DEVICE_ERROR,1)) return 0;
    fault = NEW_MEDIA;
    if (!diagnose(image,EFI_MEDIA_CHANGED,1)) return 0;
    raw.MediaId = 0;
    fault = BAD_GPT;
    if (!diagnose(image,EFI_VOLUME_CORRUPTED,1)) return 0;
    fixture.ImageBase = (void *)(UINTN)fetch;
    fault = NORMAL;
    if (!diagnose(image,EFI_SUCCESS,1) ||
        EFI_ERROR(bs->UninstallMultipleProtocolInterfaces(mock,&loaded,&fixture,NULL))) return 0;
    say(L"LAPIS MOCK FV END\r\n");
    return 1;
}
#else
#define diagnose(image,status,reads) 1
#define checkDiag(image) 1
#endif

#ifdef TEST_REPORT
#include "report_bytes.h"
#include <Guid/EventGroup.h>
#include "../firmware/dualboot/diag_log.h"
static void EFIAPI noop(EFI_EVENT e, VOID *arg) { (void)e; (void)arg; }
static int bootReport(EFI_HANDLE image) {
    EFI_HANDLE driver;
    EFI_EVENT trigger;
    EFI_GUID ready=EFI_EVENT_GROUP_READY_TO_BOOT, id=REPORT_GUID;
    if (EFI_ERROR(bs->LoadImage(FALSE,image,NULL,LapisVmReport_efi,LapisVmReport_efi_len,&driver)) ||
        EFI_ERROR(bs->StartImage(driver,NULL,NULL)) ||
        EFI_ERROR(bs->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,noop,NULL,&ready,&trigger))) return 0;
    if (EFI_ERROR(bs->SignalEvent(trigger)) || EFI_ERROR(bs->SignalEvent(trigger))) return 0;
    bs->CloseEvent(trigger);
    for (UINTN i=0;i<sys->NumberOfTableEntries;i++) {
        EFI_CONFIGURATION_TABLE *t=sys->ConfigurationTable+i;
        unsigned j=0;
        while (j<16 && ((UINT8 *)&id)[j]==((UINT8 *)&t->VendorGuid)[j]) j++;
        if (j!=16) continue;
        DiagReport *r=t->VendorTable;
        UINT32 crc;
        if (r->magic!=REPORT_MAGIC || r->used>=4096 || r->truncated ||
            EFI_ERROR(bs->CalculateCrc32(r->text,r->used,&crc)) || crc!=r->checksum) return 0;
#ifdef REPORT_MISSING
        if (r->status!=EFI_NOT_FOUND) return 0;
#else
        if (r->status!=EFI_SUCCESS) return 0;
#endif
        say(L"LAPIS REPORT CRC PASS\r\n");
        return 1;
    }
    return 0;
}
#endif

static void test(EFI_HANDLE image) {
    EFI_HANDLE h = NULL, child;
    if (load(image) != EFI_NOT_FOUND) { say(L"Unexpected provider\r\n"); return; }
#ifdef TEST_WARM_GATE
    if (EFI_ERROR(bs->LoadImage(FALSE,image,NULL,LapisWarm_efi,LapisWarm_efi_len,&child)) ||
        bs->StartImage(child,NULL,NULL) != EFI_ACCESS_DENIED) return;
    say(L"LAPIS WARM GUARD PASS\r\n");
#endif
    if (!diagnose(image,EFI_NOT_FOUND,0)) return;
#if defined(TEST_REPORT) && defined(REPORT_MISSING)
    if (!bootReport(image)) return;
#endif
    if (!init()) { say(L"UFS init failed\r\n"); return; }
    queue.cpu = (void *)dma;
    queue.bus = dma;
    if (capacityCheck(&queue) != UfsOk) { say(L"Capacity failed\r\n"); return; }
    say(L"LAPIS UFS LUN0 4096 PASS\r\n");
    EFI_HANDLE second = NULL;
    static UINT8 other[] = {1,1,6,0,0,1,3,MSG_UFS_DP,6,0,0,0,127,255,4,0};
    if (EFI_ERROR(bs->InstallMultipleProtocolInterfaces(&h,&dp,ufsPath,&bio,&source,NULL))) return;
#if defined(TEST_REPORT) && !defined(REPORT_MISSING)
    raw.IoAlign = BLOCK;
    if (!bootReport(image)) return;
#endif
    raw.RemovableMedia = TRUE;
    if (load(image) != EFI_NOT_FOUND) return;
    raw.RemovableMedia = FALSE;
    raw.IoAlign = 8192;
    if (!diagnose(image,EFI_NO_MAPPING,0)) return;
    if (load(image) != EFI_NOT_FOUND) return;
    raw.IoAlign = BLOCK;
    if (EFI_ERROR(bs->InstallMultipleProtocolInterfaces(&second,&dp,other,&bio,&source,NULL)) ||
        !diagnose(image,EFI_NO_MAPPING,0) || load(image) != EFI_NO_MAPPING ||
        EFI_ERROR(bs->UninstallMultipleProtocolInterfaces(second,&dp,other,&bio,&source,NULL)) ||
        !checkDiag(image) || EFI_ERROR(load(image))) { say(L"ESP discovery failed\r\n"); return; }
    EFI_HANDLE *list;
    UINTN n;
    EFI_BLOCK_IO_PROTOCOL *ro;
    EFI_DEVICE_PATH_PROTOCOL *path;
    if (EFI_ERROR(bs->LocateHandleBuffer(ByProtocol,&part,NULL,&n,&list)) || n != 1 ||
        EFI_ERROR(bs->HandleProtocol(list[0],&bio,(VOID **)&ro)) ||
        EFI_ERROR(bs->HandleProtocol(list[0],&dp,(VOID **)&path))) return;
    bs->FreePool(list);
    raw.MediaId++;
    if (ro->ReadBlocks(ro,0,0,BLOCK,bounce) != EFI_MEDIA_CHANGED) return;
    raw.MediaId--;
    if (!ro->Media->ReadOnly || !ro->Media->LogicalPartition ||
        ro->WriteBlocks(ro,0,0,BLOCK,bounce) != EFI_WRITE_PROTECTED ||
        ro->ReadBlocks(ro,0,ro->Media->LastBlock+1,BLOCK,bounce) != EFI_INVALID_PARAMETER ||
        ro->ReadBlocks(ro,1,0,BLOCK,bounce) != EFI_MEDIA_CHANGED ||
        load(image) != EFI_ALREADY_STARTED) return;
#ifdef TEST_DIAG
    say(L"LAPIS DIAG PASS\r\n");
#endif
    say(L"LAPIS ESP RO PASS\r\n");
    UINTN off = sizeof(VENDOR_DEVICE_PATH)+sizeof(HARDDRIVE_DEVICE_PATH);
    copy(filePath,path,off);
    filePath[off] = MEDIA_DEVICE_PATH;
    filePath[off+1] = MEDIA_FILEPATH_DP;
    filePath[off+2] = 4+sizeof(FILE_NAME);
    copy(filePath+off+4,FILE_NAME,sizeof(FILE_NAME));
    copy(filePath+off+4+sizeof(FILE_NAME),(UINT8 *)path+off,4);
    if (EFI_ERROR(bs->LoadImage(FALSE,image,(void *)filePath,NULL,0,&child))) {
        say(L"ESP LoadImage failed\r\n");
        return;
    }
    say(L"LAPIS ESP BOOTAA64 PASS\r\n");
    bs->StartImage(child,NULL,NULL);
}

EFI_STATUS EFIAPI probe(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    sys = st;
    bs = st->BootServices;
    test(image);
    say(L"LAPIS VM STOP\r\n");
    for (;;) bs->Stall(1000000);
}
