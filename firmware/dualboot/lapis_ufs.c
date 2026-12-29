// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional ESP driver. The two storage backends are mutually exclusive at build time.
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include "lapis_esp.h"

static EFI_GUID bio = EFI_BLOCK_IO_PROTOCOL_GUID, dp = EFI_DEVICE_PATH_PROTOCOL_GUID;
static EFI_GUID part = EFI_PARTITION_INFO_PROTOCOL_GUID;
static EFI_BLOCK_IO_PROTOCOL *disk;
static UINT32 id;
static LapisEsp slice;
#ifndef LAPIS_EXCLUSIVE_WARM
static UINT8 bounce[BLOCK] __attribute__((aligned(BLOCK)));
#endif
static EFI_PARTITION_INFO_PROTOCOL info;
static EFI_HANDLE handle;
static EFI_BLOCK_IO_MEDIA media = {
    .MediaPresent = TRUE, .LogicalPartition = TRUE, .ReadOnly = TRUE, .BlockSize = BLOCK
};

#pragma pack(push,1)
static struct {
    VENDOR_DEVICE_PATH vendor;
    HARDDRIVE_DEVICE_PATH hd;
    EFI_DEVICE_PATH_PROTOCOL end;
} path = {
    {{HARDWARE_DEVICE_PATH,HW_VENDOR_DP,{sizeof(VENDOR_DEVICE_PATH),0}},
     {0xf1a1e423,0x3b78,0x42d3,{0xb7,0x8b,0x44,0xe3,0xc9,0x1a,0x36,0xae}}},
    {.Header = {MEDIA_DEVICE_PATH,MEDIA_HARDDRIVE_DP,{sizeof(HARDDRIVE_DEVICE_PATH),0}},
     .PartitionNumber = SLOT+1, .MBRType = 2, .SignatureType = 2},
    {END_DEVICE_PATH_TYPE,END_ENTIRE_DEVICE_PATH_SUBTYPE,{4,0}}
};
#pragma pack(pop)

static void copy(void *dst, const void *src, UINTN n) {
    UINT8 *d = dst;
    const UINT8 *s = src;
    while (n--) *d++ = *s++;
}

#ifndef LAPIS_EXCLUSIVE_WARM
static int suitable(EFI_BLOCK_IO_MEDIA *m) {
    return m && m->MediaPresent && !m->LogicalPartition && !m->RemovableMedia &&
        m->BlockSize == BLOCK && m->LastBlock == LAST && m->IoAlign <= BLOCK &&
        !(m->IoAlign & (m->IoAlign-1));
}

#else
extern int warmRead(UINT32 lba, VOID *dst);
extern int warmReadBlocks(UINT32 lba, UINT16 blocks, VOID *dst);
extern EFI_STATUS warmStart(EFI_HANDLE image, EFI_BOOT_SERVICES *bs);
extern EFI_STATUS warmAbort(void);
#endif

static int sector(uint32_t lba, void *dest) {
#ifdef LAPIS_EXCLUSIVE_WARM
    return lba <= LAST && warmRead(lba,dest);
#else
    if (lba > LAST || !suitable(disk->Media) || id != disk->Media->MediaId ||
        EFI_ERROR(disk->ReadBlocks(disk,id,lba,BLOCK,bounce)) ||
        !suitable(disk->Media) || id != disk->Media->MediaId) return 0;
    copy(dest,bounce,BLOCK);
    return 1;
#endif
}

static EFI_STATUS EFIAPI noReset(EFI_BLOCK_IO_PROTOCOL *io, BOOLEAN extended) {
    (void)io; (void)extended;
    return EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI readSlice(EFI_BLOCK_IO_PROTOCOL *io, UINT32 mid, EFI_LBA lba,
                                    UINTN bytes, VOID *buf) {
    if (io->Media->MediaId != mid || (disk && disk->Media->MediaId != id)) return EFI_MEDIA_CHANGED;
    if (bytes % BLOCK) return EFI_BAD_BUFFER_SIZE;
    if (!bytes) return EFI_SUCCESS;
    if (!buf || !fits(&slice,lba,bytes/BLOCK)) return EFI_INVALID_PARAMETER;
#ifdef LAPIS_EXCLUSIVE_WARM
    UINTN rem = bytes / BLOCK;
    UINT32 cur = (UINT32)(slice.first + lba);
    UINT8 *out = (UINT8 *)buf;
    while (rem) {
        UINT16 n = rem > 16u ? 16u : (UINT16)rem;
        if (!warmReadBlocks(cur,n,out)) return EFI_DEVICE_ERROR;
        cur += n;
        out += (UINTN)n * BLOCK;
        rem -= n;
    }
#else
    for (UINTN off = 0; off < bytes; off += BLOCK)
        if (!sector(slice.first+lba+off/BLOCK,(UINT8 *)buf+off)) return EFI_DEVICE_ERROR;
#endif
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI deny(EFI_BLOCK_IO_PROTOCOL *io, UINT32 mid, EFI_LBA lba,
                               UINTN bytes, VOID *buf) {
    (void)io; (void)mid; (void)lba; (void)bytes; (void)buf;
    return EFI_WRITE_PROTECTED;
}

static EFI_STATUS EFIAPI flush(EFI_BLOCK_IO_PROTOCOL *io) {
    (void)io;
    return EFI_SUCCESS; // No cache or writes.
}

static EFI_BLOCK_IO_PROTOCOL ro = {EFI_BLOCK_IO_PROTOCOL_REVISION,&media,noReset,readSlice,deny,flush};

EFI_STATUS EFIAPI entry(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    (void)image;
    EFI_BOOT_SERVICES *bs = st->BootServices;
    EFI_HANDLE *list;
    UINTN n;
    if (handle) return EFI_ALREADY_STARTED;
    EFI_STATUS s = bs->LocateHandleBuffer(ByProtocol,&bio,NULL,&n,&list);
#ifdef LAPIS_EXCLUSIVE_WARM
    // Exclusive mode must run before any disk provider, even an unknown path.
    if (!EFI_ERROR(s)) { bs->FreePool(list); return EFI_ACCESS_DENIED; }
    if (s != EFI_NOT_FOUND) return s;
    s = warmStart(image,bs);
    if (EFI_ERROR(s)) return s;
#else
    EFI_DEVICE_PATH_PROTOCOL *p;
    if (EFI_ERROR(s)) return s;
    disk = NULL;
    for (UINTN i = 0; i < n; i++) {
        EFI_BLOCK_IO_PROTOCOL *b;
        if (EFI_ERROR(bs->HandleProtocol(list[i],&dp,(VOID **)&p)) ||
            EFI_ERROR(bs->HandleProtocol(list[i],&bio,(VOID **)&b))) continue;
        if (same((UINT8 *)p,&path.vendor.Header,4) &&
            same((UINT8 *)p,&path.vendor,sizeof(path.vendor))) {
            s = EFI_ALREADY_STARTED;
            break;
        }
        if (!suitable(b->Media) || !lun0((UINT8 *)p,4096)) continue;
        if (disk) {
            s = EFI_NO_MAPPING;
            break;
        }
        disk = b;
    }
    bs->FreePool(list);
    if (EFI_ERROR(s)) return s;
    if (!disk) return EFI_NOT_FOUND;
    id = disk->Media->MediaId;
#endif
    if (!discover(&slice,sector)) {
#ifdef LAPIS_EXCLUSIVE_WARM
        if (EFI_ERROR(warmAbort())) return EFI_DEVICE_ERROR;
#endif
        return EFI_VOLUME_CORRUPTED;
    }
    info.Revision = EFI_PARTITION_INFO_PROTOCOL_REVISION;
    info.Type = PARTITION_TYPE_GPT;
    info.System = 1;
    copy(&info.Info.Gpt,slice.entries+128*SLOT,128);
    path.hd.PartitionStart = slice.first;
    path.hd.PartitionSize = slice.count;
    copy(path.hd.Signature,&info.Info.Gpt.UniquePartitionGUID,16);
    media.LastBlock = slice.count-1;
    media.MediaId = id;
    s = bs->InstallMultipleProtocolInterfaces(&handle,&dp,&path,&part,&info,&bio,&ro,NULL);
    if (EFI_ERROR(s)) {
#ifdef LAPIS_EXCLUSIVE_WARM
        if (EFI_ERROR(warmAbort())) return EFI_DEVICE_ERROR;
#endif
        return s;
    }
    // Remain resident once callbacks are visible, including if FAT is not loaded yet.
    bs->ConnectController(handle,NULL,NULL,TRUE);
    return EFI_SUCCESS;
}
