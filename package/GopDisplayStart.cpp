// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU macOS 27.3 GopFramebuffer runtime binding.
// Adapted cleanly from UniXNU-tb710fu/package/GopDisplayStart.cpp for Lenovo TB520FU
// (Tianma NT36532 2944x1840 BGRA32, 274x171 mm, 273 dpi, verified against HA2437CC live.dts).
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IORegistryEntry.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSString.h>
#include <libkern/OSKextLib.h>
#include <libkern/libkern.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <ptrauth.h>
#include <kern/debug.h>
#include <kern/thread.h>
#include "GopDisplayTraits.h"
#include "OriginalLegacyFramebufferABI.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void lapis_prepare_refresh();
extern "C" void tb520fu_gop_meta_init(void) __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
extern "C" IOService *native_legacy_display_allocate(void);
extern "C" void tb710fu_a750_start(void);
extern "C" int tb710fu_cdc_owns_display(void) __attribute__((weak_import));

/* 128-byte EDID 1.4 block for TB520FU internal panel (2944x1840, 274x171 mm, 273 dpi).
 * Timings verified from HA2437CC live.dts (qcom,mdss_dsi_panel_lapis_tianma_nt36532_dsc_3k_video):
 *   dual-DSI full-width hactive=2944, hfp=278, hsync=32, hbp=128 (hblank=438, htotal=3382)
 *   vactive=1840, vfp=26, vsync=2, vbp=182 (vblank=210, vtotal=2050)
 *   60 Hz pixel clock = 3382 * 2050 * 60 = 415.99 MHz (41599 in 10 kHz DTD units). */
static OSData *tb520fu_display_edid(void)
{
    uint8_t e[128] = {0};
    uint32_t sum = 0;

    e[0] = 0x00; e[1] = 0xFF; e[2] = 0xFF; e[3] = 0xFF;
    e[4] = 0xFF; e[5] = 0xFF; e[6] = 0xFF; e[7] = 0x00;
    e[8] = 0x30; e[9] = 0xAE;              /* "LEN" */
    e[10] = 0x20; e[11] = 0x05;            /* product ID 0x0520 */
    e[16] = 0x01; e[17] = 0x1E;            /* week 1, 2026 */
    e[18] = 0x01; e[19] = 0x04;            /* EDID 1.4 */
    e[20] = 0xA5;                          /* digital, 8 bpc, DisplayPort */
    e[21] = 27; e[22] = 17;                /* 27 x 17 cm: 2944x1840, 12.7" diagonal */
    e[23] = 120;                           /* gamma 2.2 */
    e[24] = 0x06;                          /* RGB 4:4:4, sRGB default, preferred timing */
    e[25] = 0xEE; e[26] = 0x91; e[27] = 0xA3; e[28] = 0x54; e[29] = 0x4C;
    e[30] = 0x99; e[31] = 0x26; e[32] = 0x0F; e[33] = 0x50; e[34] = 0x54;
    for (int i = 38; i < 54; i += 2) { e[i] = 0x01; e[i + 1] = 0x01; }

    /* DTD: 2944x1840 @ 60 Hz (415.99 MHz) */
    e[54] = 0x7F; e[55] = 0xA2;            /* 41599 -> 415.99 MHz */
    e[56] = 0x80; e[57] = 0xB6; e[58] = 0xB1;   /* hactive 2944 (0xB80), hblank 438 (0x1B6) */
    e[59] = 0x30; e[60] = 0xD2; e[61] = 0x70;   /* vactive 1840 (0x730), vblank 210 (0x0D2) */
    e[62] = 0x16; e[63] = 0x20; e[64] = 0xA2; e[65] = 0x44; /* hfp 278, hsync 32, vfp 26, vsync 2 */
    e[66] = 0x12; e[67] = 0xAB; e[68] = 0x10;   /* 274 x 171 mm */
    e[69] = 0x00; e[70] = 0x00; e[71] = 0x1E;

    /* Monitor name descriptor */
    e[72] = 0x00; e[73] = 0x00; e[74] = 0x00; e[75] = 0xFC; e[76] = 0x00;
    const char *name = "TB520FU";
    for (int i = 0; i < 13; i++) { e[77 + i] = (i < 7) ? (uint8_t)name[i] : ' '; }
    e[89] = 0x0A;

    /* Range limits: 48-60 Hz, 30-130 kHz, 420 MHz */
    e[90] = 0x00; e[91] = 0x00; e[92] = 0x00; e[93] = 0xFD; e[94] = 0x00;
    e[95] = 48; e[96] = 60; e[97] = 30; e[98] = 130; e[99] = 42;
    e[100] = 0x00; e[101] = 0x0A;
    for (int i = 102; i < 108; i++) { e[i] = 0x20; }

    /* Dummy descriptor */
    e[108] = 0x00; e[109] = 0x00; e[110] = 0x00; e[111] = 0x10; e[112] = 0x00;
    e[126] = 0x00;
    for (int i = 0; i < 127; i++) { sum += e[i]; }
    e[127] = (uint8_t)(256 - (sum & 0xFF));
    return OSData::withBytes(e, sizeof(e));
}

namespace {
volatile uint32_t gGopStarted = 0;
const OSMetaClass *gLegacyParent = nullptr;
uintptr_t gLegacyVtable = 0;
uint64_t *gLegacyTable = nullptr;
IOService *gGopProvider = nullptr;

template <typename Fn>
Fn legacyEntry(unsigned slot)
{
    const volatile uint64_t *entries = (const volatile uint64_t *)gLegacyVtable;
    uintptr_t slotModifier = ptrauth_blend_discriminator((void *)&entries[slot],
                                                         tb520fu_gop_slot_diversity[slot]);
    void *entry = ptrauth_auth_and_resign((void *)(uintptr_t)entries[slot],
                                          ptrauth_key_function_pointer, slotModifier,
                                          ptrauth_key_function_pointer, 0);
    return (Fn)(uintptr_t)entry;
}

bool legacySlotIsOwned(unsigned slot)
{
    for (unsigned i = 0; i < TB520FU_GOP_OWNED_COUNT; i++) {
        if (tb520fu_gop_owned_slots[i] == slot) return true;
    }
    switch (slot) {
    case TB520FU_GOP_SLOT_START:
    case TB520FU_GOP_SLOT_STOP:
    case TB520FU_GOP_SLOT_FREE:
    case TB520FU_GOP_SLOT_SETPROPERTIES:
    case TB520FU_GOP_SLOT_SETPOWERSTATE:
    case TB520FU_GOP_SLOT_NEWUSERCLIENT:
    case TB520FU_GOP_SLOT_REGISTERSERVICE:
        return true;
    default:
        return false;
    }
}

bool legacyVtableLooksReviewed(uintptr_t vtable)
{
    if (!vtable || (vtable & 7u) != 0) return false;
    const volatile uint64_t *words = (const volatile uint64_t *)vtable;
    for (unsigned slot = 0; slot < TB520FU_GOP_SLOT_COUNT; slot++) {
        uint64_t word = words[slot];
        uintptr_t addr = (uintptr_t)ptrauth_strip((void *)(uintptr_t)word, ptrauth_key_function_pointer);
        if ((addr >> 48) != 0xffffu || (addr & 3u) != 0) {
            printf("TB520FU GopDisplay: bad vtable slot %u\n", slot);
            return false;
        }
    }
    return true;
}

IOService *allocate_gop_provider()
{
    IOService *provider = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("AppleARMIODevice"));
    if (provider && provider->init()) return provider;
    OSSafeReleaseNULL(provider);
    provider = new IOService;
    if (provider && provider->init()) return provider;
    OSSafeReleaseNULL(provider);
    return nullptr;
}

IOService *publish_gop_memory(IOService *resources)
{
    if (gGopProvider) return gGopProvider;
    PE_Video video = {};
    if (!resources || PE_current_console(&video)) return nullptr;
    if (!video.v_baseAddr || video.v_depth != 32 || !video.v_width || !video.v_height ||
        video.v_rotate || video.v_width > 16384 || video.v_height > 16384 ||
        video.v_rowBytes < video.v_width * 4u ||
        video.v_rowBytes > UINT64_MAX / video.v_height) {
        return nullptr;
    }
    const uint64_t bytes = (uint64_t)video.v_rowBytes * video.v_height;
    IODeviceMemory *range = IODeviceMemory::withRange((IOPhysicalAddress)video.v_baseAddr, (IOByteCount)bytes);
    OSArray *ranges = range ? OSArray::withCapacity(1) : nullptr;
    if (!ranges || !ranges->setObject(range)) {
        OSSafeReleaseNULL(range);
        OSSafeReleaseNULL(ranges);
        return nullptr;
    }
    IOService *provider = allocate_gop_provider();
    if (!provider) {
        OSSafeReleaseNULL(range);
        OSSafeReleaseNULL(ranges);
        return nullptr;
    }
    provider->setName("TB520FUGopProvider");
    uint32_t dotPitch = 273; /* 2944 / (274 mm / 25.4) = 272.9 dpi */
    PE_parse_boot_argn("tb520fu-gop-dpi", &dotPitch, sizeof(dotPitch));
    if (dotPitch) {
        OSData *pitch = OSData::withBytes(&dotPitch, sizeof(dotPitch));
        if (pitch) {
            provider->setProperty("dot-pitch", pitch);
            pitch->release();
        }
    }
    provider->setDeviceMemory(ranges);
    OSSafeReleaseNULL(range);
    OSSafeReleaseNULL(ranges);
    if (!provider->attach(resources)) {
        provider->release();
        return nullptr;
    }
    (void)provider->start(resources);
    gGopProvider = provider;
    printf("TB520FU GopDisplay: GOP fb phys=%llx %ux%u stride=%u\n",
           (unsigned long long)video.v_baseAddr, (unsigned)video.v_width,
           (unsigned)video.v_height, (unsigned)video.v_rowBytes);
    return provider;
}

void attach_gop_device_tree(IOService *provider)
{
    IORegistryEntry *armIo = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
    if (!armIo) return;
    const char type[] = "display-subsystem";
    OSData *data = OSData::withBytes(type, sizeof(type));
    if (data && provider->setProperty("device_type", data)) {
        provider->setName("gop-display", gIODTPlane);
        (void)provider->attachToParent(armIo, gIODTPlane);
    }
    OSSafeReleaseNULL(data);
    armIo->release();
}

bool wait_for_surface_root(void)
{
    for (unsigned attempt = 1; attempt <= 6; attempt++) {
        if (attempt >= 2) {
            (void)OSKextLoadKextWithIdentifier("com.apple.iokit.IOSurface");
        }
        OSDictionary *matching = OSDictionary::withCapacity(1);
        OSString *core = OSString::withCString("IOCoreSurfaceRoot");
        OSString *root = OSString::withCString("IOSurfaceRoot");
        const OSObject *names[2] = { core, root };
        OSArray *list = (core && root) ? OSArray::withObjects(names, 2) : nullptr;
        IOService *surface = nullptr;
        if (matching && list && matching->setObject(gIONameMatchKey, list)) {
            surface = IOService::waitForMatchingService(matching, 5000000000ULL);
        }
        OSSafeReleaseNULL(list);
        OSSafeReleaseNULL(matching);
        OSSafeReleaseNULL(core);
        OSSafeReleaseNULL(root);
        if (surface) {
            surface->release();
            return true;
        }
        if (attempt < 6) IOSleep(1000);
    }
    return false;
}

void gopDisplayRun(bool skipSettle)
{
    /* Wait briefly so bsd_init finishes APFS/NativeUfs/IOBSDInit without contention
     * before matching IOSurfaceRoot and starting IOMobileFramebuffer. When the CDC
     * display thread already waited for settle and brought up A750, run immediately. */
    if (!skipSettle) {
        uint32_t settleMs = 1500;
        PE_parse_boot_argn("tb520fu-gop-settle", &settleMs, sizeof(settleMs));
        if (settleMs > 10000) settleMs = 10000;
        if (settleMs) IOSleep(settleMs);
    }

    const OSSymbol *name = OSSymbol::withCString("IOMobileFramebufferLegacy");
    const OSMetaClass *meta = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    if (!meta) {
        (void)OSKextLoadKextWithIdentifier("com.apple.iokit.IOMobileGraphicsFamily");
        meta = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    }
    OSSafeReleaseNULL(name);
    if (!meta || meta->getClassSize() != TB520FU_GOP_INSTANCE_SIZE) {
        printf("TB520FU GopDisplay: IOMobileFramebufferLegacy unavailable or size mismatch\n");
        return;
    }

    uintptr_t metaclass = (uintptr_t)meta;
    uintptr_t slide = metaclass - (uintptr_t)TB520FU_GOP_METACLASS_VA;
    uintptr_t vtable = (uintptr_t)TB520FU_GOP_VTABLE_VA + slide;
    if (!legacyVtableLooksReviewed(vtable)) {
        return;
    }

    gLegacyParent = meta;
    gLegacyVtable = vtable;

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        return;
    }
    tb520fu_gop_meta_init();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
        return;
    }

    OSDictionary *matching = IOService::serviceMatching("IOResources");
    IOService *resources = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    OSSafeReleaseNULL(matching);
    if (!resources) {
        return;
    }

    IOService *provider = publish_gop_memory(resources);
    if (!provider) {
        resources->release();
        return;
    }
    lapis_prepare_refresh();
    attach_gop_device_tree(provider);

    IOService *display = native_legacy_display_allocate();
    if (!display) {
        resources->release();
        return;
    }
    display->retain();
    display->release();
    if (!display->init()) {
        display->release();
        resources->release();
        return;
    }

    display->setProperty("IOClass", "IOMobileFramebuffer");
    display->setProperty("IOMatchCategory", "IOMobileFramebuffer");
    display->setProperty("IOProviderClass", provider->getMetaClass()->getClassName());
    display->setName("IOMobileFramebuffer");
    if (OSData *edid = tb520fu_display_edid()) {
        display->setProperty("NativeDisplayEDID", edid);
        edid->release();
    }

    if (!display->attach(provider)) {
        printf("TB520FU GopDisplay: attach failed\n");
        display->release();
        resources->release();
        return;
    }
    if (!wait_for_surface_root()) {
        printf("TB520FU GopDisplay: IOSurfaceRoot unavailable\n");
        display->release();
        resources->release();
        return;
    }

    /* Bring up Adreno 750 and publish AGXAccelerator BEFORE registering IOMobileFramebuffer
     * so WindowServer finds a live Metal GPU device on its first display probe. */
    if (!skipSettle) {
        tb710fu_a750_start();
    }

    if (display->start(provider)) {
        display->registerService();
        printf("TB520FU GopDisplay: registered IOMobileFramebuffer\n");
    } else {
        printf("TB520FU GopDisplay: display start failed\n");
    }
    display->release();
    resources->release();
}

void gopDisplayWorker(void *, wait_result_t)
{
    gopDisplayRun(false);
    thread_terminate(current_thread());
}
} // namespace

extern "C" const OSMetaClass *native_tb520fu_legacy_parent(void)
{
    if (!gLegacyParent) {
        panic("TB520FU GopDisplay: IOMobileFramebufferLegacy parent unresolved");
    }
    return gLegacyParent;
}

extern "C" void native_tb520fu_gop_adopt(void *object)
{
    if (!object || !gLegacyVtable) return;
    uintptr_t rawStatic = *(uintptr_t *)object;
    uintptr_t staticTable = (uintptr_t)ptrauth_strip((void *)rawStatic, ptrauth_key_cxx_vtable_pointer);
    if (!staticTable) return;
    if (!gLegacyTable) {
        uint64_t *table = (uint64_t *)IOMallocZero(sizeof(uint64_t) * TB520FU_GOP_SLOT_COUNT);
        if (!table) return;
        const uint64_t *origWords = (const uint64_t *)gLegacyVtable;
        const uint64_t *ownedWords = (const uint64_t *)staticTable;
        for (unsigned slot = 0; slot < TB520FU_GOP_SLOT_COUNT; slot++) {
            uint64_t src = legacySlotIsOwned(slot) ? ownedWords[slot] : origWords[slot];
            void *stripped = ptrauth_strip((void *)(uintptr_t)src, ptrauth_key_function_pointer);
            uint64_t disc = ptrauth_blend_discriminator(&table[slot], tb520fu_gop_slot_diversity[slot]);
            table[slot] = (uint64_t)(uintptr_t)ptrauth_sign_unauthenticated(stripped, ptrauth_key_function_pointer, disc);
        }
        gLegacyTable = table;
    }
    uint64_t vdisc = ptrauth_blend_discriminator(object, 0xcda1u);
    *(uintptr_t *)object = (uintptr_t)ptrauth_sign_unauthenticated(gLegacyTable, ptrauth_key_cxx_vtable_pointer, vdisc);
}

extern "C" void native_legacy_parent_free(void *display)
{
    legacyEntry<void (*)(void *)>(TB520FU_GOP_SLOT_FREE)(display);
}

extern "C" bool native_legacy_parent_start(void *display, IOService *provider)
{
    return legacyEntry<bool (*)(void *, IOService *)>(TB520FU_GOP_SLOT_START)(display, provider);
}

extern "C" void native_legacy_parent_stop(void *display, IOService *provider)
{
    legacyEntry<void (*)(void *, IOService *)>(TB520FU_GOP_SLOT_STOP)(display, provider);
}

extern "C" IOReturn native_legacy_parent_set_properties(void *display, OSObject *properties)
{
    return legacyEntry<IOReturn (*)(void *, OSObject *)>(TB520FU_GOP_SLOT_SETPROPERTIES)(display, properties);
}

extern "C" IOReturn native_legacy_parent_set_power_state(void *display, unsigned long ordinal, IOService *device)
{
    return legacyEntry<IOReturn (*)(void *, unsigned long, IOService *)>(TB520FU_GOP_SLOT_SETPOWERSTATE)(display, ordinal, device);
}

extern "C" IOReturn native_legacy_parent_new_user_client(void *display, task_t task, void *security,
                                                         UInt32 type, IOUserClient **client)
{
    return legacyEntry<IOReturn (*)(void *, task_t, void *, UInt32, IOUserClient **)>(
        TB520FU_GOP_SLOT_NEWUSERCLIENT)(display, task, security, type, client);
}

extern "C" bool native_legacy_parent_refresh_attributes(void *display, uint64_t *words, bool fixed)
{
    return legacyEntry<bool (*)(void *, uint64_t *, bool)>(TB520FU_GOP_SLOT_GETREFRESHATTRIBUTES)(display, words, fixed);
}

extern "C" void native_legacy_parent_complete_current_swap(void *display)
{
    legacyEntry<void (*)(void *)>(TB520FU_GOP_SLOT_COMPLETECURRENTSWAP)(display);
}

extern "C" void native_legacy_parent_display_dimensions(void *display, uint32_t *width, uint32_t *height)
{
    legacyEntry<void (*)(void *, uint32_t *, uint32_t *)>(TB520FU_GOP_SLOT_GETDISPLAYDIMENSIONS)(display, width, height);
}

extern "C" int native_legacy_parent_apply_state_request(void *display, OriginalLegacyStateRequest *request, bool powered)
{
    return legacyEntry<int (*)(void *, OriginalLegacyStateRequest *, bool)>(TB520FU_GOP_SLOT_APPLYSTATEREQUEST)(display, request, powered);
}

extern "C" void native_legacy_parent_create_default_surface(void *display)
{
    legacyEntry<void (*)(void *)>(TB520FU_GOP_SLOT_CREATEDEFAULTFBSURFACE)(display);
}

extern "C" IOReturn native_legacy_parent_swap_submit(void *display, IOMFBSwapRec *record,
                                                     IOUserClient *client, uint32_t *result)
{
    return legacyEntry<IOReturn (*)(void *, IOMFBSwapRec *, IOUserClient *, uint32_t *)>(
        TB520FU_GOP_SLOT_SWAP_SUBMIT)(display, record, client, result);
}

extern "C" void native_tb520fu_gop_display_start(void)
{
    if (__atomic_exchange_n(&gGopStarted, 1u, __ATOMIC_ACQ_REL)) return;
    uint32_t enabled = 0;
    PE_parse_boot_argn("tb520fu-gop", &enabled, sizeof(enabled));
    if (enabled != 1) return;

    if (&tb710fu_cdc_owns_display && tb710fu_cdc_owns_display()) {
        /* Already executing on cdc_display_thread after settle + A750 bring-up. */
        gopDisplayRun(true);
        return;
    }

    thread_t thread = nullptr;
    if (kernel_thread_start(gopDisplayWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        printf("TB520FU GopDisplay: failed to spawn display worker thread\n");
    }
}
