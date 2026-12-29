// SPDX-License-Identifier: BSD-2-Clause-Patent
// AAVMF / QEMU virt ONLY. Identity-mapped coherent DMA, one slot, no hardware use.
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include "driver_bytes.h"
#include <Protocol/PciIo.h>

enum { BLOCK = 4096, LAST = 60884991 };
static EFI_GUID bio = EFI_BLOCK_IO_PROTOCOL_GUID, dp = EFI_DEVICE_PATH_PROTOCOL_GUID;
static EFI_GUID part = EFI_PARTITION_INFO_PROTOCOL_GUID;
static UINT8 bounce[BLOCK];
static int attention;

static void copy(UINT8 *dst, const void *src, UINTN n) {
    const UINT8 *p = src;
    while (n--) *dst++ = *p++;
}


static EFI_BOOT_SERVICES *bs;
static EFI_SYSTEM_TABLE *sys;
static EFI_PCI_IO_PROTOCOL *pci;
static EFI_PHYSICAL_ADDRESS dma;
static EFI_GUID pciId = EFI_PCI_IO_PROTOCOL_GUID;
static UINT8 ufsPath[] = {3,MSG_UFS_DP,6,0,0,0,127,255,4,0};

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

static void be32(UINT8 *p, UINT32 v) {
    for (int i = 3; i >= 0; i--,v >>= 8) p[i] = v;
}

// READ CAPACITY(10) or one READ(10). No arbitrary CDBs.
static int scsi(int capacity, UINT32 lba, void *dst) {
    UINT32 *t = (void *)dma, *c = t+1024;
    UINT8 *q = (void *)c, *r = q+128;
    UINTN data = dma+8192, len = capacity ? 8 : BLOCK;
    for (int i = 0; i < 2048; i++) t[i] = 0;
    t[0] = 0x15000000;
    t[2] = 15;
    t[4] = (UINTN)c;
    t[5] = (UINTN)c >> 32;
    t[6] = (32<<16)|16;
    t[7] = (64<<16)|1;
    c[64] = data;
    c[65] = data>>32;
    c[67] = len-1;
    q[0] = 1;
    q[1] = 0x40;
    be32(q+12,len);
    q[16] = capacity ? 0x25 : 0x28;
    if (!capacity) {
        be32(q+18,lba);
        q[24] = 1;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (!reg(0x58,1) || !poll(0x58,1,0)) return 0;
    __asm__ volatile("dsb sy" ::: "memory");
    attention = r[7] == 2 && (r[36]&15) == 6;
    if ((t[2]&255) || r[0] != 0x21 || r[2] || r[3] || r[6] || r[7] || r[12] || r[13] || r[14] || r[15]) return 0;
    copy(dst,(void *)data,len);
    return 1;
}

static EFI_STATUS EFIAPI fetch(EFI_BLOCK_IO_PROTOCOL *io, UINT32 mid, EFI_LBA lba,
                                UINTN bytes, VOID *dst) {
    (void)io;
    if (mid || bytes != BLOCK || lba > LAST || !dst || ((UINTN)dst % BLOCK)) return EFI_INVALID_PARAMETER;
    return scsi(0,lba,dst) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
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

static void test(EFI_HANDLE image) {
    EFI_HANDLE h = NULL, child;
    UINT8 actual[8], expected[8];
    if (load(image) != EFI_NOT_FOUND) { say(L"Unexpected provider\r\n"); return; }
    if (!init()) { say(L"UFS init failed\r\n"); return; }
    be32(expected,LAST);
    be32(expected+4,BLOCK);
    if (!scsi(1,0,actual) && !(attention && scsi(1,0,actual))) { say(L"CDB failed\r\n"); return; }
    for (int i = 0; i < 8; i++)
        if (actual[i] != expected[i]) { say(L"Capacity failed\r\n"); return; }
    say(L"LAPIS UFS LUN0 4096 PASS\r\n");
    EFI_HANDLE second = NULL;
    static UINT8 other[] = {1,1,6,0,0,1,3,MSG_UFS_DP,6,0,0,0,127,255,4,0};
    if (EFI_ERROR(bs->InstallMultipleProtocolInterfaces(&h,&dp,ufsPath,&bio,&source,NULL))) return;
    raw.RemovableMedia = TRUE;
    if (load(image) != EFI_NOT_FOUND) return;
    raw.RemovableMedia = FALSE;
    raw.IoAlign = 8192;
    if (load(image) != EFI_NOT_FOUND) return;
    raw.IoAlign = BLOCK;
    if (EFI_ERROR(bs->InstallMultipleProtocolInterfaces(&second,&dp,other,&bio,&source,NULL)) ||
        load(image) != EFI_NO_MAPPING ||
        EFI_ERROR(bs->UninstallMultipleProtocolInterfaces(second,&dp,other,&bio,&source,NULL)) ||
        EFI_ERROR(load(image))) { say(L"ESP discovery failed\r\n"); return; }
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
