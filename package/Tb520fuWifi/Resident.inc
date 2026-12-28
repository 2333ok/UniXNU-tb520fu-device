// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included in namespace boot. Only the Wi-Fi worker owns the live rings.
void releaseBlob(uint8_t *&blob, unsigned size)
{
    if (blob) tb710fu_a750_addon_free(blob, size);
    blob = nullptr;
}

void releaseImages()
{
    releaseBlob(firmware, imageBytes);
    releaseBlob(service.m3, m3Bytes);
}

void releaseBoard()
{
    releaseBlob(service.board, boardBytes);
    releaseBlob(service.regdb, regdbBytes);
}

uint64_t nowMs()
{
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}

#include "ScanReport.inc"

int serve()
{
    releaseImages();
    service.subsystem = cfg(0x2c); // Type 0 PCI subsystem vendor and device.
    IOLog("TB520FU WiFi: subsystem=%08x bdf=d4f92e9f\n", service.subsystem);
    int rc = service.start(mhi.io, nowMs());
    unsigned last = 0;
    for (;;) {
        const uint64_t now = nowMs();
        fsr = regRead(smmu, route.cb + 0x58);
        if (!rc && ((fsr & faultMask) || !pollMsi())) rc = -51;
        if (!rc) {
            const unsigned status = readMhi(nullptr, TB520FU_WIFI_MHI_STATUS);
            mhi.state = (status >> TB520FU_WIFI_MHI_STATE_SHIFT) & 255;
            if ((status & TB520FU_WIFI_MHI_STATUS_SYSERR) || mhi.state == TB520FU_WIFI_MHI_STATE_SYSERR ||
                tb520fu_wifi_mhi_ee(&mhi) == TB520FU_WIFI_EE_RDDM || mhi.ee == UINT32_MAX) rc = -52;
        }
        if (!rc) rc = service.poll(now);
        if (!rc && service.step == Online) rc = radioTick(now);
        if (rc || last != service.step) {
            if (last != Respond && service.step == Respond) {
                IOLog("TB520FU WiFi: demand phy=%x host=1 regions=%u links=%u\n", service.phyDemand, service.count, service.radios);
                for (unsigned i = 0; i < service.count; ++i) {
                    const auto &r = service.regions[i];
                    IOLog("TB520FU WiFi: mem[%u] type=%x size=%x iova=%llx\n",
                          i, r.type, r.size, (unsigned long long)r.address);
                }
            }
            if (rc || last != service.step) IOLog("TB520FU WiFi: step=%u rc=%d\n", unsigned(service.step), rc);
            if (rc) {
                if (stationMode) station.stopPort(6);
                __atomic_store_n(&scanState, 0, __ATOMIC_RELEASE);
                if (radio.programmed && rc != -51 && rc != -52 && !ceFault) ceStop(radio.ce, radio.io);
                return rc;
            }
            if (last < Ready && service.step >= Ready) releaseBoard();
            last = service.step;
        }
        IOSleep(last == Ready || (radio.phase == Complete && !station.active) ? 10 : 1);
    }
}
