// SPDX-License-Identifier: BSD-2-Clause-Patent
// GPIO SPI and 26C5035r HID binding adapted from UniXNU-tb710fu@4c507c1
// package/Tb710fuInput/Tb710fuInputProbe.cpp for the Tianma panel.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <ptrauth.h>
#include "Tb710fuInputHidSlots.h"
#include "../Tb520fuA750/Tb710fuAddon.h"
#include "NativeAdrenoSha256.h"
extern "C" {
#include "TouchProtocol.h"
}
extern kmod_info_t g_kernel_kmod_info;

namespace {
#define TOUCH_LOG(fmt, ...) IOLog("TB520FU touch: " fmt, ##__VA_ARGS__)
uint64_t table[TB710FU_HID_VTABLE_SLOTS];
IOBufferMemoryDescriptor *report;
IOService *device;
const OSMetaClass *touchMeta;

class TouchMeta final : public OSMetaClass {
public:
    static void *operator new(size_t, void *p) noexcept { return p; }
    TouchMeta(const OSMetaClass *parent)
        : OSMetaClass("Tb520fuTouch", parent, TB710FU_HID_INSTANCE_BYTES) {}
    OSObject *alloc() const override { return nullptr; }
};
alignas(TouchMeta) unsigned char metaStorage[sizeof(TouchMeta)];

const OSMetaClass *getMeta(const void *) { return touchMeta; }
OSNumber *vendor(const void *) { return OSNumber::withNumber(0x17ef, 32); }
OSNumber *product(const void *) { return OSNumber::withNumber(1, 32); }
IOReturn descriptor(const void *, IOMemoryDescriptor **out)
{
    if (!out) return kIOReturnBadArgument;
    *out = IOBufferMemoryDescriptor::withBytes(tb520fu_hid_touch_descriptor,
        tb520fu_hid_touch_descriptor_bytes, kIODirectionNone);
    return *out ? kIOReturnSuccess : kIOReturnNoMemory;
}
void compute_display_container_uuid(char out[37])
{
    /* Exact FNV-1a v5 UUID used by NativeLegacyDisplay::containerID() so
     * WindowServer binds our touch digitizer to the 2944x1840 display. */
    uint64_t seed = 0;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
        if (id && id->getLength() >= sizeof(seed)) {
            memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
        }
        chosen->release();
    }
    static const char label[] = "builtin-display-container";
    uint64_t h = 0xcbf29ce484222325ull;
    uint8_t u[16];
    for (unsigned i = 0; i < 8u; ++i) {
        h = (h ^ ((seed >> (8u * i)) & 0xffu)) * 0x100000001b3ull;
    }
    for (unsigned half = 0; half < 2u; ++half) {
        for (const char *c = label; *c; ++c) {
            h = (h ^ (uint8_t)*c) * 0x100000001b3ull;
        }
        h = (h ^ half) * 0x100000001b3ull;
        for (unsigned i = 0; i < 8u; ++i) {
            u[half * 8u + i] = (uint8_t)(h >> (8u * i));
        }
    }
    u[6] = (uint8_t)((u[6] & 0x0fu) | 0x50u);
    u[8] = (uint8_t)((u[8] & 0x3fu) | 0x80u);
    snprintf(out, 37,
             "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}

constexpr uint16_t kMetaClassBaseDiversity = 0xcda1; // OSMetaClassBase

bool is_kernel_pointer(const void *pointer)
{
    const uintptr_t value = (uintptr_t)pointer;

    /* Kernel text and data are canonical addresses above 0xfffff00000000000;
     * an authentication failure leaves a poisoned pointer outside that range. */
    return value >= (uintptr_t)0xfffff00000000000ULL && value != (uintptr_t)~0ULL;
}
void install_hid_override(uint64_t *table, unsigned slot, void *function)
{
    void *raw = ptrauth_strip(function, ptrauth_key_function_pointer);
    table[slot] = (uint64_t)(uintptr_t)ptrauth_sign_unauthenticated(
        raw, ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(&table[slot], tb710fu_hid_slot_diversity[slot]));
}

bool adopt_vtable(::IOService *device, uint64_t *table)
{
    /* The live object's vptr is signed with the C++ vtable key; strip it before
     * treating the result as a table of function pointers. */
    void *live = ptrauth_strip(*(void **)(void *)device, ptrauth_key_cxx_vtable_pointer);
    unsigned index;

    if (!live || !is_kernel_pointer(live)) {
        TOUCH_LOG("hid: live vtable pointer unusable\n");
        return false;
    }
    for (index = 0u; index < TB710FU_HID_VTABLE_SLOTS; ++index) {
        const uint64_t entry = ((const uint64_t *)live)[index];
        const void *raw = ptrauth_strip((const void *)(uintptr_t)entry,
                                        ptrauth_key_function_pointer);

        if (!entry || !is_kernel_pointer(raw)) {
            TOUCH_LOG("hid: slot %u does not strip to kernel text\n", index);
            return false;
        }
        table[index] = (uint64_t)(uintptr_t)ptrauth_sign_unauthenticated(
            (void *)raw, ptrauth_key_function_pointer,
            ptrauth_blend_discriminator((void *)&table[index],
                                        tb710fu_hid_slot_diversity[index]));
    }
    /* Expose the runtime metaclass and replace the family's pure virtual
     * newReportDescriptor with the implementation for this probe. */
    install_hid_override(table, TB710FU_HID_SLOT_GET_META_CLASS, (void *)&getMeta);
    install_hid_override(table, 278, (void *)&vendor);
    install_hid_override(table, 279, (void *)&product);
    install_hid_override(table, TB710FU_HID_SLOT_NEW_REPORT_DESC, (void *)&descriptor);
    {
        void *vptr = ptrauth_sign_unauthenticated(
            (void *)table, ptrauth_key_cxx_vtable_pointer,
            ptrauth_blend_discriminator((void *)device, kMetaClassBaseDiversity));

        *(void **)(void *)device = vptr;
    }
    return true;
}

bool startHid()
{
    const OSSymbol *name = OSSymbol::withCString("IOHIDDevice");
    if (!name) return false;
    const auto *parent = OSMetaClass::getMetaClassWithName(name);
    name->release();
    IOService *resources = IOService::getResourceService();
    if (!resources || !parent || parent->getClassSize() != TB710FU_HID_INSTANCE_BYTES) return false;
    // IOHIDDevice is abstract. Call its family constructor with our runtime subclass.
    const uintptr_t slide = (uintptr_t)parent - 0xfffffff00cc24958ULL;
    if (slide & 0x3fff) return false;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return false;
    touchMeta = new (metaStorage) TouchMeta(parent);
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return false;

    void *obj = OSObject::operator new(TB710FU_HID_INSTANCE_BYTES);
    if (!obj) return false;
    memset(obj, 0, TB710FU_HID_INSTANCE_BYTES);
    using Constructor = void (*)(void *, const OSMetaClass *);
    auto construct = reinterpret_cast<Constructor>(ptrauth_sign_unauthenticated(
        (void *)(0xfffffff00ab353f0ULL + slide), ptrauth_key_function_pointer, 0));
    construct(obj, touchMeta);
    device = reinterpret_cast<IOService *>(obj);
    if (!adopt_vtable(device, table) || !device->init()) {
        device->release();
        return false;
    }
    char uuid[37];
    compute_display_container_uuid(uuid);
    device->setProperty("Product", "TB520FU Touchscreen");
    device->setProperty("Transport", "SPI");
    device->setProperty("VendorID", 0x17ef, 32);
    device->setProperty("ProductID", 1, 32);
    device->setProperty("VersionNumber", 0x100, 32);
    device->setProperty("kUSBContainerID", uuid);
    device->setProperty("displayUUID", uuid);
    device->setProperty("DisplayIntegrated", kOSBooleanTrue);
    device->setProperty("DigitizerCollectionDispatch", kOSBooleanTrue);
    device->setProperty("PrimaryUsagePage", 13, 32);
    device->setProperty("PrimaryUsage", 4, 32);
    device->setProperty("Built-In", kOSBooleanTrue);
    device->setProperty("HIDDefaultBehavior", kOSBooleanTrue);
    report = IOBufferMemoryDescriptor::withCapacity(TB520FU_HID_TOUCH_BYTES, kIODirectionNone);
    if (report && device->attach(resources)) {
        if (device->start(resources)) {
            device->registerService();
            TOUCH_LOG("finger HID ready displayUUID=%s\n", uuid);
            return true;
        }
        device->detach(resources);
    }
    if (report) report->release();
    device->release();
    return false;
}

struct Region {
    IOMemoryMap *keep;
    uintptr_t va;
};

bool map_region(uint64_t phys, uint64_t length, Region &region)
{
    IODeviceMemory *memory = IODeviceMemory::withRange((IOPhysicalAddress)phys, (IOByteCount)length);

    if (!memory) return false;
    region.keep = memory->map(kIOMapAnywhere | kIOMapInhibitCache);
    memory->release();
    region.va = region.keep ? (uintptr_t)region.keep->getVirtualAddress() : 0;
    return region.va != 0;
}

typedef IOReturn (*HidReportFunction)(::IOService *, IOMemoryDescriptor *, uint32_t, uint32_t);

IOReturn submit_report(::IOService *device, uint64_t *table, IOBufferMemoryDescriptor *report,
                       const uint8_t *bytes, unsigned length)
{
    const unsigned slot = TB710FU_HID_SLOT_HANDLE_REPORT;
    void *function;

    if (!device || !table || !report || !bytes || length == 0u) return kIOReturnBadArgument;
    report->setLength(length);
    if (report->writeBytes(0, bytes, length) != length) return kIOReturnNoSpace;
    function = ptrauth_auth_and_resign(
        (void *)(uintptr_t)table[slot], ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(&table[slot], tb710fu_hid_slot_diversity[slot]),
        ptrauth_key_function_pointer, 0);
    if (!function) return kIOReturnNotPermitted;
    return ((HidReportFunction)function)(device, report, 0u /* kIOHIDReportTypeInput */, 0u);
}

// SE4 FIFO is disabled on lapis. Only the touch worker owns GPIO 48..51.
Region gSpiPins;
constexpr unsigned stride = 0x1000;
inline void wr32(const Region &r, unsigned offset, uint32_t value)
{
    *(volatile uint32_t *)(r.va + offset) = value;
    __asm__ volatile("dmb osh" ::: "memory");
}
inline uint32_t rd32(const Region &r, unsigned offset)
{
    return *(volatile uint32_t *)(r.va + offset);
}
inline void gpio_spi_pin(unsigned pinIdx, bool high)
{
    wr32(gSpiPins, pinIdx * stride + 4u, high ? 2u : 0u);
}

inline void gpio_spi_half_period(void)
{
    uint64_t start = 0, now = 0;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(start));
    do {
        __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(now));
    } while ((now - start) < 6ull);
}

void touch_setup_pins_gpio(void)
{
    if (!gSpiPins.va) return;
    /* GPIO mode 0 bit-bang: MISO(0)=input 6mA, MOSI(1)/CLK(2)/CS(3)=output 6mA, CS idle HIGH */
    wr32(gSpiPins, 0u * stride, (2u << 6));
    gpio_spi_pin(3u, true);
    gpio_spi_pin(2u, false);
    gpio_spi_pin(1u, false);
    const uint32_t outCfg = (2u << 6) | (1u << 9);
    wr32(gSpiPins, 3u * stride, outCfg);
    wr32(gSpiPins, 2u * stride, outCfg);
    wr32(gSpiPins, 1u * stride, outCfg);
}

int gpio_spi_xfer(void *, const uint8_t *tx, uint8_t *rx, size_t len)
{
    if (!gSpiPins.va || !tx || len == 0u) return -1;
    gpio_spi_pin(3u, false);
    IODelay(1);
    for (size_t n = 0; n < len; ++n) {
        uint8_t inByte = 0u;
        const uint8_t outByte = tx[n];
        for (unsigned bit = 0; bit < 8u; ++bit) {
            gpio_spi_pin(1u, (outByte & (0x80u >> bit)) != 0u);
            gpio_spi_half_period();
            gpio_spi_pin(2u, true);
            gpio_spi_half_period();
            if (rx) {
                inByte = (uint8_t)((inByte << 1) | (rd32(gSpiPins, 4u) & 1u));
            }
            gpio_spi_pin(2u, false);
        }
        if (rx) rx[n] = inByte;
    }
    IODelay(1);
    gpio_spi_pin(3u, true);
    IODelay(1);
    return 0;
}

constexpr size_t firmwareSize = 245760;
tb520fu_nvt_chip chip;
uint8_t tx[TB520FU_NVT_BULK_WRITE_CHUNK + 1], rx[64];
const tb520fu_nvt_bus bus = {gpio_spi_xfer, [](void *, unsigned ms) { IOSleep(ms); }, nullptr};

bool loadPanel(uint8_t *firmware, bool force)
{
    tb520fu_nvt_fw_info info{};
    if (force || tb520fu_nvt_read_fw_info(&chip, chip.event_buf, &info)) {
        tb520fu_nvt_dl_diag diag{};
        int rc = tb520fu_nvt_download_firmware(&chip, firmware, firmwareSize, &diag);
        if (rc || tb520fu_nvt_read_fw_info(&chip, chip.event_buf, &info)) {
            TOUCH_LOG("firmware failed stage=%u rc=%d\n", diag.stage, rc);
            return false;
        }
    }
    TOUCH_LOG("NT36532 pid=%04x fw=%02x abs=%ux%u buf=%x\n", info.pid, info.fw_ver,
              info.abs_x_max, info.abs_y_max, chip.event_buf);
    return info.pid == 0x6081 && info.abs_x_max == 18400 && info.abs_y_max == 29440;
}

bool preparePanel(uint8_t *firmware)
{
    constexpr uintptr_t tlmm = 0x0f100000;
    if (!map_region(tlmm + 48 * stride, 4 * stride, gSpiPins)) return false;
    touch_setup_pins_gpio();
    if (tb520fu_nvt_chip_init(&chip, &bus, tx, sizeof(tx), rx, sizeof(rx))) return false;
    if (tb520fu_nvt_identify(&chip, 0) && tb520fu_nvt_identify(&chip, 1)) {
        TOUCH_LOG("NT36532 identification failed\n");
        return false;
    }
    return loadPanel(firmware, false);
}

void poll(uint8_t *firmware)
{
    touch_state previous{}, next{};
    uint8_t raw[6 * TB520FU_NVT_MAX_CONTACTS], bytes[TB520FU_HID_TOUCH_BYTES];
    unsigned failures = 0, badFrames = 0;
    uint64_t retryAfter = 0;
    for (;;) {
        IOSleep(previous.down ? 5 : 10);
        int n = tb520fu_nvt_read(&chip, chip.event_buf, raw, sizeof(raw));
        if (!n) n = touch_prepare(raw, sizeof(raw), &previous, &next, bytes);
        // Only the six-byte recovery/watchdog signatures warrant a SRAM reload.
        if (n != TB520FU_NVT_ERR_FRAME) {
            badFrames = 0;
        } else if (++badFrames >= 10) {
            uint64_t now;
            absolutetime_to_nanoseconds(mach_absolute_time(), &now);
            if (now >= retryAfter) {
                TOUCH_LOG("controller recovery marker=%02x\n", raw[0]);
                loadPanel(firmware, true);
                absolutetime_to_nanoseconds(mach_absolute_time(), &now);
                retryAfter = now + 2000000000ull;
                badFrames = 0;
            }
        }
        if (n < 0) {
            if (++failures < 5 || !previous.down) continue;
            // Bound a stuck drag when the controller stops producing valid frames.
            memset(raw, 0, sizeof(raw));
            n = touch_prepare(raw, sizeof(raw), &previous, &next, bytes);
        } else {
            failures = 0;
        }
        if (!n || !memcmp(&previous, &next, sizeof(next))) continue;
        if (submit_report(device, table, report, bytes, n) != kIOReturnSuccess) continue;
        previous = next;
    }
}

void worker(void *arg, wait_result_t)
{
    auto *firmware = static_cast<uint8_t *>(arg);
    bool ready = preparePanel(firmware);
    if (ready && startHid()) poll(firmware);
    tb710fu_a750_addon_free(firmware, firmwareSize);
    if (gSpiPins.keep) gSpiPins.keep->release();
    TOUCH_LOG("initialization failed\n");
    thread_terminate(current_thread());
}
} // namespace

extern "C" void tb520fu_touch_start(void)
{
    // kern_exec releases the addon. Extract synchronously, then upload to volatile SRAM.
    uint8_t *firmware = nullptr;
    if (tb710fu_a750_addon_extract("Touch/novatek_ts_tianma_fw.bin", firmwareSize, &firmware)) {
        TOUCH_LOG("missing Tianma firmware\n");
        return;
    }
    static const uint8_t expected[32] = {
        0xd9,0xdd,0x38,0xf8,0xb7,0xa7,0x2d,0xab,0x95,0x2e,0xab,0xd7,0x5d,0x91,0xae,0xc6,
        0x32,0x5a,0x7d,0xc9,0x1d,0xe8,0xa7,0xfb,0x1b,0x59,0x73,0xb5,0x7b,0x9b,0x82,0x8d
    };
    uint8_t digest[32];
    NativeAdrenoSha256::hash(firmware, firmwareSize, digest);
    thread_t thread;
    if (memcmp(digest, expected, sizeof(expected)) ||
        kernel_thread_start(worker, firmware, &thread) != KERN_SUCCESS) {
        tb710fu_a750_addon_free(firmware, firmwareSize);
        TOUCH_LOG("firmware verification or thread creation failed\n");
        return;
    }
    thread_deallocate(thread);
}
