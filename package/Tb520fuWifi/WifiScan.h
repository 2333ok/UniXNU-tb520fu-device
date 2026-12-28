// SPDX-License-Identifier: BSD-2-Clause-Patent
// Scan-only subset of the transport sequence in onepluspad-2pro-macos
// @c5dee36f Sm8750Wifi/WifiLink.h, adapted for a single WCN7850.
#pragma once
#include "WifiCe.h"
#include "WifiHtc.h"
#include "WifiHtt.h"

namespace LapisWifi {
struct AccessPoint {
    uint8_t bssid[6], name[32], length;
    int signal;
    unsigned freq;
    bool privacy;
};

// Pass through printable ASCII and common CJK ideographs. Escape all other
// bytes, including terminal controls, invalid UTF-8 and bidi overrides.
inline void formatSsid(const AccessPoint &b, char (&name)[129])
{
    unsigned n = 0;
    const char hex[] = "0123456789abcdef";
    for (unsigned j = 0; j < b.length; ++j) {
        const unsigned ch = b.name[j];
        if (ch >= 32 && ch < 127 && ch != '\\') name[n++] = char(ch);
        else if (j + 2 < b.length && ch >= 0xe4 && ch <= 0xe9 &&
                 (b.name[j+1] & 0xc0) == 0x80 && (b.name[j+2] & 0xc0) == 0x80 &&
                 (ch != 0xe4 || b.name[j+1] >= 0xb8)) {
            name[n++] = char(ch);
            name[n++] = char(b.name[++j]);
            name[n++] = char(b.name[++j]);
        } else {
            name[n++] = '\\';
            name[n++] = 'x';
            name[n++] = hex[ch >> 4];
            name[n++] = hex[ch & 15];
        }
    }
    name[n] = 0;
}

struct Survey {
    AccessPoint ap[64];
    unsigned count, frames, bad, full;

    // Only accept complete beacons/probe responses from a selected frequency.
    void add(const WmiMgmtRx &rx, const ChanList &channels)
    {
        const auto *p = rx.frame;
        if ((rx.status & kWmiRxStatusBad) || !p || rx.bytes < 36) { ++bad; return; }
        if ((p[0] != 0x80 && p[0] != 0x50) || (p[1] & 0x43) || (p[16] & 1)) return;
        const unsigned freq = rx.freq ? rx.freq : (rx.channel <= 13 ? 2407 + 5*rx.channel : 5000 + 5*rx.channel);
        unsigned c = 0;
        while (c < channels.count && channels.entry[c].freq != freq) ++c;
        if (c == channels.count) return;
        const uint8_t *name = nullptr;
        unsigned len = 0;
        for (unsigned i = 36; i < rx.bytes;) {
            if (rx.bytes - i < 2 || p[i+1] > rx.bytes - i - 2) { ++bad; return; }
            if (!p[i]) {
                len = p[i+1];
                if (len > 32 || name) { ++bad; return; }
                name = p+i+2;
            }
            i += p[i+1]+2;
        }
        if (!name) { ++bad; return; }
        ++frames;
        unsigned at = 0;
        while (at < count && __builtin_memcmp(ap[at].bssid, p+16, 6)) ++at;
        if (at == sizeof ap / sizeof ap[0]) { ++full; return; }
        if (at == count) ++count;
        auto &b = ap[at];
        __builtin_memcpy(b.bssid, p+16, 6);
        if (len) {
            __builtin_memcpy(b.name, name, len);
            b.length = uint8_t(len);
        }
        b.signal = rx.rssi < 0 && rx.rssi >= -127 ? rx.rssi : rx.signalDbm;
        b.freq = freq;
        b.privacy = (p[34] & 16) != 0;
    }
};

enum RadioPhase : unsigned {
    Off, Transport, Connect, Connected, Setup, Services, Initialize, AwaitReady,
    SetMode, Regulatory, Create, Channels, StartScan, Scanning, Complete, ConnectHtt, AwaitHtt, Version, AwaitVersion, RxSetup
};

struct Radio {
    void *ctx;
    const uint8_t *ownMac;
    void (*onHtt)(void *,const uint8_t *,unsigned);
    void (*onEvent)(void *,unsigned,const uint8_t *,unsigned,uint64_t);
    Ce ce;
    ChipIo io;
    Htc htc;
    HttRx htt;
    WmiServiceReady caps;
    WmiReady ready;
    RegDomain domain;
    ChanList channels;
    WmiScanRequest scan;
    Survey results;
    RadioPhase phase;
    unsigned endpoint, lastEvent, events, round, visited, lastScan, reason, modeStatus;
    uint64_t deadline, earliest;
    int error;
    bool programmed, started, extReg;

    void enter(RadioPhase p, uint64_t now, unsigned delay = 0)
    {
        phase = p;
        earliest = now + delay;
        deadline = earliest + (p == Scanning ? scan.maxScanTimeMs + 2000 : 10000);
    }

    int begin(Arena &pool, const ChipIo &ops, uint64_t now)
    {
        if (phase != Off || !cePlan(ce, pool, kCePipeMaskWithHtt) || (!htt.ptr && !htt.plan(pool))) return -60;
        io = ops;
        htcBegin(htc);
        dmaMb();
        ceProgram(ce, io, base); // iMSI vector 3, same DesignWare receiver as MHI
        programmed = true;
        for (unsigned i = 0; i < kCeHostPipeCount; ++i) cePostRx(ce, io, i);
        if (ce.posted != ce.pipes[1].rxCount + ce.pipes[2].rxCount) return -61;
        enter(Transport, now);
        return 0;
    }

    int receive(const uint8_t *data, unsigned length, uint64_t now)
    {
        auto rx = htcReceive(htc, data, length);
        if (rx.kind == kHtcBad) return -62;
        if (rx.kind == kHtcControl) {
            if (phase == Transport && rx.message == kHtcMsgReady) {
                if (!htcParseReady(htc, rx.payload, rx.length) || !htc.credits || !htc.creditSize) return -63;
                // Linux ath12k_core_start and Sm8750Wifi/WifiLink.h connect
                // HTT before WMI.
                enter(ConnectHtt, now);
            } else if (phase == AwaitHtt && rx.message == kHtcMsgConnectServiceResp) {
                HtcConnect answer{};
                if (!htcParseConnectResp(htc, rx.payload, rx.length, answer) || answer.service != kSvcHttData ||
                    !htcEndpointOpen(htc, answer, 4, 1, false, 0)) return -78;
                htt.endpoint = answer.endpoint;
                enter(Connect, now);
            } else if (phase == Connected && rx.message == kHtcMsgConnectServiceResp) {
                HtcConnect reply{};
                if (!htcParseConnectResp(htc, rx.payload, rx.length, reply) || reply.service != kSvcWmiControl ||
                    !htcEndpointOpen(htc, reply, 3, 2, true, htcAllocatable(htc.credits))) return -64;
                endpoint = reply.endpoint;
                enter(Setup, now);
            }
            return 0;
        }
        if (rx.kind == kHtcPayload && rx.endpoint == htt.endpoint && rx.length >= 4) {
            if (onHtt) onHtt(ctx,rx.payload,rx.length);
            if (phase == AwaitVersion && rx.payload[0] == 0) {
                htt.version = wmiGet(rx.payload,0);
                if (rx.payload[2] != 3) return -79;
                enter(RxSetup, now);
            }
            return 0;
        }
        if (rx.kind != kHtcPayload || rx.endpoint != endpoint || rx.length < 4) return 0;
        lastEvent = wmiEventId(rx.payload, rx.length);
        ++events;
        const auto *p = rx.payload + 4;
        const unsigned n = rx.length - 4;
        if (onEvent) onEvent(ctx,lastEvent,p,n,now);
        switch (lastEvent) {
        case kWmiEvtServiceAvailable: {
            unsigned size = 0;
            const auto *bits = wmiFind(p, n, kWmiTagArrayUint32, &size);
            // Linux ath12k_wmi_tlv_svc_avail_parse: ext2 begins at 256.
            if (bits && size >= 16 && (wmiGet(bits, 0) & (1u << (281-256)))) extReg = true;
            break;
        }
        case kWmiEvtServiceReady:
            if (phase != Services || !wmiParseServiceReady(caps, p, n)) return -65;
            if (caps.memRequests || !caps.rfChains || caps.rfChains > 8) return -66;
            enter(Initialize, now, 250); // allow extended capability events
            break;
        case kWmiEvtReady:
            if (phase != AwaitReady || !wmiParseReady(ready, p, n) || ready.status) return -67;
            enter(Version, now);
            break;
        case kWmiEvtPdevSetHwModeResp: {
            unsigned bytes = 0;
            const auto *mode = wmiFind(p, n, kWmiTagPdevSetHwModeResp, &bytes);
            if (!mode || bytes < 4) return -68;
            modeStatus = wmiGet(mode, 0);
            break;
        }
        case kWmiEvtRegChanListCc:
        case kWmiEvtRegChanListCcExt:
            if (!regParse(domain, p, n, lastEvent == kWmiEvtRegChanListCcExt) ||
                domain.status || domain.rulesDropped || !domain.ruleCount) return -69;
            if (phase == Channels || phase == StartScan) enter(Channels, now);
            break;
        case kWmiEvtMgmtRx:
            if (phase == Scanning) {
                ++htt.management;
                WmiMgmtRx mgmt{};
                if (wmiParseMgmtRx(mgmt, p, n)) results.add(mgmt, channels);
                else ++results.bad;
            }
            break;
        case kWmiEvtScan: {
            WmiScanEvent ev{};
            if (phase != Scanning || !wmiParseScanEvent(ev, p, n) || ev.scanId != scan.scanId ||
                ev.vdevId != scan.vdevId || ev.requestorId != scan.requestorId) break;
            lastScan = ev.type;
            reason = ev.reason;
            if (ev.type == kWmiScanEvStarted) started = true;
            if (ev.type == kWmiScanEvForeignChannel) ++visited;
            if (ev.type == kWmiScanEvStartFailed || ev.type == kWmiScanEvDequeued) return -70;
            if (ev.type == kWmiScanEvCompleted) {
                if (ev.reason != kWmiScanReasonCompleted) return -71;
                enter(Complete, now);
            }
            break;
        }
        }
        return 0;
    }

    unsigned build(uint8_t *dst, unsigned room)
    {
        WmiWriter w;
        switch (phase) {
        case Version:
            if (room < 8) return 0;
            wmiPut(dst,0,0);
            wmiPut(dst,1,0x20405);
            return 8;
        case RxSetup: return htt.setup(dst, room);
        case ConnectHtt: return htcBuildConnect(dst, room, kSvcHttData, 0, false);
        case Connect: return htcBuildConnect(dst, room, kSvcWmiControl, htcAllocatable(htc.credits), true);
        case Setup: return htcBuildSetupComplete(dst, room);
        case Initialize: return wmiBuildInit(w, dst, room, (1u << caps.rfChains)-1, extReg);
        case SetMode: return assocBuildSetHwMode(w, dst, room, kWmiHwModeDbs);
        case Create: {
            // A scan-only vdev must have a unicast address even when OTP is blank.
            const uint8_t local[6] = {0x02, 0x52, 0x00, 0x78, 0x50, 0x01};
            return wmiBuildVdevCreate(w, dst, room, 0, ownMac ? ownMac : wmiMacUsable(ready.mac) ? ready.mac : local,
                                      kWmiPdevIdSoc, caps.rfChains);
        }
        case Channels: return assocBuildChanList(w, dst, room, channels, false);
        case StartScan: return wmiBuildStartScan(w, dst, room, scan);
        default: return 0;
        }
    }

    int poll(uint64_t now, bool rescan)
    {
        cePoll(ce, io, [&](unsigned event, unsigned, uint8_t *buf, unsigned len, unsigned) {
            if (!error && event == kCeReceived) error = receive(buf, len, now);
            // A completed WMI command may still contain a temporal key.
            if (event == kCeSent && ownMac)
                for (unsigned i=0;i<len;++i) static_cast<volatile uint8_t *>(buf)[i]=0;
        });
        if (error) return error;
        if (ce.error) return -72;
        for (unsigned i = 0; i < kCeHostPipeCount; ++i) cePostRx(ce, io, i);
        if (phase == Complete && rescan) enter(Channels, now);
        if (phase != Complete && now >= deadline) return -73;
        if (now < earliest) return 0;
        if (phase == Regulatory && domain.seen) enter(Create, now);
        switch (phase) {
        case Channels:
            chanListBuild(channels, domain, true);
            if (!channels.count) return -74;
            break;
        case Version: case RxSetup: case ConnectHtt: case Connect: case Setup: case Initialize: case SetMode: case Create: case StartScan: break;
        default: return 0;
        }
        const unsigned ep = phase == Version || phase == RxSetup ? htt.endpoint :
                            phase == ConnectHtt || phase == Connect || phase == Setup ? 0 : endpoint;
        const int index = ceClaim(ce);
        if (index < 0) return 0;
        auto &tx = ce.tx[index];
        const unsigned size = build(tx.va + kHtcHeaderBytes, tx.bytes - kHtcHeaderBytes);
        if (!size || size > htc.ep[ep].maxMessage) { ceRelease(ce, index); return -75; }
        if (!htcTakeCredits(htc, ep, size + kHtcHeaderBytes)) { ceRelease(ce, index); return 0; }
        const unsigned total = htcPrepare(htc, ep, tx.va, size);
        if (!total || !ceSend(ce, io, htc.ep[ep].ulPipe, index, total, ep)) return -76;
        if (phase == RxSetup) {
            if (++htt.sent == 6) enter(SetMode, now, 100);
            return 0;
        }
        if (phase == Channels) {
            scan.channelCount = channels.count;
            for (unsigned j = 0; j < channels.count; ++j) scan.channels[j] = channels.entry[j].freq;
            scan.scanId = kWmiScanId | (round & 0xfff);
        }
        if (phase == StartScan) {
            ++round;
            __builtin_memset(&results, 0, sizeof results);
            started = false;
            visited = lastScan = reason = 0;
        }
        const unsigned delay = phase == SetMode ? 300 : phase == Create || phase == Channels ? 50 : 0;
        enter(RadioPhase(phase + 1), now, delay);
        return 0;
    }
};
}
