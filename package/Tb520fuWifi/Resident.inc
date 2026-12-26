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

// Single writer. CDC must never block the worker or follow live DMA pointers.
uint32_t generation;
char statusLine[1280];

void snapshot(int rc, uint64_t now)
{
    const auto &s = service;
    const auto &p = s.link;
    char line[sizeof statusLine] = {};
    snprintf(line, sizeof line,
        "TB520FU WiFi: resident ms=%llu rc=%d step=%u ee=%u state=%u msi=%x/%u fsr=%x "
        "ch=%u/%u posted=%u events=%u ack=%u tx=%u/%u rx=%u drop=%u code=%x "
        "\nTB520FU WiFi: hello=%u services=%u peer=%x/%x resume=%u pending=%x txn=%u qmi=%u/%u ind=%u ignored=%u "
        "result=%x/%x regions=%u used=%x chip=%x board=%x version=%x"
        "\nTB520FU WiFi: radio=%u ce=%u/%u/%u drop=%u htc=%u ep=%u credits=%d wmi=%u last=%x mode=%x "
        "rules=%u chan=%u scan=%u start=%u visits=%u ev=%x reason=%u frames=%u aps=%u bad=%u htt=%x rings=%u refill=%u mgmt=%u",
        (unsigned long long)now, rc, unsigned(s.step), mhi.ee, mhi.state, seen, messages, fsr,
        p.started[0], p.started[1], ipcrOutstanding(p.in), s.events, s.ctx.acks,
        p.sent, p.txDone, p.received, p.dropped, p.lastCode, s.router.hello_sent,
        s.router.remote_count, s.node, s.port, s.router.resumes_sent, s.pending, s.transaction,
        s.requests, s.replies, s.indications, s.ignored, s.resultCode, s.errorCode,
        s.count, s.pool.next, s.chip, s.boardId, s.version,
        unsigned(radio.phase), radio.ce.sent, radio.ce.completions, radio.ce.received, radio.ce.dropped,
        radio.htc.ready, radio.endpoint, radio.htc.ep[radio.endpoint].credits, radio.events,
        radio.lastEvent, radio.modeStatus, radio.domain.ruleCount, radio.channels.count, radio.round,
        radio.started, radio.visited, radio.lastScan, radio.reason, radio.results.frames,
        radio.results.count, radio.results.bad, radio.htt.version, radio.htt.sent,
        radio.htt.ptr ? radio.htt.ptr[1] : 0, radio.htt.management);
    if (stationMode) {
        const auto &t=station.sta;
        const auto &d=station.dp.st;
        const auto n=__builtin_strlen(line);
        snprintf(line+n,sizeof line-n,"\nTB520FU WiFi: sta=%d err=%d/%d fault=%d aps=%u filters=%u auth=%u assoc=%u ack=%u peer=%u/%u rx=%u/%u/%u bad=%u/%u/%u accept=%u/%u tx=%u/%u",
            t.step,t.error,t.failedStep,station.fault,station.list.count,station.filters,t.authStatus,t.assocStatus,
            t.txAcked,t.peerId,station.rx.peerEvents,d.rxEntries,d.rxFrames,d.rxEapol,d.rxNotDone,d.rxBadCookie,
            d.rxErrors,station.received,station.rejected,d.txFrames,d.txCompletions);
        auto used=__builtin_strlen(line);
        snprintf(line+used,sizeof line-used,"\nTB520FU WiFi: keys=%u/%u link=%u en0=%u/%u ack=%u/%u release=%u/%u bad=%u inputErrors=%u disconnect=%u/%u",
                 unsigned(station.keys.phase),station.keys.reason,station.link,station.delivered,station.skipped,
                 d.txAcked,d.txNotAcked,d.txFwReleased,d.txOtherRelease,d.txBadCookie,
                 station.inputErrors,t.disconnect,t.disconnectReason);
    }
    __atomic_add_fetch(&generation, 1, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < sizeof line; ++i) __atomic_store_n(statusLine+i, line[i], __ATOMIC_RELAXED);
    __atomic_add_fetch(&generation, 1, __ATOMIC_SEQ_CST);
}

bool report()
{
    char line[sizeof statusLine];
    for (unsigned tries = 0; tries < 3; ++tries) {
        const unsigned seq = __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
        if (!seq) return false;
        if (seq & 1) continue;
        for (unsigned i = 0; i < sizeof line; ++i) line[i] = __atomic_load_n(statusLine+i, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (seq != __atomic_load_n(&generation, __ATOMIC_RELAXED)) continue;
        // CDC truncates a single printf at 255 bytes.
        char *start = line;
        for (char *p = line; *p; ++p) {
            if (*p != 10) continue;
            *p = 0;
            printf("%s\n", start);
            start = p + 1;
        }
        printf("%s\n", start);
        return true;
    }
    return false;
}

int serve()
{
    releaseImages();
    service.subsystem = cfg(0x2c); // Type 0 PCI subsystem vendor and device.
    IOLog("TB520FU WiFi: subsystem=%08x bdf=d4f92e9f\n", service.subsystem);
    int rc = service.start(mhi.io, nowMs());
    unsigned last = 0;
    uint64_t next = 0;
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
        const auto previous = radio.phase;
        if (!rc && service.step == Online) rc = radioTick(now);
        if (rc || previous != radio.phase || last != service.step || now >= next) {
            if (last != Respond && service.step == Respond) {
                IOLog("TB520FU WiFi: demand phy=%x host=1 regions=%u links=%u\n", service.phyDemand, service.count, service.radios);
                for (unsigned i = 0; i < service.count; ++i) {
                    const auto &r = service.regions[i];
                    IOLog("TB520FU WiFi: mem[%u] type=%x size=%x iova=%llx\n",
                          i, r.type, r.size, (unsigned long long)r.address);
                }
            }
            snapshot(rc, now);
            next = now + 1000;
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
