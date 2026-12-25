// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU/UniXNU-sheng@1108068537d5396edb2c63b2f8c6f5b97b0a4bbc
// and UniXNU-tb710fu package/SourceStorage.cpp.
// Starts authenticated SM8650 UFS root storage and optional packed Data seed
// RAM disk after IOStorageFamily and APFS have loaded.
#include <IOKit/IOService.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" void source_storage_base_init(void) __asm__("__GLOBAL__sub_I_IOBlockStorageDevice.cpp");
extern "C" void source_storage_ufs_init(void) __asm__("__GLOBAL__sub_I_NativeUfs.cpp");
extern "C" void source_storage_ram_init(void) __asm__("__GLOBAL__sub_I_NativeRamBlock.cpp");
extern "C" IOService *native_ufs_source_create(void);
extern "C" bool native_source_root_policies_load(void);
extern "C" volatile uint32_t native_ufs_root_step;
extern "C" const char *volatile native_ufs_root_failure;

// Weak no-op boot observer matching upstream ShengUfs NATIVE_UFS_SOURCE_API contract
// so arm64e static kernel linking never sees an unresolved ptrauth import.
extern "C" __attribute__((weak)) void boot_progress_poll(void) {}

namespace {
const OSMetaClass *storageParent;
IOService *storageDriver;
uint32_t attempted;
}

extern "C" const OSMetaClass *native_source_storage_parent(void)
{
    if (!storageParent) panic("TB520FU SourceStorage: base registered before original family");
    return storageParent;
}

extern "C" void native_source_storage_start(void)
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("native-source-storage", &enabled, sizeof(enabled)) || enabled != 1) return;
    if (__atomic_exchange_n(&attempted, 1, __ATOMIC_ACQ_REL)) return;

    OSReturn status = OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily");
    if (status != kOSReturnSuccess)
        panic("TB520FU SourceStorage: IOStorageFamily load failed %x", status);

    const OSSymbol *name = OSSymbol::withCString("IOBlockStorageDevice");
    storageParent = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    if (name) name->release();
    if (!storageParent || storageParent->getClassSize() != sizeof(IOBlockStorageDevice))
        panic("TB520FU SourceStorage: base size %u differs from source %lu",
              storageParent ? storageParent->getClassSize() : 0, sizeof(IOBlockStorageDevice));

    if (!native_source_root_policies_load())
        panic("TB520FU SourceStorage: root policy handoff authentication failed");

    status = OSKextLoadKextWithIdentifier("com.apple.filesystems.apfs");
    if (status != kOSReturnSuccess)
        panic("TB520FU SourceStorage: APFS load failed %x", status);

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) panic("TB520FU SourceStorage: cannot begin class registration");
    source_storage_base_init();
    source_storage_ufs_init();
    source_storage_ram_init();
    status = OSMetaClass::postModLoad(handle);
    if (status != kOSReturnSuccess)
        panic("TB520FU SourceStorage: class registration failed %x", status);

    OSDictionary *matching = IOService::serviceMatching("IOPlatformExpertDevice");
    IOService *provider = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    if (matching) matching->release();
    if (!provider) panic("TB520FU SourceStorage: platform root unavailable");

    storageDriver = native_ufs_source_create();
    if (!storageDriver) panic("TB520FU SourceStorage: cannot allocate UFS service");

    const char *step = !storageDriver->init() ? "init" :
                       !storageDriver->attach(provider) ? "attach" :
                       !storageDriver->start(provider) ? "start" : nullptr;
    if (step)
        panic("TB520FU SourceStorage: UFS %s failed (root step %u: %s)", step, native_ufs_root_step,
              native_ufs_root_failure ? native_ufs_root_failure : "no reason recorded");

    IORegistryEntry *dtMap = IORegistryEntry::fromPath("/chosen/memory-map", gIODTPlane);
    const bool hasSeed = dtMap && (dtMap->getProperty("PackedRAMDisk") || dtMap->getProperty("RAMDisk"));
    OSSafeReleaseNULL(dtMap);
    if (hasSeed) {
        IOService *disk = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("NativeRamBlock"));
        if (!disk) panic("TB520FU SourceStorage: cannot allocate NativeRamBlock");
        const char *rstep = !disk->init() ? "init" :
                            !disk->attach(provider) ? "attach" :
                            !disk->start(provider) ? "start" : nullptr;
        if (rstep) panic("TB520FU SourceStorage: NativeRamBlock %s failed", rstep);
    }

    provider->release();
    printf("TB520FU SourceStorage: started (seed=%u)\n", hasSeed ? 1U : 0U);
}
