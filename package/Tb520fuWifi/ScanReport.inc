// SPDX-License-Identifier: BSD-2-Clause-Patent
// Worker publishes one immutable scan at a time. CDC only queues a rescan;
// neither side waits on the other or holds a lock while printing.
Radio radio{};
bool ceFault;
unsigned scanState; // 0 unavailable/in progress, 1 complete, 2 queued
unsigned completedRound;
Survey published;

uint32_t readCe(void *, uint32_t addr)
{
    if (ceFault || addr < kUnitCe0Src || addr >= kUnitCe0Src + 5*kCeUnitStride || (addr & 3)) {
        ceFault = true;
        return UINT32_MAX;
    }
    const auto value = chipRead(bar, addr);
    if (value == UINT32_MAX) ceFault = true;
    return value;
}

void writeCe(void *, uint32_t addr, uint32_t value)
{
    if (ceFault || addr < kUnitCe0Src || addr >= kUnitCe0Src + 5*kCeUnitStride || (addr & 3)) {
        ceFault = true;
        return;
    }
    const auto off = chipOffset(bar, addr);
    if (off == UINT32_MAX) { ceFault = true; return; }
    regWrite(bar, off, value);
    ioBarrier();
}

int radioTick(uint64_t now)
{
    const auto old = radio.phase;
    int rc = 0;
    if (old == Off) rc = radio.begin(service.pool, {nullptr, readCe, writeCe}, now);
    else {
        unsigned queued = 2;
        const bool again = old == Complete && __atomic_compare_exchange_n(&scanState, &queued, 0, false,
                                                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        rc = radio.poll(now, again);
    }
    if (ceFault) rc = -77;
    if (rc || old != radio.phase)
        IOLog("TB520FU WiFi: radio=%u rc=%d event=%x channels=%u aps=%u\n",
              unsigned(radio.phase), rc, radio.lastEvent, radio.channels.count, radio.results.count);
    if (!rc && old != Complete && radio.phase == Complete) {
        published = radio.results;
        completedRound = radio.round;
        __atomic_store_n(&scanState, 1, __ATOMIC_RELEASE);
    }
    return rc;
}

// CDC has a single command consumer. The worker cannot overwrite the last
// complete survey until this consumer queues another scan.
void scanCommand(const char *arg)
{
    if (!__builtin_strcmp(arg, "scan")) {
        unsigned done = 1;
        const bool queued = __atomic_compare_exchange_n(&scanState, &done, 2, false,
                                                         __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        printf("TB520FU WiFi: passive scan %s\n", queued ? "queued" : "busy or unavailable");
        return;
    }
    if (__builtin_strcmp(arg, "results")) {
        printf("usage: wifi [scan|results]\n");
        return;
    }
    if (__atomic_load_n(&scanState, __ATOMIC_ACQUIRE) != 1) {
        printf("TB520FU WiFi: no completed scan\n");
        return;
    }
    printf("TB520FU WiFi: scan=%u aps=%u frames=%u bad=%u full=%u\n", completedRound,
           published.count, published.frames, published.bad, published.full);
    for (unsigned i = 0; i < published.count; ++i) {
        const auto &b = published.ap[i];
        // SSIDs are arbitrary bytes. Escape control sequences and embedded NULs.
        char name[129];
        formatSsid(b, name);
        printf("AP %u %uMHz %ddBm privacy=%u ssid=%s\n", i+1, b.freq, b.signal,
               b.privacy, b.length ? name : "<hidden>");
    }
}
