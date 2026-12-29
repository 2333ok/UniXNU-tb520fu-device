// SPDX-License-Identifier: BSD-2-Clause-Patent
// QEMU-only protocol receiver, following UniXNUPkg/Test/XnuTest. Never executes XNU.
#include <Uefi.h>
#include <Protocol/UniXNULoader.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/PartitionInfo.h>
#include <Guid/Gpt.h>

static EFI_SYSTEM_TABLE *st;
static EFI_GUID loader = UNIXNU_LOADER_PROTOCOL_GUID;
static EFI_GUID fs = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID part = EFI_PARTITION_INFO_PROTOCOL_GUID;
static EFI_GUID esp = EFI_PART_TYPE_EFI_SYSTEM_PART_GUID;

static int equal(const void *a, const void *b, UINTN n) {
    const UINT8 *x = a, *y = b;
    while (n--) if (*x++ != *y++) return 0;
    return 1;
}

static int token(const CHAR16 *line, const CHAR16 *match) {
    while (*line) {
        UINTN j = 0;
        while (match[j] && line[j] == match[j]) j++;
        if (!match[j] && (!line[j] || line[j] == ' ')) return 1;
        while (*line && *line != ' ') line++;
        while (*line == ' ') line++;
    }
    return 0;
}

static int check(const UNIXNU_LOADER_BOOT_REQUEST *r) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *volume;
    EFI_PARTITION_INFO_PROTOCOL *info;
    EFI_FILE_PROTOCOL *root, *file;
    UINT32 magic = 0;
    UINTN size = sizeof(magic);
    if (!r || !r->KernelPath || !r->BootArgs || !r->Ramdisk || r->RamdiskSize < 32 ||
        !equal(r->Ramdisk, "DBRDISK1", 8) || !token(r->BootArgs, L"tb520fu-root-partition=macos") ||
        !token(r->BootArgs, L"tb520fu-data-partition=macos_data") || !token(r->BootArgs, L"data-persist=2"))
        return 0;
    if (EFI_ERROR(st->BootServices->HandleProtocol(r->Volume, &part, (VOID **)&info)) ||
        info->Type != PARTITION_TYPE_GPT || !equal(&info->Info.Gpt.PartitionTypeGUID, &esp, sizeof(esp)) ||
        !equal(info->Info.Gpt.PartitionName, L"macos_esp", sizeof(L"macos_esp")))
        return 0;
    if (EFI_ERROR(st->BootServices->HandleProtocol(r->Volume, &fs, (VOID **)&volume)) ||
        EFI_ERROR(volume->OpenVolume(volume, &root))) return 0;
    EFI_STATUS status = root->Open(root, &file, (CHAR16 *)r->KernelPath, EFI_FILE_MODE_READ, 0);
    root->Close(root);
    if (EFI_ERROR(status)) return 0;
    status = file->Read(file, &size, &magic);
    file->Close(file);
    return !EFI_ERROR(status) && size == 4 && magic == 0xfeedfacf;
}

static EFI_STATUS EFIAPI receive(UNIXNU_LOADER_PROTOCOL *self, const UNIXNU_LOADER_BOOT_REQUEST *r) {
    (void)self;
    st->ConOut->OutputString(st->ConOut, check(r) ? L"LAPIS HANDOFF PASS\r\n" : L"LAPIS HANDOFF FAIL\r\n");
    return EFI_ABORTED;
}

EFI_STATUS EFIAPI entry(EFI_HANDLE image, EFI_SYSTEM_TABLE *system) {
    static UNIXNU_LOADER_PROTOCOL protocol = {UNIXNU_LOADER_REVISION, receive};
    st = system;
    return st->BootServices->InstallProtocolInterface(&image, &loader, EFI_NATIVE_INTERFACE, &protocol);
}
