// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU macOS 27.3 platform services bootstrap:
// - Orderly PSCI SYSTEM_OFF / SYSTEM_RESET handler
// - IODeviceTree:/options IODTNVRAM restore + RAM NVRAM controller
// - Upstream AppleKeyStoreState (aks=1 aks-sls=3 aks-data-identity=2)
// - Upstream SoftwareAES (IOAESAccelerator)
// - Virtual en0 (IOTimeSyncFamily / clocksyncd for WindowServer)
// - GopFramebuffer display handoff (tb520fu-gop=1)
// Adapted cleanly from UniXNU-tb710fu/package/Macos27Services.cpp.
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IONVRAM.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <IOKit/nvram/IONVRAMController.h>
#include <libkern/libkern.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" void tb520fu_aks_meta_init(void) __asm__("__GLOBAL__sub_I_NativeKeyStoreEvents.cpp");
extern "C" void tb520fu_aes_meta_init(void) __asm__("__GLOBAL__sub_I_NativeAES.cpp");
extern "C" IOService *native_keyevents_allocate(void);
extern "C" IOService *native_aes_allocate(void);
extern "C" void tb520fu_ethernet_probe(void);
extern "C" void tb710fu_a750_prepare_firmware(void);
extern "C" void native_tb520fu_gop_display_start(void);
#if defined(XNU_TB520FU_CDC) && XNU_TB520FU_CDC
extern "C" int tb710fu_cdc_owns_display(void);
#endif
extern "C" volatile uint32_t native_aes_kat_status;
extern "C" volatile uint32_t native_aes_registered;
extern "C" volatile uint32_t native_aes_interface_status;

class Tb520fuRamNVRAMController : public IONVRAMController
{
    OSDeclareDefaultStructors(Tb520fuRamNVRAMController);

    uint8_t *fBuf = nullptr;
    size_t fSize = 0;

public:
    bool initWithBuffer(const void *initialData, size_t initialLen, size_t bankSize)
    {
        if (!IONVRAMController::init() || bankSize == 0) {
            return false;
        }
        fBuf = static_cast<uint8_t *>(IOMallocData(bankSize));
        if (!fBuf) {
            return false;
        }
        memset(fBuf, 0, bankSize);
        if (initialData && initialLen) {
            const size_t n = initialLen < bankSize ? initialLen : bankSize;
            memcpy(fBuf, initialData, n);
        }
        fSize = bankSize;
        return true;
    }

    void free() override
    {
        if (fBuf) {
            IOFreeData(fBuf, fSize);
            fBuf = nullptr;
            fSize = 0;
        }
        IONVRAMController::free();
    }

    IOReturn select(uint32_t bank) override
    {
        return bank == 0 ? kIOReturnSuccess : kIOReturnBadArgument;
    }

    IOReturn eraseBank() override
    {
        if (!fBuf) return kIOReturnNotReady;
        memset(fBuf, 0, fSize);
        return kIOReturnSuccess;
    }

    void sync() override {}

    IOReturn read(IOByteCount offset, UInt8 *buffer, IOByteCount length) override
    {
        if (!fBuf || !buffer || offset > fSize || length > fSize - offset) {
            return kIOReturnBadArgument;
        }
        memcpy(buffer, fBuf + offset, length);
        return kIOReturnSuccess;
    }

    IOReturn write(IOByteCount offset, UInt8 *buffer, IOByteCount length) override
    {
        if (!fBuf || !buffer || offset > fSize || length > fSize - offset) {
            return kIOReturnBadArgument;
        }
        memcpy(fBuf + offset, buffer, length);
        return kIOReturnSuccess;
    }
};

OSDefineMetaClassAndStructors(Tb520fuRamNVRAMController, IONVRAMController);

namespace {
uint32_t gServicesStarted = 0;
const OSMetaClass *gAesParent = nullptr;

void installRamNvram(IOService *resources)
{
    IORegistryEntry *dtRoot = IORegistryEntry::fromPath("/", gIODTPlane);
    IORegistryEntry *dtOptions = IORegistryEntry::fromPath("/options", gIODTPlane);
    OSDictionary *nvramMatch = IOService::serviceMatching("IODTNVRAM");
    IOService *nvramSvc = nvramMatch ? IOService::waitForMatchingService(nvramMatch, 1000000000ULL) : nullptr;
    if (nvramMatch) nvramMatch->release();
    IODTNVRAM *nvram = OSDynamicCast(IODTNVRAM, nvramSvc);

    if (dtRoot && nvram) {
        if (dtOptions && dtOptions != nvram) {
            dtOptions->detachFromParent(dtRoot, gIODTPlane);
        }
        if (!nvram->inPlane(gIODTPlane)) {
            nvram->attachToParent(dtRoot, gIODTPlane);
            nvram->setName("options", gIODTPlane);
        }
    }

    if (nvram && resources) {
        size_t bankSize = 8192;
        const void *proxyBytes = nullptr;
        size_t proxyLen = 0;
        IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
        if (chosen) {
            if (OSData *sz = OSDynamicCast(OSData, chosen->getProperty("nvram-bank-size"))) {
                if (sz->getLength() == sizeof(uint32_t)) {
                    uint32_t v = 0;
                    memcpy(&v, sz->getBytesNoCopy(), sizeof(v));
                    if (v >= 4096 && v <= 1048576) bankSize = v;
                }
            }
            if (OSData *px = OSDynamicCast(OSData, chosen->getProperty("nvram-proxy-data"))) {
                proxyBytes = px->getBytesNoCopy();
                proxyLen = px->getLength();
            }
        }
        Tb520fuRamNVRAMController *ctrl = new Tb520fuRamNVRAMController;
        if (ctrl && ctrl->initWithBuffer(proxyBytes, proxyLen, bankSize)) {
            ctrl->setName("Tb520fuRamNVRAMController");
            if (ctrl->attach(resources) && ctrl->start(resources)) {
                ctrl->registerService();
            }
        }
        if (ctrl) ctrl->release();
        if (chosen) chosen->release();
    }

    if (nvramSvc) nvramSvc->release();
    if (dtOptions) dtOptions->release();
    if (dtRoot) dtRoot->release();
}

int boardHaltRestart(unsigned int type)
{
    if (type != kPEHaltCPU && type != kPERestartCPU) return -1;
    const bool shuttingDown = type == kPEHaltCPU;
    printf("TB520FU Platform: PSCI %s\n", shuttingDown ? "SYSTEM_OFF" : "SYSTEM_RESET");
    register uint64_t x0 __asm__("x0") = shuttingDown ? 0x84000008u : 0x84000009u;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
        : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
            "x15", "x16", "x17", "memory");
    return static_cast<int32_t>(x0);
}

void installBoardHaltRestart()
{
    DTEntry node = nullptr;
    const void *method = nullptr;
    unsigned size = 0;
    if (PE_halt_restart || SecureDTLookupEntry(nullptr, "/psci", &node) != kSuccess || !node ||
        SecureDTGetProperty(node, "method", &method, &size) != kSuccess ||
        !method || size != sizeof("smc") || memcmp(method, "smc", sizeof("smc")) != 0) {
        return;
    }
    PE_halt_restart = boardHaltRestart;
}
} // namespace

extern "C" const OSMetaClass *native_tb520fu_aes_parent(void)
{
    if (!gAesParent) {
        panic("TB520FU Services: IOAESAccelerator parent not resolved before NativeAES metaclass init");
    }
    return gAesParent;
}

extern "C" void native_tb520fu_services_start(void)
{
    if (__atomic_exchange_n(&gServicesStarted, 1u, __ATOMIC_ACQ_REL)) return;

    installBoardHaltRestart();

    OSReturn aesLoad = OSKextLoadKextWithIdentifier("com.apple.iokit.IOCryptoAcceleratorFamily");
    const OSSymbol *aesName = OSSymbol::withCString("IOAESAccelerator");
    const OSMetaClass *aesMeta = aesName ? OSMetaClass::getMetaClassWithName(aesName) : nullptr;
    if (aesName) aesName->release();
    uint32_t aesSize = aesMeta ? aesMeta->getClassSize() : 0u;
    bool aesParentOk = (aesMeta != nullptr && aesSize == 0x120u);
    if (aesParentOk) gAesParent = aesMeta;
    printf("TB520FU Services: IOAESAccelerator load=%x size=0x%x\n", aesLoad, aesSize);

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        printf("TB520FU Services: preModLoad failed\n");
        return;
    }
    tb520fu_aks_meta_init();
    if (aesParentOk) tb520fu_aes_meta_init();
    OSReturn status = OSMetaClass::postModLoad(handle);
    if (status != kOSReturnSuccess) {
        printf("TB520FU Services: postModLoad failed %x\n", status);
        return;
    }

    OSDictionary *matching = IOService::serviceMatching("IOResources");
    IOService *resources = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    if (matching) matching->release();
    if (!resources) {
        printf("TB520FU Services: IOResources unavailable\n");
        return;
    }

    installRamNvram(resources);

    if (IOService *aks = native_keyevents_allocate()) {
        const char *step = !aks->init() ? "init" : !aks->attach(resources) ? "attach" :
                           !aks->start(resources) ? "start" : nullptr;
        if (step == nullptr) {
            aks->setProperty("NativeSandboxGrantProcess",
                             "contextstored,ContextStoreAgen,linkd,securityd,trustd,airportd,"
                             "bluetoothd,wifip2pd,audiomxd,pboard,LockScreen,gamecontrollerd,"
                             "appstored,storeaccountd,storedownloadd,akd,accountsd,amsaccountsd,"
                             "amsengagementd,commerce,nsurlsessiond,App Store,cloudd,fairplayd,"
                             "installd,secd,loginwindow,WindowServer");
        }
        printf("TB520FU Services: AppleKeyStore %s\n", step ? step : "started");
    }

    if (aesParentOk) {
        if (IOService *aes = native_aes_allocate()) {
            const char *step = !aes->init() ? "init" : !aes->attach(resources) ? "attach" :
                               !aes->start(resources) ? "start" : nullptr;
            printf("TB520FU Services: SoftwareAES %s kat=%u reg=%u iface=%u\n",
                   step ? step : "started",
                   native_aes_kat_status, native_aes_registered, native_aes_interface_status);
        }
    }

    /* Extract GPU firmware from NGPUADD2 synchronously before kern_exec frees GpuAddon. */
    tb710fu_a750_prepare_firmware();

    tb520fu_ethernet_probe();
#if defined(XNU_TB520FU_CDC) && XNU_TB520FU_CDC
    if (tb710fu_cdc_owns_display()) {
        printf("TB520FU Services: A750/GopDisplay deferred to USB CDC-ACM worker\n");
    } else {
        native_tb520fu_gop_display_start();
    }
#else
    native_tb520fu_gop_display_start();
#endif

    resources->release();
}
