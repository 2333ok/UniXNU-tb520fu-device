// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU board hooks for upstream UniXNU/AppleKeyStoreState (NativeKeyStoreEvents.cpp).
// Adapted from UniXNU-tb710fu/package/AppleKeyStoreHooks.cpp.
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IORegistryEntry.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
volatile uint32_t tb520fu_aks_opens = 0;
volatile uint32_t tb520fu_aks_refused = 0;
volatile uint32_t tb520fu_aks_calls = 0;
volatile uint32_t tb520fu_aks_last_sel = 0;
volatile int32_t tb520fu_aks_last_rc = 0;
volatile uint32_t tb520fu_aks_unsup_calls = 0;
volatile uint32_t tb520fu_aks_last_unsup_sel = 0;

void native_keyevents_open_refused(void)
{
    __atomic_fetch_add(&tb520fu_aks_refused, 1u, __ATOMIC_RELAXED);
}

bool native_aks_state_enabled(void)
{
    unsigned v = 0;
    return PE_parse_boot_argn("aks", &v, sizeof(v)) && v == 1;
}

uint32_t native_aks_lock_state(void)
{
    uint32_t v = 0; /* 0 = unlocked (aligned with macOS 27.3 sheng PR #144 & onepluspad) */
    (void)PE_parse_boot_argn("aks-sls", &v, sizeof(v));
    return v;
}

int native_aks_ref_key_enabled(void)
{
    uint32_t v = 1;
    (void)PE_parse_boot_argn("aks-refkey", &v, sizeof(v));
    return v != 0 ? 1 : 0;
}

/* Optional hooks declared weak_import in NativeKeyStoreEvents.cpp; provide
 * strong static-kernel defaults so arm64e ld64 emits zero DYLD_CHAINED_IMPORTs. */
int native_aks_per_user_not_found(void)
{
    return 1;
}

int native_aks_soft_screen_lock(void)
{
    return 0;
}

void native_aks_call_detail(uint32_t selector, uint32_t scalar_in_count,
                            uint64_t scalar_in0, int32_t result)
{
    (void)selector;
    (void)scalar_in_count;
    (void)scalar_in0;
    (void)result;
}

void native_aks_call(uint32_t selector, int32_t result)
{
    __atomic_fetch_add(&tb520fu_aks_calls, 1u, __ATOMIC_RELAXED);
    tb520fu_aks_last_sel = selector;
    tb520fu_aks_last_rc = result;
    if (result == static_cast<int32_t>(0xe00002c7)) {
        __atomic_fetch_add(&tb520fu_aks_unsup_calls, 1u, __ATOMIC_RELAXED);
        tb520fu_aks_last_unsup_sel = selector;
    }
}

void native_aks_opened(void)
{
    __atomic_fetch_add(&tb520fu_aks_opens, 1u, __ATOMIC_RELAXED);
}

size_t native_aks_device_id(uint8_t *out, size_t capacity)
{
    if (!out || !capacity) {
        return 0;
    }
    uint64_t chip = 0;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
        if (id && id->getLength() >= sizeof(chip)) {
            memcpy(&chip, id->getBytesNoCopy(), sizeof(chip));
        }
        chosen->release();
    }
    if (!chip) {
        return 0;
    }
    size_t n = capacity < sizeof(chip) ? capacity : sizeof(chip);
    memcpy(out, &chip, n);
    return n;
}
}
