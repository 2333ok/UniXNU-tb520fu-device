// SPDX-License-Identifier: BSD-2-Clause-Patent
// Transport and WLFW sequencing adapted from onepluspad-2pro-macos@c5dee36f
// Sm8750Wifi.cpp / WifiWlfw.h. WCN7850 protocol fields checked against
// Linux v6.16 drivers/net/wireless/ath/ath12k/{qmi.c,qmi.h,hw.c}.
#pragma once
#include "WifiChannels.h"
#include "WifiQmi.h"
#include "WifiRadioDefs.h"

namespace LapisWifi {
constexpr uint32_t clientPort = 0x4000, serviceId = 0x45, instanceWord = 0x101;
constexpr uint32_t boardBytes = 88760, regdbBytes = 24310, m3Bytes = 299660;
constexpr uint32_t chunk = 6144;
enum Step : unsigned {
    StartOut = 1, StartIn, Discover, Phy, Register, Host, WaitMemory,
    Respond, WaitMemoryReady, Cap, Regdb, Board, M3, WaitReady, Ready, WlanIni, WlanConfig, WlanMode, Online
};
struct Region { uint32_t size, type; uint64_t address; };

// One owner, one transaction at a time. No allocations after the arena is wired.
struct Service {
    Ipcr link;
    MhiIo io;
    MhiContexts ctx;
    Arena pool;
    QcomQrtr router;
    uint8_t *board, *regdb, *m3;
    uint64_t m3Bus, deadline, helloAt;
    Region regions[52];
    uint32_t subsystem;
    uint32_t count, node, port, boardId, chip, version, offset, events, requests, replies, indications, ignored;
    uint16_t transaction, pending, resultCode, errorCode;
    Step step;
    int failure;
    bool memoryReady, fwReady;
    uint8_t phyDemand, radios;
    bool scanning;

    bool plan(uint8_t *data, uint32_t size, const Tb520fuWifiMhiPlan &p)
    {
        if (!data || size < bytes || !board || !regdb || !m3) return false;
        // Keep the full AMSS image (including pageable code) untouched.
        pool = {data, 0x600000, size};
        static_assert(image + imageBytes <= 0x600000, "AMSS overlaps IPCR");
        ctx.va = data + contexts;
        ctx.bus = base + contexts;
        ctx.commandBus = p.cmd_base;
        ctx.evOff = p.ev_off;
        ctx.cmdOff = p.cmd_off;
        for (unsigned n = 0; n < 2; ++n) {
            ctx.eventBus[n] = ctx.acked[n] = p.ev_base[n];
            ctx.eventBytes[n] = p.ev_bytes[n];
            ctx.eventVa[n] = data + (p.ev_base[n] - base);
        }
        if (!ipcrPlan(link, pool, ctx)) return false;
        uint8_t *dst = arenaAlloc(pool, m3Bytes, &m3Bus);
        if (!dst) return false;
        __builtin_memcpy(dst, m3, m3Bytes);
        return true;
    }

    static int send(void *arg, const uint8_t *packet, uint32_t length)
    {
        auto &s = *static_cast<Service *>(arg);
        for (unsigned i = 0; i < kIpcrOutBuffers; ++i)
            if (packet == s.link.tx[i].va) return ipcrSubmitTx(s.link, s.io, i, length) ? 0 : -1;
        if (length > kIpcrBufferBytes) return -1;
        const int i = ipcrClaimTx(s.link);
        if (i < 0) return -1;
        __builtin_memcpy(s.link.tx[i].va, packet, length);
        return ipcrSubmitTx(s.link, s.io, i, length) ? 0 : -1;
    }

    bool memory(const QmiMessage &m)
    {
        auto r = qmiTlvReader(m, 1);
        const unsigned n = qmiTake(r, 1);
        if (!n || n > 52 || count) return false;
        Arena candidate = pool;
        for (unsigned i = 0; i < n; ++i) {
            Region &part = regions[i];
            part.size = (uint32_t)qmiTake(r, 4);
            part.type = (uint32_t)qmiTake(r, 4);
            const unsigned configs = qmiTake(r, 1);
            if (r.bad || configs > 2 || configs * 13 > r.size - r.used) return false;
            r.used += configs * 13;
            // Unsupported regions receive address zero. Never accept a device-supplied PA.
            part.address = 0;
            switch (part.type) {
            case 1: case 3: case 4: case 8: case 9:
                if (!arenaAlloc(candidate, part.size, &part.address)) return false;
                break;
            }
        }
        if (r.used != r.size) return false;
        pool = candidate;
        count = n;
        return true;
    }

    static void receive(void *arg, QcomQrtr *, uint32_t, uint32_t from, uint32_t source,
                        const uint8_t *data, uint32_t length)
    {
        auto &s = *static_cast<Service *>(arg);
        if (s.failure || !s.port || from != s.node || source != s.port) { ++s.ignored; return; }
        QmiMessage m;
        if (!qmiParse(data, length, m)) { s.failure = -48; return; }
        if (m.type == kQmiIndication) {
            ++s.indications;
            // An indication can precede the acknowledgement of the triggering request.
            if (m.message == 0x35 && (s.step == Host || s.step == WaitMemory)) {
                if (!s.memory(m)) s.failure = -49;
            } else if (m.message == 0x37 && (s.step == Respond || s.step == WaitMemoryReady)) {
                s.memoryReady = true;
            } else if (m.message == 0x38 && (s.step == M3 || s.step == WaitReady)) {
                s.fwReady = true;
            } else ++s.ignored;
            return;
        }
        if (!s.pending || m.type != kQmiResponse || m.transaction != s.transaction || m.message != s.pending) {
            ++s.ignored;
            return;
        }
        if (!qmiResult(m, &s.resultCode, &s.errorCode) || s.resultCode) { s.failure = -50; return; }
        s.pending = 0;
        ++s.replies;
        if (s.step == Phy) {
            auto phys = qmiTlvReader(m, 0x10);
            // Linux ath12k hw.c uses def_num_link=2 for WCN7850 without num_phy.
            s.radios = phys.bad ? 2 : phys.size == 1 ? uint8_t(qmiTake(phys, 1)) : 0;
            auto demand = qmiTlvReader(m, 0x17);
            s.phyDemand = demand.size == 1 ? uint8_t(qmiTake(demand, 1)) : 0xff;
        }
        if (s.step == Cap) {
            auto chipInfo = qmiTlvReader(m, 0x10);
            auto boardInfo = qmiTlvReader(m, 0x11);
            auto fw = qmiTlvReader(m, 0x13);
            s.chip = (uint32_t)qmiTake(chipInfo, 4);
            s.boardId = boardInfo.bad ? 0xff : (uint32_t)qmiTake(boardInfo, 4);
            s.version = (uint32_t)qmiTake(fw, 4);
            // Only test the paired PCI BDF on the tuple documented for this image.
            if (s.subsystem != 0x110717cb || s.chip != 2 || s.boardId != 0xff || s.version != 0x1103006c) {
                s.failure = -53;
                return;
            }
        }
        if (s.step == Regdb || s.step == Board) {
            const unsigned left = (s.step == Board ? boardBytes : regdbBytes) - s.offset;
            if (left > chunk) { s.offset += chunk; return; }
            s.offset = 0;
        }
        s.step = Step(s.step + 1);
    }

    bool request()
    {
        uint16_t id;
        switch (step) {
        case Phy: id = 0x57; break;
        case Register: id = 0x20; break;
        case Host: id = 0x34; break;
        case Respond: id = 0x36; break;
        case Cap: id = 0x24; break;
        case Regdb: case Board: id = 0x25; break;
        case WlanIni: id = 0x2f; break;
        case WlanConfig: id = 0x23; break;
        case WlanMode: id = 0x22; break;
        case M3: id = 0x3c; break;
        default: return true;
        }
        int slot = ipcrClaimTx(link);
        if (slot < 0) return true; // Await the TX completion or the step deadline.
        auto &tx = link.tx[slot];
        QmiWriter w;
        qmiBegin(w, tx.va + QCOM_QRTR_HEADER, tx.bytes - QCOM_QRTR_HEADER, kQmiRequest, ++transaction, id);
        switch (step) {
        case Register:
            qmiU8(w, 0x10, 1);
            qmiU32(w, 0x15, 0x4b4e454c);
            qmiU8(w, 0x16, 1);
            qmiU8(w, 0x17, 1);
            qmiU8(w, 0x18, 1);
            qmiU8(w, 0x1b, 1);
            break;
        case Host:
            qmiU32(w, 0x10, 1);
            qmiU8(w, 0x13, 0x0e);
            qmiU8(w, 0x14, 1);
            qmiU8(w, 0x16, 1);
            qmiU8(w, 0x17, 1);
            qmiU8(w, 0x1a, 0);
            qmiU8(w, 0x1c, 0);
            // Ath12kWifi/tools/prepare.sh @4c507c1: WCN7850 needs a peer
            // budget even for one radio. Linux v6.16 qmi.c uses 3 fixed slots.
            if (scanning && (radios == 1 || radios == 2)) {
                qmiU8(w, 0x21, 1);
                qmiTlvBegin(w, 0x22); qmiLe(w, 0, 2); qmiTlvEnd(w);
                qmiU8(w, 0x23, 0);
                qmiTlvBegin(w, 0x24); qmiLe(w, 32, 2); qmiTlvEnd(w);
                qmiU8(w, 0x25, 1);
                // chip_id, num_local_links, hw_link_id[2], valid_mlo_link_id[2].
                const uint8_t second = radios == 2;
                const uint8_t chips[18] = {0, radios, 0, second, 1, second};
                qmiBytes(w, 0x26, chips, sizeof chips, 0);
            }
            qmiU64(w, 0x27, 0x18); // QDSS config absent, no PERST pull
            // UniXNU-tb710fu@4c507c1 drivers/Ath12kWifi/tools/prepare.sh
            // advertises host support even when the optional PHY TLV is absent.
            qmiU8(w, 0x33, 1);
            break;
        case Respond:
            qmiTlvBegin(w, 1);
            qmiLe(w, count, 1);
            for (unsigned i = 0; i < count; ++i) {
                qmiLe(w, regions[i].address, 8);
                qmiLe(w, regions[i].size, 4);
                qmiLe(w, regions[i].type, 4);
                qmiLe(w, 0, 1);
            }
            qmiTlvEnd(w);
            break;
        case Regdb: case Board: {
            const uint32_t left = (step == Board ? boardBytes : regdbBytes) - offset;
            qmiU8(w, 1, 1);
            qmiU32(w, 0x10, boardId);
            qmiU32(w, 0x11, left);
            qmiU32(w, 0x12, offset / chunk);
            qmiBytes(w, 0x13, (step == Board ? board : regdb) + offset, left > chunk ? chunk : left, 2);
            qmiU8(w, 0x14, left <= chunk);
            qmiU8(w, 0x15, step == Board ? 1 : 4);
            break;
        }
        // Sm8750Wifi/WifiWlfw.h wlfwBuildCfg. Direct ring doorbells,
        // no shadow register table or host-side packet datapath yet.
        case WlanIni:
            qmiU8(w, 0x10, 1);
            break;
        case WlanConfig:
            qmiBytes(w, 0x10, "WIN", 3, 0);
            qmiTlvBegin(w, 0x11);
            qmiLe(w, kCePipeCount, 1);
            for (const auto &p : kCePipes) {
                qmiLe(w, p.pipe, 4);
                qmiLe(w, p.dir, 4);
                qmiLe(w, p.entries, 4);
                qmiLe(w, p.bytesMax, 4);
                qmiLe(w, p.flags, 4);
            }
            qmiTlvEnd(w);
            qmiTlvBegin(w, 0x12);
            qmiLe(w, kCeServiceCount, 1);
            for (const auto &p : kCeServices) {
                qmiLe(w, p.service, 4);
                qmiLe(w, p.dir, 4);
                qmiLe(w, p.pipe, 4);
            }
            qmiTlvEnd(w);
            break;
        case WlanMode:
            qmiU32(w, 1, 0);
            qmiU8(w, 0x10, 0);
            break;
        case M3:
            qmiU64(w, 1, m3Bus);
            qmiU32(w, 2, m3Bytes);
            break;
        default: break;
        }
        const unsigned len = qmiEnd(w);
        if (!len || lapis_wifi_qrtr_send_buffer(&router, tx.va, tx.bytes, clientPort, node, port, len)) {
            ipcrReleaseTx(link, slot);
            return false;
        }
        pending = id;
        ++requests;
        return true;
    }

    int start(const MhiIo &ops, uint64_t now)
    {
        io = ops;
        lapis_wifi_qrtr_init(&router, 1, send, this);
        if (lapis_wifi_qrtr_add_client(&router, clientPort, receive, this) ||
            !ipcrOpen(link, io, 0x10000)) return -41;
        ipcrdetail::doorbell(io, link.chdb + 8 * 127, 1);
        step = StartOut;
        deadline = now + 2000;
        return ipcrStart(link, io, kChanIpcrOut) ? 0 : -42;
    }

    // Consume both rings even without an MSI edge. This also drains the boot
    // events left by the BHI/BHIe path before IPCR was started.
    int poll(uint64_t now)
    {
        const Step before = step;
        const unsigned oldReplies = replies;
        events += ipcrPoll(link, ctx, io, [&](unsigned kind, unsigned, unsigned code,
                                              unsigned len, uint8_t *data) {
            if (failure) return;
            if (kind == kIpcrPacket) {
                if (lapis_wifi_qrtr_receive(&router, data, len)) ++ignored;
            } else if (kind == kIpcrState) {
                if (code == 2) ipcrRingAll(link, ctx, io);
                if (code == 3) { // M1 -> M2, then request M0 through DEV_WAKE
                    const uint32_t ctrl = io.read(io.ctx, TB520FU_WIFI_MHI_CTRL);
                    if (ctrl == UINT32_MAX) { failure = -43; return; }
                    io.write(io.ctx, TB520FU_WIFI_MHI_CTRL, (ctrl & ~0xff02u) | (4u << 8));
                    ipcrdetail::doorbell(io, link.chdb + 8 * 127, 0);
                    ipcrdetail::doorbell(io, link.chdb + 8 * 127, 1);
                }
                if (code == 0xff) failure = -43;
            } else if (kind == kIpcrEe && code == TB520FU_WIFI_EE_RDDM) failure = -43;
        });
        if (failure) return failure;
        if (link.error || link.commandErrors || link.transferErrors || link.skipped) return -44;
        if (step == StartOut && link.started[0]) {
            step = StartIn;
            if (!ipcrStart(link, io, kChanIpcrIn)) return -42;
        }
        if (step == StartIn && ipcrRunning(link)) {
            step = Discover;
            helloAt = now + 500;
        }
        if (step >= Discover) {
            ipcrPostRx(link, io);
            lapis_wifi_qrtr_poll(&router);
            if (step == Discover && !router.hello_sent && now >= helloAt) lapis_wifi_qrtr_start(&router);
            uint32_t n = 0, p = 0;
            const bool found = !lapis_wifi_qrtr_find_service(&router, serviceId, instanceWord, &n, &p);
            if (step == Discover && found && p && router.hello_sent) {
                node = n;
                port = p;
                step = Phy;
            }
            if (step >= Phy && (!found || n != node || p != port)) return -45;
            if (step == WaitMemory && count) step = Respond;
            if (step == WaitMemoryReady && memoryReady) step = Cap;
            if (step == WaitReady && fwReady) step = Ready;
            if (step == Ready && scanning) step = WlanIni;
            if (!pending && !request()) return -46;
        }
        if (step != before || replies != oldReplies) deadline = now + (step == StartIn ? 2000 : 10000);
        return step != Ready && step != Online && now >= deadline ? -47 : 0;
    }
};
}
