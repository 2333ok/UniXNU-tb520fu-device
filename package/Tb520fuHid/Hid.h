// SPDX-License-Identifier: BSD-2-Clause-Patent
// IOHIDDevice binding for 26C5035r, adapted from UniXNU-tb710fu@4c507c1
// package/Tb710fuInput/Tb710fuInputProbe.cpp. Each profile owns one instance,
// including its metaclass, signed vtable and report buffer. One producer per profile.
#pragma once
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <ptrauth.h>
#include "Tb710fuInputHidSlots.h"

extern kmod_info_t g_kernel_kmod_info;

template<class Profile>
class Tb520fuHid {
    inline static uint64_t table[TB710FU_HID_VTABLE_SLOTS];
    inline static IOBufferMemoryDescriptor *report;
    inline static IOService *device;
    inline static const OSMetaClass *meta;

    class HidMeta final : public OSMetaClass {
    public:
        static void *operator new(size_t, void *p) noexcept { return p; }
        HidMeta(const OSMetaClass *parent)
            : OSMetaClass(Profile::name, parent, TB710FU_HID_INSTANCE_BYTES) {}
        OSObject *alloc() const override { return nullptr; }
    };
    alignas(HidMeta) inline static unsigned char metaStorage[sizeof(HidMeta)];

    static const OSMetaClass *getMeta(const void *) { return meta; }
    static OSNumber *vendor(const void *) { return OSNumber::withNumber(0x17ef, 32); }
    static OSNumber *product(const void *) { return OSNumber::withNumber(Profile::productID, 32); }
    static IOReturn descriptor(const void *, IOMemoryDescriptor **out)
    {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(Profile::descriptor(),
            Profile::descriptorBytes(), kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    static constexpr uint16_t kMetaClassBaseDiversity = 0xcda1; // OSMetaClassBase

    static bool is_kernel_pointer(const void *pointer)
    {
        const uintptr_t value = (uintptr_t)pointer;

        /* Kernel text and data are canonical addresses above 0xfffff00000000000;
         * an authentication failure leaves a poisoned pointer outside that range. */
        return value >= (uintptr_t)0xfffff00000000000ULL && value != (uintptr_t)~0ULL;
    }
    static void install_hid_override(uint64_t *table, unsigned slot, void *function)
    {
        void *raw = ptrauth_strip(function, ptrauth_key_function_pointer);
        table[slot] = (uint64_t)(uintptr_t)ptrauth_sign_unauthenticated(
            raw, ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&table[slot], tb710fu_hid_slot_diversity[slot]));
    }

    static bool adopt_vtable()
    {
        /* The live object's vptr is signed with the C++ vtable key; strip it before
         * treating the result as a table of function pointers. */
        void *live = ptrauth_strip(*(void **)(void *)device, ptrauth_key_cxx_vtable_pointer);
        unsigned index;

        if (!live || !is_kernel_pointer(live)) {
            IOLog("TB520FU HID: live vtable pointer unusable\n");
            return false;
        }
        for (index = 0u; index < TB710FU_HID_VTABLE_SLOTS; ++index) {
            const uint64_t entry = ((const uint64_t *)live)[index];
            const void *raw = ptrauth_strip((const void *)(uintptr_t)entry,
                                            ptrauth_key_function_pointer);

            if (!entry || !is_kernel_pointer(raw)) {
                IOLog("TB520FU HID: slot %u does not strip to kernel text\n", index);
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

public:
    static bool start()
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
        meta = new (metaStorage) HidMeta(parent);
        if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return false;

        void *obj = OSObject::operator new(TB710FU_HID_INSTANCE_BYTES);
        if (!obj) return false;
        memset(obj, 0, TB710FU_HID_INSTANCE_BYTES);
        using Constructor = void (*)(void *, const OSMetaClass *);
        auto construct = reinterpret_cast<Constructor>(ptrauth_sign_unauthenticated(
            (void *)(0xfffffff00ab353f0ULL + slide), ptrauth_key_function_pointer, 0));
        construct(obj, meta);
        device = reinterpret_cast<IOService *>(obj);
        if (!adopt_vtable() || !device->init()) {
            device->release();
            return false;
        }
        Profile::configure(device);
        device->setProperty("VendorID", 0x17ef, 32);
        device->setProperty("ProductID", Profile::productID, 32);
        device->setProperty("VersionNumber", 0x100, 32);
        device->setProperty("Built-In", kOSBooleanTrue);
        device->setProperty("HIDDefaultBehavior", kOSBooleanTrue);
        report = IOBufferMemoryDescriptor::withCapacity(Profile::reportBytes, kIODirectionNone);
        if (report && device->attach(resources)) {
            if (device->start(resources)) {
                device->registerService();
                IOLog("%s: HID ready\n", Profile::name);
                return true;
            }
            device->detach(resources);
        }
        if (report) report->release();
        device->release();
        return false;
    }

    typedef IOReturn (*HidReportFunction)(::IOService *, IOMemoryDescriptor *, uint32_t, uint32_t);

    static IOReturn submit(const uint8_t *bytes, unsigned length)
    {
        const unsigned slot = TB710FU_HID_SLOT_HANDLE_REPORT;
        void *function;

        if (!device || !report || !bytes || length != Profile::reportBytes) return kIOReturnBadArgument;
        report->setLength(length);
        if (report->writeBytes(0, bytes, length) != length) return kIOReturnNoSpace;
        function = ptrauth_auth_and_resign(
            (void *)(uintptr_t)table[slot], ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&table[slot], tb710fu_hid_slot_diversity[slot]),
            ptrauth_key_function_pointer, 0);
        if (!function) return kIOReturnNotPermitted;
        return ((HidReportFunction)function)(device, report, 0u /* kIOHIDReportTypeInput */, 0u);
    }
};
