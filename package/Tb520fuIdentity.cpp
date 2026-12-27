// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU persistent synthetic hardware identity publisher for macOS 27.3.
// Derives deterministic non-Apple serial-number, mlb-serial-number, UDID v2,
// and NVRAM MLB/ROM (matching en0 MAC) from /chosen/unique-chip-id without
// ever mutating ECID or embedding per-unit identifiers in source control.
#include "Tb520fuIdentity.h"

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IONVRAM.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IORegistryEntry.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>

extern "C" {
void tb520fu_wifi_mac(uint8_t *mac);

volatile uint32_t tb520fu_id_ready = 0;
volatile uint32_t tb520fu_id_nvram_chrp_ok = 0;
volatile uint32_t tb520fu_id_nvram_live_ok = 0;
volatile uint32_t tb520fu_id_fallback_hits = 0;
char tb520fu_id_serial[TB520FU_SERIAL_LEN + 1u] = {};
char tb520fu_id_mlb[TB520FU_MLB_LEN + 1u] = {};
char tb520fu_id_udid[TB520FU_UDID_LEN + 1u] = {};
uint8_t tb520fu_id_rom[TB520FU_ROM_LEN] = {};
}

namespace {

OSData *gSerialData = nullptr;
OSData *gMlbData = nullptr;
OSData *gUdidData = nullptr;
OSData *gWifiMacData = nullptr;
IORegistryEntry *gDtRoot = nullptr;
IORegistryEntry *gDtChosen = nullptr;

void sha256DomainEcid(const char *domain, uint64_t ecid, uint8_t digest[SHA256_DIGEST_LENGTH])
{
    uint8_t ecidLe[8];
    for (unsigned i = 0; i < 8u; ++i) {
        ecidLe[i] = static_cast<uint8_t>(ecid >> (8u * i));
    }
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, domain, strlen(domain));
    SHA256_Update(&ctx, ecidLe, sizeof(ecidLe));
    SHA256_Final(digest, &ctx);
}

void ensureIdentityDerived()
{
    if (__atomic_load_n(&tb520fu_id_ready, __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    uint64_t ecid = 0;
    uint32_t chipId = 0x6050u;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        if (OSData *d = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"))) {
            if (d->getLength() >= sizeof(ecid)) {
                memcpy(&ecid, d->getBytesNoCopy(), sizeof(ecid));
            }
        }
        if (OSData *c = OSDynamicCast(OSData, chosen->getProperty("chip-id"))) {
            if (c->getLength() >= sizeof(chipId)) {
                memcpy(&chipId, c->getBytesNoCopy(), sizeof(chipId));
            }
        }
        chosen->release();
    }
    if (ecid == 0) {
        return;
    }

    uint8_t sDigest[SHA256_DIGEST_LENGTH] = {};
    uint8_t mDigest[SHA256_DIGEST_LENGTH] = {};
    sha256DomainEcid("TB520FU-IDENTITY-SERIAL-v1", ecid, sDigest);
    sha256DomainEcid("TB520FU-IDENTITY-MLB-v1", ecid, mDigest);
    tb520fu_id_format_token(sDigest, tb520fu_id_serial, TB520FU_SERIAL_LEN);
    tb520fu_id_format_token(mDigest, tb520fu_id_mlb, TB520FU_MLB_LEN);
    tb520fu_id_format_udid(chipId, ecid, tb520fu_id_udid);
    tb520fu_wifi_mac(tb520fu_id_rom);

    if (!gSerialData) {
        gSerialData = OSData::withBytes(tb520fu_id_serial, TB520FU_SERIAL_LEN + 1u);
    }
    if (!gMlbData) {
        gMlbData = OSData::withBytes(tb520fu_id_mlb, TB520FU_MLB_LEN + 1u);
    }
    if (!gUdidData) {
        gUdidData = OSData::withBytes(tb520fu_id_udid, TB520FU_UDID_LEN + 1u);
    }
    if (!gWifiMacData) {
        gWifiMacData = OSData::withBytes(tb520fu_id_rom, TB520FU_ROM_LEN);
    }
    __atomic_store_n(&tb520fu_id_ready, 1u, __ATOMIC_RELEASE);
}

} // namespace

extern "C" void tb520fu_identity_init(void)
{
    ensureIdentityDerived();
    if (__atomic_load_n(&tb520fu_id_ready, __ATOMIC_ACQUIRE) == 0u) {
        printf("TB520FU Identity: /chosen/unique-chip-id missing, skipping identity publish\n");
        return;
    }

    IORegistryEntry *dtRoot = IORegistryEntry::fromPath("/", gIODTPlane);
    IORegistryEntry *dtChosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    IOPlatformExpert *platform = IOService::getPlatform();
    IORegistryEntry *peDevice = platform ? platform->getProvider() : nullptr;

    /* Populate real IORegistry property tables BEFORE arming gDtRoot/gDtChosen
     * fallback pointers (otherwise getProperty() triggers unixnu_dt_property_fallback()
     * and thinks the properties are already stored, leaving userspace IORegistry empty). */
    auto stampRoot = [](IORegistryEntry *entry) {
        if (!entry) return;
        if (gSerialData) {
            entry->setProperty("serial-number", gSerialData);
        }
        if (gMlbData) {
            entry->setProperty("mlb-serial-number", gMlbData);
        }
        if (OSString *s = OSString::withCString(tb520fu_id_serial)) {
            entry->setProperty(kIOPlatformSerialNumberKey, s);
            s->release();
        }
    };
    stampRoot(dtRoot);
    if (peDevice && peDevice != dtRoot) {
        stampRoot(peDevice);
    }
    if (dtChosen) {
        if (gUdidData) {
            dtChosen->setProperty("unique-device-id", gUdidData);
            dtChosen->setProperty("unique-device-id-string", gUdidData);
        }
        if (gWifiMacData) {
            dtChosen->setProperty("mac-address-wifi0", gWifiMacData);
        }
    }

    __atomic_store_n(&gDtRoot, dtRoot, __ATOMIC_RELEASE);
    __atomic_store_n(&gDtChosen, dtChosen, __ATOMIC_RELEASE);

    printf("TB520FU Identity: serial=%s mlb=%s udid=%s rom=%02x:%02x:%02x:%02x:%02x:%02x\n",
           tb520fu_id_serial, tb520fu_id_mlb, tb520fu_id_udid,
           tb520fu_id_rom[0], tb520fu_id_rom[1], tb520fu_id_rom[2],
           tb520fu_id_rom[3], tb520fu_id_rom[4], tb520fu_id_rom[5]);
}

extern "C" bool tb520fu_identity_seed_chrp(uint8_t *buf, size_t size)
{
    ensureIdentityDerived();
    if (__atomic_load_n(&tb520fu_id_ready, __ATOMIC_ACQUIRE) == 0u || !buf || size < 64u) {
        return false;
    }
    const bool mlbOk = tb520fu_chrp_nvram_set_var(
        buf, size, TB520FU_NVRAM_MLB_KEY,
        reinterpret_cast<const uint8_t *>(tb520fu_id_mlb), TB520FU_MLB_LEN);
    const bool romOk = tb520fu_chrp_nvram_set_var(
        buf, size, TB520FU_NVRAM_ROM_KEY,
        tb520fu_id_rom, TB520FU_ROM_LEN);
    if (mlbOk && romOk) {
        __atomic_store_n(&tb520fu_id_nvram_chrp_ok, 1u, __ATOMIC_RELEASE);
    }
    return mlbOk && romOk;
}

extern "C" void tb520fu_identity_seed_nvram_object(void *iodtnvram_obj)
{
    ensureIdentityDerived();
    IODTNVRAM *nvram = static_cast<IODTNVRAM *>(iodtnvram_obj);
    if (__atomic_load_n(&tb520fu_id_ready, __ATOMIC_ACQUIRE) == 0u || !nvram) {
        return;
    }
    const OSSymbol *mlbSym = OSSymbol::withCString(TB520FU_NVRAM_MLB_KEY);
    const OSSymbol *romSym = OSSymbol::withCString(TB520FU_NVRAM_ROM_KEY);
    OSData *mlbData = OSData::withBytes(tb520fu_id_mlb, TB520FU_MLB_LEN);
    OSData *romData = OSData::withBytes(tb520fu_id_rom, TB520FU_ROM_LEN);
    bool mlbOk = false;
    bool romOk = false;
    if (mlbSym && mlbData) {
        mlbOk = nvram->setProperty(mlbSym, mlbData);
    }
    if (romSym && romData) {
        romOk = nvram->setProperty(romSym, romData);
    }
    if (mlbOk && romOk) {
        __atomic_store_n(&tb520fu_id_nvram_live_ok, 1u, __ATOMIC_RELEASE);
        (void)nvram->sync();
    }
    if (mlbData) mlbData->release();
    if (romData) romData->release();
    if (mlbSym) mlbSym->release();
    if (romSym) romSym->release();
    printf("TB520FU Identity: live NVRAM seed mlb=%u rom=%u\n", mlbOk ? 1u : 0u, romOk ? 1u : 0u);
}

/*
 * Strong override for upstream iokit-dt-property-miss-report.patch weak hook.
 * Returns borrowed OSData objects for root serial-number / mlb-serial-number
 * and /chosen unique-device-id if a caller queries them via by-name lookup.
 */
extern "C" OSObject *
unixnu_dt_property_fallback(const IORegistryEntry *entry, const char *key, const void *caller)
{
    (void)caller;
    if (!entry || !key || __atomic_load_n(&tb520fu_id_ready, __ATOMIC_ACQUIRE) == 0u) {
        return nullptr;
    }
    IORegistryEntry *dtRoot = __atomic_load_n(&gDtRoot, __ATOMIC_ACQUIRE);
    IORegistryEntry *dtChosen = __atomic_load_n(&gDtChosen, __ATOMIC_ACQUIRE);
    if ((dtRoot && entry == dtRoot) || OSDynamicCast(IOPlatformExpertDevice, entry)) {
        if (strcmp(key, "serial-number") == 0 && gSerialData) {
            __atomic_fetch_add(&tb520fu_id_fallback_hits, 1u, __ATOMIC_RELAXED);
            return gSerialData;
        }
        if (strcmp(key, "mlb-serial-number") == 0 && gMlbData) {
            __atomic_fetch_add(&tb520fu_id_fallback_hits, 1u, __ATOMIC_RELAXED);
            return gMlbData;
        }
    }
    if (dtChosen && entry == dtChosen) {
        if ((strcmp(key, "unique-device-id") == 0 || strcmp(key, "unique-device-id-string") == 0) && gUdidData) {
            __atomic_fetch_add(&tb520fu_id_fallback_hits, 1u, __ATOMIC_RELAXED);
            return gUdidData;
        }
        if (strcmp(key, "mac-address-wifi0") == 0 && gWifiMacData) {
            __atomic_fetch_add(&tb520fu_id_fallback_hits, 1u, __ATOMIC_RELAXED);
            return gWifiMacData;
        }
    }
    return nullptr;
}
