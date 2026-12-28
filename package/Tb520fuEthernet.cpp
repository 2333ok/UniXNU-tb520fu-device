// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU macOS 27.3 virtual en0 (IOEthernetController) for IOTimeSyncFamily /
// clocksyncd / WindowServer.
// Adapted from UniXNU-tb710fu/package/Tb710fuEthernet.cpp.
//
// Why macOS needs en0 before Wi-Fi: IOTimeSyncFamily derives the TimeSync clock ID
// from the MAC address of an IOEthernetInterface (or IO80211Interface); without one,
// clocksyncd never publishes a TimeSync clock and WindowServer waits indefinitely.

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <kern/thread.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/libkern.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <ptrauth.h>
#include <stdint.h>
#include <string.h>

#include "Tb520fuEthernetSlots.h"

extern kmod_info_t g_kernel_kmod_info;

namespace {

constexpr uint16_t kMetaClassBaseDiversity = 0xcda1; /* "_ZTV15OSMetaClassBase" */

/* Verified 26C5035r IOEthernetController vtable slots & PAC diversities. */
constexpr unsigned kSlotGetMetaClass      = 7;   /* 0xfffc */
constexpr unsigned kSlotStart             = 190; /* 0x3c68 */
constexpr unsigned kSlotStop              = 191; /* 0xb085 */
constexpr unsigned kSlotOutputPacket      = 273; /* 0x9848 */
constexpr unsigned kSlotGetFeatures       = 274; /* 0xe6e8 */
constexpr unsigned kSlotFreePacket        = 303; /* 0xa2d8 */
constexpr unsigned kSlotSetLinkStatus     = 310; /* 0x6eee */
constexpr unsigned kSlotEnable            = 316; /* 0x6f6f */
constexpr unsigned kSlotDisable           = 317; /* 0x1804 */
constexpr unsigned kSlotAttachInterface   = 318; /* 0x5f28 */
constexpr unsigned kSlotDetachInterface   = 319; /* 0xac19 */
constexpr unsigned kSlotGetHwAddress      = 362; /* 0xe6df */
constexpr unsigned kSlotSetMulticastMode  = 364; /* 0xc8ed */
constexpr unsigned kSlotSetMulticastList  = 365; /* 0xc02e */
constexpr unsigned kSlotSetPromiscMode    = 366; /* 0x7a53 */

constexpr uint32_t kIONetworkFeatureNoBSDWait = 0x00000001u;
constexpr uint32_t kIONetworkLinkValid        = 0x00000001u;
constexpr uint32_t kIONetworkLinkActive       = 0x00000002u;
constexpr uint32_t kIOReturnOutputSuccess     = 0x00000000u;

struct Tb520fuEthObj {
    uint8_t familyStorage[TB520FU_ETH_INSTANCE_SIZE];
    IOService *iface;
    uint8_t mac[6];
    uint8_t pad[2];
};

static_assert(offsetof(Tb520fuEthObj, iface) == TB520FU_ETH_INSTANCE_SIZE,
              "Family storage must match 26C5035r IOEthernetController instance size");

class Tb520fuEthernetMetaClass final : public OSMetaClass {
public:
    static void *operator new(size_t, void *p) noexcept { return p; }
    Tb520fuEthernetMetaClass(const char *name, const OSMetaClass *superClass, unsigned int size)
        : OSMetaClass(name, superClass, size) {}
    OSObject *alloc() const override { return nullptr; }
};

alignas(Tb520fuEthernetMetaClass) unsigned char gEthMetaStorage[sizeof(Tb520fuEthernetMetaClass)];
const OSMetaClass *gEthMeta;
const volatile uint64_t *gLiveFamilyVtable;
uint64_t gAdoptedVtable[TB520FU_ETH_SLOT_COUNT];
Tb520fuEthObj *gActiveController;

bool canonicalKernelVa(uintptr_t addr)
{
    return (addr >> 48) == 0xffffull && (addr & 1u) == 0;
}

template <typename Fn>
Fn familySlot(unsigned slot)
{
    const volatile uint64_t *entryPtr = &gLiveFamilyVtable[slot];
    uintptr_t signedEntry = (uintptr_t)entryPtr[0];
    uint16_t div = tb520fu_eth_slot_diversity[slot];
    void *resigned = ptrauth_auth_and_resign(
        (void *)signedEntry,
        ptrauth_key_function_pointer,
        ptrauth_blend_discriminator((void *)(uintptr_t)entryPtr, div),
        ptrauth_key_function_pointer,
        0);
    return reinterpret_cast<Fn>(resigned);
}

void installOverride(unsigned slot, void *fn)
{
    uint16_t div = tb520fu_eth_slot_diversity[slot];
    void *raw = ptrauth_strip(fn, ptrauth_key_function_pointer);
    void *signedPtr = ptrauth_sign_unauthenticated(
        raw,
        ptrauth_key_function_pointer,
        ptrauth_blend_discriminator((void *)&gAdoptedVtable[slot], div));
    gAdoptedVtable[slot] = (uint64_t)(uintptr_t)signedPtr;
}

void deriveBoardMac(uint8_t out[6])
{
    uint64_t seed = 0x5442353230465500ull; /* "TB520FU\0" fallback */
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    if (chosen) {
        OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
        if (id && id->getLength() >= sizeof(seed)) {
            uint64_t chip = 0;
            memcpy(&chip, id->getBytesNoCopy(), sizeof(chip));
            if (chip != 0) {
                seed = chip;
            }
        }
        chosen->release();
    }
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned i = 0; i < 8; ++i) {
        h = (h ^ ((seed >> (8 * i)) & 0xffu)) * 0x100000001b3ull;
    }
    for (unsigned i = 0; i < 6; ++i) {
        out[i] = (uint8_t)(h >> (8 * i));
    }
    out[0] = (uint8_t)((out[0] & 0xfeu) | 0x02u); /* locally administered, unicast */
}

const OSMetaClass *eth_getMetaClass(const void *) { return gEthMeta; }
uint32_t eth_getFeatures(const void *) { return kIONetworkFeatureNoBSDWait; }

IOReturn eth_getHardwareAddress(void *self, void *out)
{
    if (!self || !out) return kIOReturnBadArgument;
    Tb520fuEthObj *obj = reinterpret_cast<Tb520fuEthObj *>(self);
    memcpy(out, obj->mac, sizeof(obj->mac));
    return kIOReturnSuccess;
}

IOReturn eth_enable(void *self, void *)
{
    typedef bool (*SetLinkFn)(void *, uint32_t, const void *, uint64_t, void *);
    familySlot<SetLinkFn>(kSlotSetLinkStatus)(self, kIONetworkLinkValid | kIONetworkLinkActive, nullptr, 1000000000ULL, nullptr);
    return kIOReturnSuccess;
}

IOReturn eth_disable(void *self, void *)
{
    typedef bool (*SetLinkFn)(void *, uint32_t, const void *, uint64_t, void *);
    familySlot<SetLinkFn>(kSlotSetLinkStatus)(self, kIONetworkLinkValid, nullptr, 0ULL, nullptr);
    return kIOReturnSuccess;
}

extern "C" void tb520fu_wifi_output(void *);
static void *wifiController;
uint32_t eth_outputPacket(void *self, void *mbuf, void *)
{
    if (mbuf) {
        tb520fu_wifi_output(mbuf);
        typedef void (*FreePktFn)(void *, void *, uint32_t);
        familySlot<FreePktFn>(kSlotFreePacket)(self, mbuf, 0);
    }
    return kIOReturnOutputSuccess;
}

IOReturn eth_setMulticastMode(void *, bool) { return kIOReturnSuccess; }
IOReturn eth_setMulticastList(void *, void *, uint32_t) { return kIOReturnSuccess; }
IOReturn eth_setPromiscuousMode(void *, bool) { return kIOReturnSuccess; }

bool eth_start(void *self, IOService *provider)
{
    Tb520fuEthObj *obj = reinterpret_cast<Tb520fuEthObj *>(self);
    IOService *svc = reinterpret_cast<IOService *>(self);
    deriveBoardMac(obj->mac);
    printf("TB520FU Ethernet: start MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
           obj->mac[0], obj->mac[1], obj->mac[2], obj->mac[3], obj->mac[4], obj->mac[5]);

    typedef bool (*BaseStartFn)(void *, IOService *);
    if (!familySlot<BaseStartFn>(kSlotStart)(self, provider)) {
        printf("TB520FU Ethernet: base IONetworkController::start failed\n");
        return false;
    }
    svc->setProperty("IOBuiltin", true);

    typedef bool (*AttachIfFn)(void *, IOService **, bool);
    IOService *iface = nullptr;
    if (!familySlot<AttachIfFn>(kSlotAttachInterface)(self, &iface, true) || !iface) {
        printf("TB520FU Ethernet: attachInterface failed\n");
        return false;
    }
    obj->iface = iface;
    __atomic_store_n(&wifiController,self,__ATOMIC_RELEASE);
    printf("TB520FU Ethernet: en0 attached (%p)\n", (void *)iface);
    return true;
}

void eth_stop(void *self, IOService *provider)
{
    __atomic_store_n(&wifiController,nullptr,__ATOMIC_RELEASE);
    Tb520fuEthObj *obj = reinterpret_cast<Tb520fuEthObj *>(self);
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

void ethernetWorker(void *, wait_result_t)
{
    const OSMetaClass *ioEthMeta = findMetaClass("IOEthernetController");
    if (!ioEthMeta) {
        (void)OSKextLoadKextWithIdentifier("com.apple.iokit.IONetworkingFamily");
        ioEthMeta = findMetaClass("IOEthernetController");
    }
    if (!ioEthMeta || ioEthMeta->getClassSize() != TB520FU_ETH_INSTANCE_SIZE) {
        printf("TB520FU Ethernet: IOEthernetController unavailable or size mismatch\n");
        thread_terminate(current_thread());
        return;
    }

    uintptr_t metaAddr = (uintptr_t)ioEthMeta;
    uintptr_t slide = metaAddr - TB520FU_ETH_METACLASS_VA;
    uintptr_t liveVtableAddr = TB520FU_ETH_VTABLE_VA + slide;
    uintptr_t c2Addr = TB520FU_ETH_C2_VA + slide;
    if ((slide & 0x3fffull) != 0 || !canonicalKernelVa(liveVtableAddr) || (liveVtableAddr & 7u) != 0 ||
        !canonicalKernelVa(c2Addr) || (c2Addr & 3u) != 0) {
        printf("TB520FU Ethernet: invalid slide/vtable/c2\n");
        thread_terminate(current_thread());
        return;
    }

    uint32_t c2Prologue = 0;
    memcpy(&c2Prologue, (const void *)c2Addr, sizeof(c2Prologue));
    if (c2Prologue != 0xd503245fu) {
        printf("TB520FU Ethernet: unexpected C2 prologue %08x\n", c2Prologue);
        thread_terminate(current_thread());
        return;
    }

    const volatile uint64_t *liveVtable = (const volatile uint64_t *)liveVtableAddr;
    for (unsigned s = 0; s < TB520FU_ETH_SLOT_COUNT; ++s) {
        uintptr_t target = (uintptr_t)ptrauth_strip((void *)(uintptr_t)liveVtable[s],
                                                      ptrauth_key_function_pointer);
        if (!canonicalKernelVa(target) || (target & 3u) != 0) {
            printf("TB520FU Ethernet: invalid live vtable slot %u\n", s);
            thread_terminate(current_thread());
            return;
        }
    }
    gLiveFamilyVtable = liveVtable;

    void *modHandle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    Tb520fuEthernetMetaClass *metaObj = new (gEthMetaStorage) Tb520fuEthernetMetaClass(
        "Tb520fuEthernet", ioEthMeta, (unsigned int)sizeof(Tb520fuEthObj));
    (void)OSMetaClass::postModLoad(modHandle);
    gEthMeta = metaObj;

    for (unsigned s = 0; s < TB520FU_ETH_SLOT_COUNT; ++s) {
        uint16_t div = tb520fu_eth_slot_diversity[s];
        void *resigned = ptrauth_auth_and_resign(
            (void *)(uintptr_t)liveVtable[s],
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)(uintptr_t)&liveVtable[s], div),
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)&gAdoptedVtable[s], div));
        gAdoptedVtable[s] = (uint64_t)(uintptr_t)resigned;
    }

    installOverride(kSlotGetMetaClass,     (void *)&eth_getMetaClass);
    installOverride(kSlotStart,            (void *)&eth_start);
    installOverride(kSlotStop,             (void *)&eth_stop);
    installOverride(kSlotOutputPacket,     (void *)&eth_outputPacket);
    installOverride(kSlotGetFeatures,      (void *)&eth_getFeatures);
    installOverride(kSlotEnable,           (void *)&eth_enable);
    installOverride(kSlotDisable,          (void *)&eth_disable);
    installOverride(kSlotGetHwAddress,     (void *)&eth_getHardwareAddress);
    installOverride(kSlotSetMulticastMode, (void *)&eth_setMulticastMode);
    installOverride(kSlotSetMulticastList, (void *)&eth_setMulticastList);
    installOverride(kSlotSetPromiscMode,   (void *)&eth_setPromiscuousMode);

    Tb520fuEthObj *obj = (Tb520fuEthObj *)OSObject::operator new(sizeof(Tb520fuEthObj));
    if (!obj) {
        thread_terminate(current_thread());
        return;
    }
    memset(obj, 0, sizeof(Tb520fuEthObj));

    typedef void (*C2Fn)(void *, const OSMetaClass *);
    C2Fn c2 = reinterpret_cast<C2Fn>(
        ptrauth_sign_unauthenticated((void *)c2Addr, ptrauth_key_function_pointer, 0));
    c2(obj, gEthMeta);

    void *signedVptr = ptrauth_sign_unauthenticated(
        (void *)gAdoptedVtable,
        ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator((void *)obj, kMetaClassBaseDiversity));
    memcpy(obj, &signedVptr, sizeof(signedVptr));

    IOService *resources = IOService::getResourceService();
    for (unsigned tries = 0; !resources && tries < 50; ++tries) {
        IOSleep(100);
        resources = IOService::getResourceService();
    }
    if (!resources) {
        thread_terminate(current_thread());
        return;
    }

    IOService *svc = reinterpret_cast<IOService *>(obj);
    if (!svc->init()) {
        thread_terminate(current_thread());
        return;
    }
    svc->setName("Tb520fuEthernet");
    if (!svc->attach(resources) || !svc->start(resources)) {
        svc->detach(resources);
        thread_terminate(current_thread());
        return;
    }
    svc->registerService();
    gActiveController = obj;
    printf("TB520FU Ethernet: registered en0 controller (%p)\n", (void *)obj);
    thread_terminate(current_thread());
}

}  // namespace

extern "C" void tb520fu_wifi_net_start();
extern "C" void lapis_air_link(bool);
static bool nativeWifi;

extern "C" void tb520fu_ethernet_probe(void)
{
    uint32_t enabled = 1;
    if (PE_parse_boot_argn("en0", &enabled, sizeof(enabled)) && enabled == 0) {
        return;
    }
    uint32_t mode=0;
    if (PE_parse_boot_argn("wifi",&mode,sizeof mode) && mode==6) {
        nativeWifi=true;
        return tb520fu_wifi_net_start();
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(ethernetWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}

extern "C" void tb520fu_wifi_mac(uint8_t *mac)
{
    deriveBoardMac(mac);
}

extern "C" void tb520fu_wifi_link(int up)
{
    if (nativeWifi) return lapis_air_link(up!=0);
    auto self=__atomic_load_n(&wifiController,__ATOMIC_ACQUIRE);
    if (!self) return;
    if (up) eth_enable(self,nullptr);
    else eth_disable(self,nullptr);
}
