// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone application. No controller binding, recovery, queue or SMMU writes.
#include <PiDxe.h>
#include <Guid/DxeServices.h>
#include <Protocol/BlockIo.h>
#include <Protocol/LoadedImage.h>
#include "ufs_diag.h"

static EFI_SYSTEM_TABLE *sys;
static EFI_BOOT_SERVICES *bs;
static EFI_GUID bio = EFI_BLOCK_IO_PROTOCOL_GUID, dp = EFI_DEVICE_PATH_PROTOCOL_GUID;
static EFI_GUID loaded = EFI_LOADED_IMAGE_PROTOCOL_GUID, dxe = DXE_SERVICES_TABLE_GUID;
static UINT8 sector[BLOCK] __attribute__((aligned(BLOCK)));

#ifdef LAPIS_BOOT_REPORT
#include "diag_log.h"
static DiagReport report;
static void logText(const char *s) { append(&report,s); }
#else
static void logText(const char *s) {
    CHAR16 buf[96];
    unsigned i=0;
    while (*s && i<95) buf[i++] = (UINT8)*s++;
    buf[i] = 0;
    sys->ConOut->OutputString(sys->ConOut,buf);
}

#endif

static void field(const char *key, UINT64 value) {
    char text[18];
    unsigned i=17;
    text[i]=0;
    do {
        text[--i]="0123456789abcdef"[value&15];
        value>>=4;
    } while (value);
    logText(" ");
    logText(key);
    logText("=");
    logText(text+i);
}

static void line(const char *key, const char *value) {
    logText("\r\nLAPIS ");
    logText(key);
    logText(" ");
    logText(value);
}

static UINT32 sample(UINTN addr) {
    UINT32 v = *(volatile const UINT32 *)addr;
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
}
static UINT32 clockValues[64];
static UINT32 gcc(unsigned off) { return clockValues[off/4]; }
static UINT32 hc(unsigned off) { return sample(LAPIS_HCI+off); }
static UINT32 smmu(unsigned off) { return sample(SMMU_BASE+off); }

static int mapped(EFI_DXE_SERVICES *ds, UINT64 base, UINT64 length) {
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR m;
    return ds && ds->GetMemorySpaceDescriptor &&
        !EFI_ERROR(ds->GetMemorySpaceDescriptor(base,&m)) &&
        m.GcdMemoryType == EfiGcdMemoryTypeMemoryMappedIo &&
        !(m.Attributes & EFI_MEMORY_RP) && base >= m.BaseAddress &&
        m.Length >= length && base-m.BaseAddress <= m.Length-length;
}

// No physical access by default. The board loader must first confirm MMIO
// mappings, power domains and access permission, including SMMU CB reads.
static EFI_DXE_SERVICES *board(EFI_HANDLE image) {
    static const char options[] = "lapis-sm8650-diag-mmio-v1";
    EFI_LOADED_IMAGE_PROTOCOL *li;
    if (EFI_ERROR(bs->HandleProtocol(image,&loaded,(VOID **)&li)) ||
        !li->LoadOptions || li->LoadOptionsSize != sizeof(options) ||
        !same(li->LoadOptions,options,sizeof(options))) return NULL;
    for (UINTN i=0; i<sys->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *t = sys->ConfigurationTable+i;
        if (same((UINT8 *)&t->VendorGuid,&dxe,sizeof(dxe))) return t->VendorTable;
    }
    return NULL;
}

static void snapshot(EFI_DXE_SERVICES *ds, const char *phase) {
    line("MMIO",phase);
    if (mapped(ds,LAPIS_GCC,4096) && mapped(ds,LAPIS_HCI,0x3000)) {
        Hci h;
        static const unsigned offsets[] = {4,0x18,0x24,0xe4};
        for (unsigned i=0; i<4; i++)
            clockValues[offsets[i]/4] = sample(LAPIS_GCC+offsets[i]);
        const char *result = controller(gcc,hc,&h);
        line("GCC","raw");
        field("gdsc",gcc(4)); field("axi",gcc(0x18)); field("ahb",gcc(0x24)); field("aggr",gcc(0xe4));
        line("HCI",result);
        field("cap",h.cap); field("ver",h.version);
        field("hce",h.hce); field("hcs",h.hcs);
        line("IRQ","raw"); field("is",h.is); field("ie",h.ie);
        line("QUEUE","raw");
        field("db",h.db); field("tm",h.tm); field("run",h.run); field("tmrun",h.tmRun);
        field("mcq",h.mcq);
    } else line("HCI","SKIP_MAP");
    if (!mapped(ds,SMMU_BASE,0xd0000)) { line("SMMU","SKIP_MAP"); return; }
    Streams s;
    const char *result = ownership(smmu,&s);
    line("SMMU","raw");
    field("cr",s.cr); field("id0",s.id0); field("id1",s.id1); field("id2",s.id2);
    field("gfsr",s.gfsr);
    line("SID60",result);
    field("matches",s.matches); field("slot",s.slot); field("smr",s.smr);
    field("s2cr",s.route);
    line("CB","raw");
    field("valid",s.valid); field("ctl",s.bankCtl); field("peers",s.peers); field("topusers",s.topUsers);
    field("topctl",s.topCtl);
}

static void origin(EFI_BLOCK_IO_PROTOCOL *io) {
    EFI_HANDLE *list;
    UINTN n, files = 0, owners = 0;
    EFI_STATUS status = bs->LocateHandleBuffer(ByProtocol,&loaded,NULL,&n,&list);
    if (EFI_ERROR(status)) { line("UFSDXE","UNKNOWN"); return; }
    for (UINTN i=0; i<n; i++) {
        EFI_LOADED_IMAGE_PROTOCOL *li;
        if (EFI_ERROR(bs->HandleProtocol(list[i],&loaded,(VOID **)&li)) ||
            !stockFile((UINT8 *)li->FilePath,4096)) continue;
        files++;
        if (io && contains((UINTN)li->ImageBase,li->ImageSize,(UINTN)io->ReadBlocks)) owners++;
    }
    bs->FreePool(list);
    line("UFSDXE",owners == 1 && files == 1 ? "FV_CALLBACK_MATCH" : "UNCONFIRMED");
    field("files",files); field("owners",owners);
}

static int eligible(EFI_BLOCK_IO_MEDIA *m) {
    return m && m->MediaPresent && !m->RemovableMedia && !m->LogicalPartition &&
        m->BlockSize == BLOCK && m->LastBlock == LAST && m->IoAlign <= BLOCK &&
        !(m->IoAlign & (m->IoAlign-1));
}

EFI_STATUS EFIAPI entry(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    sys = st;
    bs = st->BootServices;
#ifndef LAPIS_BOOT_REPORT
    if (!st->ConOut || !st->ConOut->OutputString) return EFI_UNSUPPORTED;
#endif
    line("DIAG","v1 hex");
    EFI_DXE_SERVICES *ds = board(image);
    if (ds) snapshot(ds,"before");
    else line("MMIO","SKIP");
    EFI_HANDLE *list;
    UINTN n, matches = 0, unknown = 0;
    EFI_BLOCK_IO_PROTOCOL *io = NULL;
    EFI_STATUS s = bs->LocateHandleBuffer(ByProtocol,&bio,NULL,&n,&list);
    if (!EFI_ERROR(s)) {
        for (UINTN i=0; i<n; i++) {
            EFI_DEVICE_PATH_PROTOCOL *path;
            EFI_BLOCK_IO_PROTOCOL *b;
            if (EFI_ERROR(bs->HandleProtocol(list[i],&bio,(VOID **)&b)) || !b->Media) {
                unknown++;
                continue;
            }
            EFI_BLOCK_IO_MEDIA *m = b->Media;
            if (m->LogicalPartition || m->RemovableMedia) continue;
            if (EFI_ERROR(bs->HandleProtocol(list[i],&dp,(VOID **)&path)) ||
                !lun0((UINT8 *)path,4096)) {
                if (eligible(m)) unknown++;
                continue;
            }
            matches++;
            io = b;
            line("LU0",same((UINT8 *)path,qcom_lu0,4) ? "QCOM" : "UFS");
            field("block",m->BlockSize); field("last",m->LastBlock);
            field("align",m->IoAlign); field("present",m->MediaPresent); field("ro",m->ReadOnly);
        }
        bs->FreePool(list);
    } else if (s != EFI_NOT_FOUND) {
        line("BIO","ERROR"); field("status",s); logText("\r\n");
        return s;
    }
    line("BIO","scan");
    field("paths",matches); field("unknown",unknown);
    origin(matches == 1 ? io : NULL);
    if (matches != 1 || unknown || !io->ReadBlocks || !eligible(io->Media)) {
        line("READ","SKIP\r\n");
        return !matches ? EFI_NOT_FOUND : EFI_NO_MAPPING;
    }
    UINT32 id = io->Media->MediaId;
    s = io->ReadBlocks(io,id,1,BLOCK,sector);
    if (!EFI_ERROR(s) && (!eligible(io->Media) || io->Media->MediaId != id)) s = EFI_MEDIA_CHANGED;
    if (ds) snapshot(ds,"after");
    if (EFI_ERROR(s)) {
        line("READ","ERROR"); field("status",s);
    } else {
        line("READ","OK LBA1");
        if (!primary(sector)) s = EFI_VOLUME_CORRUPTED;
        line("GPT",EFI_ERROR(s) ? "INVALID" : "HEADER_OK");
    }
    logText("\r\n");
    return s;
}
