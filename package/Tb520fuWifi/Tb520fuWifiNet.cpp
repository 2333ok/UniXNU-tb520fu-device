// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-tb710fu@4c507c1 Tb710fuWifiNet.cpp.
// Native macOS Wi-Fi interface (IO80211Controller override + IOEthernetInterface adoption +
// Apple80211 UserClient/IOCTL bridge) for TB520FU WCN7850, zero IONetworkingFamily link symbols.
// Architecture provenance: UniXNU-sheng ShengEthernet.cpp + WifiNet.cpp (BSD-2-Clause-Patent);
// arm64e PAC/vtable adoption against 26C5035r net-ether-26C5035r.json via Tb520fuWifiSlots.h.

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/libkern.h>
#include <mach/kmod.h>
#include <net/if_types.h>
#include <net/kpi_interface.h>
#include <pexpert/pexpert.h>
#include <ptrauth.h>
#include <stdint.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/kpi_mbuf.h>

#include "Tb520fuWifiSlots.h"
extern "C" void tb520fu_wifi_mac(uint8_t *);
extern "C" void tb520fu_wifi_output(mbuf_t);
extern "C" bool lapis_menu_init();
extern "C" int lapis_ioctl(unsigned long,void *);
extern "C" int lapis_user_request(unsigned long,void *,void *,uint32_t);

extern kmod_info_t g_kernel_kmod_info;

extern "C" void tb520fu_wifi_net_static_init(void) __asm__("__GLOBAL__sub_I_Tb520fuWifiNet.cpp");
extern "C" errno_t ifnet_set_link_quality(ifnet_t interface, int quality);

#define TB_SIOCSA80211 0x802869c8UL
#define TB_SIOCGA80211 0xc02869c9UL


static int (*volatile gWifiRequest)(unsigned long, void *);
static int (*volatile gWifiKernelRequest)(unsigned long, void *, void *, uint32_t);

/* Apple80211 IOUserClient (methods 0/1/5/7, matching UniXNU-sheng ShengEthernet.cpp:87-170). */
class Tb520fuWifiUserClient : public IOUserClient {
    OSDeclareDefaultStructors(Tb520fuWifiUserClient)
    enum { kInputSize = 0x3c30, kRequestAt = 0x3c08, kDataAt = 8, kDataMax = 0x3c00 };
    bool administrator = false;
public:
    bool initWithTask(task_t owningTask, void *securityID, UInt32 type) override {
        if (!IOUserClient::initWithTask(owningTask, securityID, type)) return false;
        administrator = clientHasPrivilege(securityID, kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
        return true;
    }
    IOReturn clientClose() override { terminate(); return kIOReturnSuccess; }
    static IOReturn answerByte(IOExternalMethodArguments *args, uint8_t value) {
        if (!args->structureOutput || args->structureOutputSize < 1) return kIOReturnBadArgument;
        *static_cast<uint8_t *>(args->structureOutput) = value;
        args->structureOutputSize = 1;
        return kIOReturnSuccess;
    }
    IOReturn request(IOExternalMethodArguments *args) {
        int (*handler)(unsigned long, void *, void *, uint32_t) = gWifiKernelRequest;
        if (!handler) return ENXIO;
        uint8_t *input = static_cast<uint8_t *>(IOMallocData(kInputSize));
        if (!input) return kIOReturnNoMemory;
        IOReturn result = kIOReturnBadArgument;
        bool have = false;
        if (IOMemoryDescriptor *in = args->structureInputDescriptor) {
            if (in->getLength() == kInputSize && in->prepare() == kIOReturnSuccess) {
                have = in->readBytes(0, input, kInputSize) == kInputSize;
                in->complete();
            }
        } else if (args->structureInput && args->structureInputSize == kInputSize) {
            memcpy(input, args->structureInput, kInputSize);
            have = true;
        }
        if (have) {
            uint32_t code, sent, length;
            memcpy(&code, input, 4);
            memcpy(&sent, input + 4, 4);
            memcpy(&length, input + kRequestAt + 24, 4);
            const bool set = code == TB_SIOCSA80211;
            const uint32_t room = args->structureOutputDescriptor
                                      ? args->structureOutputDescriptorSize
                                      : args->structureOutputSize;
            if (!length) {
                if (set) length = sent;
                else if (room > 4) length = room < kDataMax ? room : static_cast<uint32_t>(kDataMax);
                memcpy(input + kRequestAt + 24, &length, 4);
            }
            if ((set || code == TB_SIOCGA80211) && length <= kDataMax && sent <= kDataMax) {
                if (set && !administrator) {
                    result = kIOReturnNotPrivileged;
                } else {
                    if (sent < length) memset(input + kDataAt + sent, 0, length - sent);
                    result = static_cast<IOReturn>(handler(code, input + kRequestAt, input + kDataAt, length));
                    if (!result && !set) {
                        uint32_t value;
                        memcpy(&value, input + kRequestAt + 20, 4);
                        memcpy(&length, input + kRequestAt + 24, 4);
                        if (length > kDataMax) length = kDataMax;
                        const void *from = length ? static_cast<const void *>(input + kDataAt) : &value;
                        const uint32_t bytes = length ? length : 4;
                        if (IOMemoryDescriptor *out = args->structureOutputDescriptor) {
                            const uint32_t n = bytes < args->structureOutputDescriptorSize
                                                   ? bytes
                                                   : args->structureOutputDescriptorSize;
                            if (out->prepare() != kIOReturnSuccess) {
                                result = kIOReturnVMError;
                            } else {
                                if (out->writeBytes(0, from, n) != n) result = kIOReturnVMError;
                                else args->structureOutputDescriptorSize = n;
                                out->complete();
                            }
                        } else if (args->structureOutput) {
                            const uint32_t n = bytes < args->structureOutputSize
                                                   ? bytes
                                                   : args->structureOutputSize;
                            memcpy(args->structureOutput, from, n);
                            args->structureOutputSize = n;
                        }
                    }
                }
            }
        }
        for (unsigned i=0; i<kInputSize; ++i) static_cast<volatile uint8_t *>(input)[i]=0;
        IOFreeData(input, kInputSize);
        return result;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        switch (selector) {
        case 0: return request(args);
        case 1: return answerByte(args, 1);
        case 5: case 7: return answerByte(args, 0);
        default: return kIOReturnUnsupported;
        }
    }
};

OSDefineMetaClassAndStructors(Tb520fuWifiUserClient, IOUserClient)

namespace {

constexpr uint16_t kMetaClassBaseDiversity = 0xcda1;

/* IOEthernetController slots (26C5035r net-ether-26C5035r.json). */
constexpr unsigned kSlotGetMetaClass      = 7;
constexpr unsigned kSlotStart             = 190;
constexpr unsigned kSlotStop              = 191;
constexpr unsigned kSlotOutputPacket      = 273;
constexpr unsigned kSlotGetFeatures       = 274;
constexpr unsigned kSlotFreePacket        = 303;
constexpr unsigned kSlotSetLinkStatus     = 310;
constexpr unsigned kSlotEnable            = 316;
constexpr unsigned kSlotDisable           = 317;
constexpr unsigned kSlotAttachInterface   = 318;
constexpr unsigned kSlotDetachInterface   = 319;
constexpr unsigned kSlotCreateInterface   = 320;
constexpr unsigned kSlotGetHwAddress      = 362;
constexpr unsigned kSlotSetMulticastMode  = 364;
constexpr unsigned kSlotSetMulticastList  = 365;
constexpr unsigned kSlotSetPromiscMode    = 366;

/* IOEthernetInterface slots (26C5035r net-ether-26C5035r.json). */
constexpr unsigned kIfaceSlotGetMetaClass  = 7;
constexpr unsigned kIfaceSlotNewUserClient = 245;
constexpr unsigned kIfaceSlotInit          = 273;
constexpr unsigned kIfaceSlotGetNamePrefix = 282;
constexpr unsigned kIfaceSlotGetUnitNumber = 289;
constexpr unsigned kIfaceSlotPerformCmd    = 306;
constexpr unsigned kIfaceSlotGetIfnet      = 307;
constexpr unsigned kIfaceSlotAttachDLL     = 314;

constexpr uint32_t kIONetworkFeatureNoBSDWait = 0x00000001u;
constexpr uint32_t kIONetworkLinkValid        = 0x00000001u;
constexpr uint32_t kIONetworkLinkActive       = 0x00000002u;
constexpr uint32_t kIOReturnOutputSuccess     = 0x00000000u;
constexpr uint32_t kIOMediumIEEE80211Auto     = 0x00000080u; /* IFM_IEEE80211 | IFM_AUTO */

struct Tb520fuWifiNetObj {
    uint8_t familyStorage[TB520FU_WIFI_INSTANCE_SIZE];
    IOService *iface;
    const void *medium;
    uint8_t mac[6];
    uint8_t enabled;
    uint8_t pad;
};
static_assert(offsetof(Tb520fuWifiNetObj, iface) == TB520FU_WIFI_INSTANCE_SIZE,
              "Family storage must match 26C5035r IOEthernetController instance size");

struct Tb520fuWifiIfaceObj {
    uint8_t familyStorage[TB520FU_WIFI_IFACE_INSTANCE_SIZE];
};
static_assert(sizeof(Tb520fuWifiIfaceObj) == TB520FU_WIFI_IFACE_INSTANCE_SIZE,
              "Interface storage must match 26C5035r IOEthernetInterface instance size");

class AdoptedMetaClass final : public OSMetaClass {
public:
    static void *operator new(size_t, void *p) noexcept { return p; }
    AdoptedMetaClass(const char *name, const OSMetaClass *superClass, unsigned int size)
        : OSMetaClass(name, superClass, size) {}
    OSObject *alloc() const override { return nullptr; }
};

alignas(AdoptedMetaClass) unsigned char gWifiNetMetaStorage[sizeof(AdoptedMetaClass)];
alignas(AdoptedMetaClass) unsigned char gWifiIfaceMetaStorage[sizeof(AdoptedMetaClass)];
const OSMetaClass *gWifiNetMeta;
const OSMetaClass *gWifiIfaceMeta;
uintptr_t gFamilySlide;
const volatile uint64_t *gLiveFamilyVtable;
const volatile uint64_t *gLiveIfaceVtable;
uint64_t gAdoptedVtable[TB520FU_WIFI_SLOT_COUNT];
uint64_t gAdoptedIfaceVtable[TB520FU_WIFI_IFACE_SLOT_COUNT];
Tb520fuWifiNetObj *volatile gActiveController;


volatile bool gWifiLinkUp;


template <typename Fn>
Fn familySlot(unsigned slot)
{
    const volatile uint64_t *entryPtr = &gLiveFamilyVtable[slot];
    uintptr_t signedEntry = (uintptr_t)entryPtr[0];
    uint16_t div = tb520fu_wifi_slot_diversity[slot];
    void *resigned = ptrauth_auth_and_resign(
        (void *)signedEntry,
        ptrauth_key_function_pointer,
        ptrauth_blend_discriminator((void *)(uintptr_t)entryPtr, div),
        ptrauth_key_function_pointer,
        0);
    return reinterpret_cast<Fn>(resigned);
}

template <typename Fn>
Fn ifaceSlot(unsigned slot)
{
    const volatile uint64_t *entryPtr = &gLiveIfaceVtable[slot];
    uintptr_t signedEntry = (uintptr_t)entryPtr[0];
    uint16_t div = tb520fu_wifi_iface_slot_diversity[slot];
    void *resigned = ptrauth_auth_and_resign(
        (void *)signedEntry,
        ptrauth_key_function_pointer,
        ptrauth_blend_discriminator((void *)(uintptr_t)entryPtr, div),
        ptrauth_key_function_pointer,
        0);
    return reinterpret_cast<Fn>(resigned);
}

template <typename Fn>
Fn familyFunc(uintptr_t unslidVa)
{
    return reinterpret_cast<Fn>(
        ptrauth_sign_unauthenticated((void *)(unslidVa + gFamilySlide), ptrauth_key_function_pointer, 0));
}

void installOverride(unsigned slot, void *fn)
{
    uint16_t div = tb520fu_wifi_slot_diversity[slot];
    void *raw = ptrauth_strip(fn, ptrauth_key_function_pointer);
    void *signedPtr = ptrauth_sign_unauthenticated(
        raw,
        ptrauth_key_function_pointer,
        ptrauth_blend_discriminator((void *)&gAdoptedVtable[slot], div));
    gAdoptedVtable[slot] = (uint64_t)(uintptr_t)signedPtr;
}

void installIfaceOverride(unsigned slot, void *fn)
{
    uint16_t div = tb520fu_wifi_iface_slot_diversity[slot];
    void *raw = ptrauth_strip(fn, ptrauth_key_function_pointer);
    void *signedPtr = ptrauth_sign_unauthenticated(
        raw,
        ptrauth_key_function_pointer,
        ptrauth_blend_discriminator((void *)&gAdoptedIfaceVtable[slot], div));
    gAdoptedIfaceVtable[slot] = (uint64_t)(uintptr_t)signedPtr;
}

/* ---- IOEthernetInterface (Wi-Fi) overrides ---- */

const OSMetaClass *iface_getMetaClass(const void *)
{
    return gWifiIfaceMeta;
}

SInt32 iface_performCommand(void *self, void *controller, unsigned long cmd, void *arg0, void *arg1)
{
    if (cmd == TB_SIOCSA80211 || cmd == TB_SIOCGA80211) {
        // Direct ioctl writes must not bypass the user client's SET policy.
        if (cmd == TB_SIOCSA80211 &&
            IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess)
            return EPERM;
        int (*request)(unsigned long, void *) = gWifiRequest;
        return request && arg1 ? request(cmd, arg1) : ENXIO;
    }
    typedef SInt32 (*PerformFn)(void *, void *, unsigned long, void *, void *);
    return ifaceSlot<PerformFn>(kIfaceSlotPerformCmd)(self, controller, cmd, arg0, arg1);
}

IOReturn iface_newUserClient(void *self, task_t owningTask, void *securityID, UInt32 type, IOUserClient **handler)
{
    if (type != 0) {
        typedef IOReturn (*NewUcFn)(void *, task_t, void *, UInt32, IOUserClient **);
        return ifaceSlot<NewUcFn>(kIfaceSlotNewUserClient)(self, owningTask, securityID, type, handler);
    }
    if (!gWifiKernelRequest) return kIOReturnNotReady;
    IOService *svc = reinterpret_cast<IOService *>(self);
    Tb520fuWifiUserClient *client = OSTypeAlloc(Tb520fuWifiUserClient);
    if (!client || !client->initWithTask(owningTask, securityID, type)) {
        OSSafeReleaseNULL(client);
        return kIOReturnNoMemory;
    }
    if (!client->attach(svc)) {
        client->release();
        return kIOReturnError;
    }
    if (!client->start(svc)) {
        client->detach(svc);
        client->release();
        return kIOReturnError;
    }
    *handler = client;
    return kIOReturnSuccess;
}

IOReturn iface_attachToDataLinkLayer(void *self, IOOptionBits options, void *parameter)
{
    typedef bool (*SetSubTypeFn)(void *, uint32_t);
    familyFunc<SetSubTypeFn>(TB520FU_WIFI_SET_SUBTYPE_VA)(self, IFNET_SUBFAMILY_WIFI);
    typedef IOReturn (*AttachDllFn)(void *, IOOptionBits, void *);
    const IOReturn result = ifaceSlot<AttachDllFn>(kIfaceSlotAttachDLL)(self, options, parameter);
    if (result == kIOReturnSuccess) {
        typedef const char *(*PrefixFn)(const void *);
        typedef uint16_t (*UnitFn)(const void *);
        const char *prefix = ifaceSlot<PrefixFn>(kIfaceSlotGetNamePrefix)(self);
        const uint16_t unit = ifaceSlot<UnitFn>(kIfaceSlotGetUnitNumber)(self);
        if (unit==0) reinterpret_cast<IOService *>(self)->setProperty("IOPrimaryInterface",true);
        char name[16];
        snprintf(name, sizeof(name), "%s%u", prefix ? prefix : "en", (unsigned)unit);
        reinterpret_cast<IOService *>(self)->setProperty("IOInterfaceName", name);
        printf("TB520FU WifiNet: attachToDataLinkLayer %s (IFNET_SUBFAMILY_WIFI)\n", name);
    }
    return result;
}

void *wifi_createInterface(void *self)
{
    Tb520fuWifiIfaceObj *iface = (Tb520fuWifiIfaceObj *)OSObject::operator new(sizeof(Tb520fuWifiIfaceObj));
    if (!iface) return nullptr;
    memset(iface, 0, sizeof(Tb520fuWifiIfaceObj));
    typedef void (*IfaceC2Fn)(void *, const OSMetaClass *);
    familyFunc<IfaceC2Fn>(TB520FU_WIFI_IFACE_C2_VA)(iface, gWifiIfaceMeta);
    void *signedVptr = ptrauth_sign_unauthenticated(
        (void *)gAdoptedIfaceVtable, ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator((void *)iface, kMetaClassBaseDiversity));
    memcpy(iface, &signedVptr, sizeof(signedVptr));
    typedef bool (*IfaceInitFn)(void *, void *);
    if (!ifaceSlot<IfaceInitFn>(kIfaceSlotInit)(iface, self)) {
        reinterpret_cast<OSObject *>(iface)->release();
        return nullptr;
    }
    return iface;
}

/* ---- IOEthernetController overrides ---- */

const OSMetaClass *wifi_getMetaClass(const void *) { return gWifiNetMeta; }
uint32_t wifi_getFeatures(const void *) { return kIONetworkFeatureNoBSDWait; }

IOReturn wifi_getHardwareAddress(void *self, void *out)
{
    if (!self || !out) return kIOReturnBadArgument;
    Tb520fuWifiNetObj *obj = reinterpret_cast<Tb520fuWifiNetObj *>(self);
    memcpy(out, obj->mac, sizeof(obj->mac));
    return kIOReturnSuccess;
}

void applyLink(Tb520fuWifiNetObj *obj, bool up)
{
    if (!obj || !gLiveFamilyVtable) return;
    typedef bool (*SetLinkFn)(void *, uint32_t, const void *, uint64_t, void *);
    SetLinkFn setLink = familySlot<SetLinkFn>(kSlotSetLinkStatus);
    if (up) {
        setLink(obj, kIONetworkLinkValid | kIONetworkLinkActive, obj->medium, 1000000000ULL, nullptr);
    } else {
        setLink(obj, kIONetworkLinkValid, nullptr, 0ULL, nullptr);
    }
    if (obj->iface && gLiveIfaceVtable) {
        typedef ifnet_t (*GetIfnetFn)(const void *);
        ifnet_t ifp = ifaceSlot<GetIfnetFn>(kIfaceSlotGetIfnet)(obj->iface);
        if (ifp) (void)ifnet_set_link_quality(ifp, up ? 100 : -2);
    }
}

IOReturn wifi_enable(void *self, void *)
{
    Tb520fuWifiNetObj *obj = reinterpret_cast<Tb520fuWifiNetObj *>(self);
    obj->enabled = 1;
    applyLink(obj, gWifiLinkUp);
    return kIOReturnSuccess;
}

IOReturn wifi_disable(void *self, void *)
{
    Tb520fuWifiNetObj *obj = reinterpret_cast<Tb520fuWifiNetObj *>(self);
    obj->enabled = 0;
    applyLink(obj, false);
    return kIOReturnSuccess;
}

uint32_t wifi_outputPacket(void *self, void *mbuf, void *)
{
    if (mbuf) {
        tb520fu_wifi_output(reinterpret_cast<mbuf_t>(mbuf));
        typedef void (*FreePktFn)(void *, void *, uint32_t);
        familySlot<FreePktFn>(kSlotFreePacket)(self, mbuf, 0);

    }
    return kIOReturnOutputSuccess;
}

IOReturn wifi_setMulticastMode(void *, bool) { return kIOReturnSuccess; }
IOReturn wifi_setMulticastList(void *, void *, uint32_t) { return kIOReturnSuccess; }
IOReturn wifi_setPromiscuousMode(void *, bool) { return kIOReturnSuccess; }

bool wifi_start(void *self, IOService *provider)
{
    Tb520fuWifiNetObj *obj = reinterpret_cast<Tb520fuWifiNetObj *>(self);
    IOService *svc = reinterpret_cast<IOService *>(self);
    tb520fu_wifi_mac(obj->mac);
    typedef bool (*BaseStartFn)(void *, IOService *);
    if (!familySlot<BaseStartFn>(kSlotStart)(self, provider)) {
        printf("TB520FU WifiNet: base IONetworkController::start failed\n");
        return false;
    }

    /* Publish IEEE 802.11 medium and select it so SIOCGIFMEDIA reports ifm_current=IFM_IEEE80211
     * even before link-up; wifip2pd checks (ifm_current & IFM_NMASK) == IFM_IEEE80211 on attach
     * and otherwise ignores en0, stalling airportd's WiFiP2PAWDLStateMonitor XPC for 60 s. */
    OSDictionary *media = OSDictionary::withCapacity(1);
    typedef OSObject *(*MedCreateFn)(uint32_t, uint64_t, uint32_t, uint32_t, const char *);
    typedef bool (*MedAddFn)(OSDictionary *, const OSObject *);
    typedef bool (*PubMedFn)(void *, const OSDictionary *);
    typedef bool (*SetMedFn)(void *, const OSObject *);
    OSObject *auto1g = familyFunc<MedCreateFn>(TB520FU_WIFI_MED_CREATE_VA)(
        kIOMediumIEEE80211Auto, 1000000000ULL, 0, 0, nullptr);
    if (media && auto1g && familyFunc<MedAddFn>(TB520FU_WIFI_MED_ADD_VA)(media, auto1g) &&
        familyFunc<PubMedFn>(TB520FU_WIFI_PUB_MED_VA)(self, media)) {
        (void)familyFunc<SetMedFn>(TB520FU_WIFI_SET_SEL_MED_VA)(self, auto1g);
        (void)familyFunc<SetMedFn>(TB520FU_WIFI_SET_CUR_MED_VA)(self, auto1g);
        auto1g->retain();
        obj->medium = auto1g;
    }
    OSSafeReleaseNULL(auto1g);
    OSSafeReleaseNULL(media);

    svc->setProperty("IOBuiltin", true);
    svc->setProperty("IOClassNameOverride", "IO80211Controller");

    typedef bool (*AttachIfFn)(void *, IOService **, bool);
    IOService *iface = nullptr;
    if (!familySlot<AttachIfFn>(kSlotAttachInterface)(self, &iface, false) || !iface) {
        printf("TB520FU WifiNet: attachInterface failed\n");
        return false;
    }
    obj->iface = iface;
    /* IONetworkInterface::isPrimaryInterface() answers from these two flags, and
     * airportd ignores an interface that does not claim to be the primary one:
     * it scans through it but never asks the driver to associate. The controller
     * already carries IOBuiltin; the interface needs its own copy. */
    iface->setProperty("IOBuiltin", true);
    iface->setProperty("IOPrimaryInterface", true);
    iface->setProperty("IO80211InterfaceRole", "Infrastructure");
    iface->setProperty("NativeSandboxGrantProcess", "airportd,wifip2pd");
    iface->registerService();
    printf("TB520FU WifiNet: IO80211Controller + WiFi interface registered (%p)\n", (void *)iface);
    return true;
}

void wifi_stop(void *self, IOService *provider)
{
    Tb520fuWifiNetObj *obj = reinterpret_cast<Tb520fuWifiNetObj *>(self);
    if (obj->iface) {
        typedef void (*DetachIfFn)(void *, IOService *, bool);
        familySlot<DetachIfFn>(kSlotDetachInterface)(self, obj->iface, true);
        obj->iface->release();
        obj->iface = nullptr;
    }
    typedef void (*BaseStopFn)(void *, IOService *);
    familySlot<BaseStopFn>(kSlotStop)(self, provider);
}

const OSMetaClass *findMetaClass(const char *name)
{
    const OSSymbol *sym = OSSymbol::withCString(name);
    if (!sym) return nullptr;
    const OSMetaClass *meta = OSMetaClass::getMetaClassWithName(sym);
    sym->release();
    return meta;
}

void wifiNetWorker(void *, wait_result_t)
{
    const OSMetaClass *ioEthMeta = findMetaClass("IOEthernetController");
    if (!ioEthMeta) {
        OSReturn loaded = OSKextLoadKextWithIdentifier("com.apple.iokit.IONetworkingFamily");
        printf("TB520FU WifiNet: IONetworkingFamily load=%x\n", loaded);
        ioEthMeta = findMetaClass("IOEthernetController");
    }
    const OSMetaClass *ioIfaceMeta = findMetaClass("IOEthernetInterface");
    if (!ioEthMeta || !ioIfaceMeta) {
        printf("TB520FU WifiNet: IOEthernetController/Interface metaclass missing\n");
        thread_terminate(current_thread());
        return;
    }
    if (ioEthMeta->getClassSize() != TB520FU_WIFI_INSTANCE_SIZE ||
        ioIfaceMeta->getClassSize() != TB520FU_WIFI_IFACE_INSTANCE_SIZE) {
        printf("TB520FU WifiNet: size mismatch ctrl=0x%x iface=0x%x\n",
               ioEthMeta->getClassSize(), ioIfaceMeta->getClassSize());
        thread_terminate(current_thread());
        return;
    }
    const uintptr_t slide = (uintptr_t)ioEthMeta - TB520FU_WIFI_METACLASS_VA;
    if ((slide & 0x3fffull) != 0 ||
        (uintptr_t)ioIfaceMeta - TB520FU_WIFI_IFACE_METACLASS_VA != slide) {
        printf("TB520FU WifiNet: slide mismatch %llx\n", (unsigned long long)slide);
        thread_terminate(current_thread());
        return;
    }
    gFamilySlide = slide;

    const volatile uint64_t *liveVtable = (const volatile uint64_t *)(TB520FU_WIFI_VTABLE_VA + slide);
    const volatile uint64_t *liveIfaceVtable = (const volatile uint64_t *)(TB520FU_WIFI_IFACE_VTABLE_VA + slide);
    gLiveFamilyVtable = liveVtable;
    gLiveIfaceVtable = liveIfaceVtable;

    void *modHandle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    tb520fu_wifi_net_static_init();
    gWifiNetMeta = new (gWifiNetMetaStorage) AdoptedMetaClass(
        "Tb520fuWifiNet", ioEthMeta, (unsigned int)sizeof(Tb520fuWifiNetObj));
    gWifiIfaceMeta = new (gWifiIfaceMetaStorage) AdoptedMetaClass(
        "Tb520fuWifiInterface", ioIfaceMeta, (unsigned int)sizeof(Tb520fuWifiIfaceObj));
    OSReturn postStatus = OSMetaClass::postModLoad(modHandle);
    printf("TB520FU WifiNet: metaclasses ready postModLoad=%x slide=%llx\n",
           postStatus, (unsigned long long)slide);

    for (unsigned s = 0; s < TB520FU_WIFI_SLOT_COUNT; ++s) {
        uint16_t div = tb520fu_wifi_slot_diversity[s];
        void *resigned = ptrauth_auth_and_resign(
            (void *)(uintptr_t)liveVtable[s], ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)(uintptr_t)&liveVtable[s], div),
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)&gAdoptedVtable[s], div));
        gAdoptedVtable[s] = (uint64_t)(uintptr_t)resigned;
    }
    installOverride(kSlotGetMetaClass,     (void *)&wifi_getMetaClass);
    installOverride(kSlotStart,            (void *)&wifi_start);
    installOverride(kSlotStop,             (void *)&wifi_stop);
    installOverride(kSlotOutputPacket,     (void *)&wifi_outputPacket);
    installOverride(kSlotGetFeatures,      (void *)&wifi_getFeatures);
    installOverride(kSlotEnable,           (void *)&wifi_enable);
    installOverride(kSlotDisable,          (void *)&wifi_disable);
    installOverride(kSlotCreateInterface,  (void *)&wifi_createInterface);
    installOverride(kSlotGetHwAddress,     (void *)&wifi_getHardwareAddress);
    installOverride(kSlotSetMulticastMode, (void *)&wifi_setMulticastMode);
    installOverride(kSlotSetMulticastList, (void *)&wifi_setMulticastList);
    installOverride(kSlotSetPromiscMode,   (void *)&wifi_setPromiscuousMode);

    for (unsigned s = 0; s < TB520FU_WIFI_IFACE_SLOT_COUNT; ++s) {
        uint16_t div = tb520fu_wifi_iface_slot_diversity[s];
        void *resigned = ptrauth_auth_and_resign(
            (void *)(uintptr_t)liveIfaceVtable[s], ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)(uintptr_t)&liveIfaceVtable[s], div),
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)&gAdoptedIfaceVtable[s], div));
        gAdoptedIfaceVtable[s] = (uint64_t)(uintptr_t)resigned;
    }
    installIfaceOverride(kIfaceSlotGetMetaClass,  (void *)&iface_getMetaClass);
    installIfaceOverride(kIfaceSlotNewUserClient, (void *)&iface_newUserClient);
    installIfaceOverride(kIfaceSlotPerformCmd,    (void *)&iface_performCommand);
    installIfaceOverride(kIfaceSlotAttachDLL,     (void *)&iface_attachToDataLinkLayer);

    Tb520fuWifiNetObj *obj = (Tb520fuWifiNetObj *)OSObject::operator new(sizeof(Tb520fuWifiNetObj));
    if (!obj) { thread_terminate(current_thread()); return; }
    memset(obj, 0, sizeof(Tb520fuWifiNetObj));
    typedef void (*C2Fn)(void *, const OSMetaClass *);
    familyFunc<C2Fn>(TB520FU_WIFI_C2_VA)(obj, gWifiNetMeta);
    void *signedVptr = ptrauth_sign_unauthenticated(
        (void *)gAdoptedVtable, ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator((void *)obj, kMetaClassBaseDiversity));
    memcpy(obj, &signedVptr, sizeof(signedVptr));

    IOService *resources = IOService::getResourceService();
    for (unsigned tries = 0; !resources && tries < 50; ++tries) {
        IOSleep(100);
        resources = IOService::getResourceService();
    }
    if (!resources) { thread_terminate(current_thread()); return; }
    IOService *svc = reinterpret_cast<IOService *>(obj);
    // As in Sm8750Wifi, set properties on a private provider before
    // IONetworkInterface::init derives its built-in and primary flags.
    IOService *radio = new IOService;
    const uint32_t unit = 0;
    uint8_t mac[6];
    tb520fu_wifi_mac(mac);
    if (!radio || !radio->init() || !radio->attach(resources)) {
        if (radio) radio->release();
        thread_terminate(current_thread());
        return;
    }
    radio->setName("LapisWLAN");
    radio->setProperty("built-in", (void *)&unit, 0);
    radio->setProperty("network-interface-unit-en", (void *)&unit, sizeof(unit));
    radio->setProperty("local-mac-address", mac, sizeof(mac));
    if (!svc->init() || !svc->attach(radio) || !svc->start(radio)) {
        printf("TB520FU WifiNet: attach/start failed\n");
        thread_terminate(current_thread());
        return;
    }
    svc->registerService();
    gActiveController = obj;

    printf("TB520FU WifiNet: controller ready (%p)\n", (void *)obj);
    thread_terminate(current_thread());
}

} /* namespace */

extern "C" void tb520fu_wifi_net_start(void)
{
    if (gActiveController || !lapis_menu_init()) return;
    gWifiRequest=lapis_ioctl;
    gWifiKernelRequest=lapis_user_request;
    thread_t thread = nullptr;
    if (kernel_thread_start(wifiNetWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
        printf("TB520FU WifiNet: worker started\n");
    }
}

extern "C" void lapis_air_link(bool up)
{
    gWifiLinkUp = up;
    Tb520fuWifiNetObj *obj = gActiveController;
    if (obj && obj->enabled) applyLink(obj, up);
}
