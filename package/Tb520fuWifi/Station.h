// SPDX-License-Identifier: BSD-2-Clause-Patent
// Lapis glue for the portable Sm8750Wifi station and data path.
#pragma once
#include "WifiScan.h"
#include "station/WifiSta.h"
#include "station/WifiDp.h"

#include "Wpa.h"
#include "Menu.h"
extern "C" {
int tb520fu_wifi_net(int);
int tb520fu_wifi_input(const uint8_t *,unsigned);
const uint8_t *tb520fu_wifi_front(unsigned *);
void tb520fu_wifi_pop();
}
namespace lapissta {
struct Station {
    Sta sta;
    StaEnv env;
    Dp dp;
    HttRx rx;
    ScanList list;
    ScanEntry entries[64];
    air::Bss menu[64];
    uint8_t preferred[6];
    RegDomain domain;
    ChanList channels;
    ChipIo io;
    uint8_t mac[6], target[32], targetLength;
    unsigned active, filters, received, rejected, inputErrors;
    int fault;
#include "StationPort.inc"

    bool plan(LapisWifi::Radio &radio, LapisWifi::Arena &pool, ChipIo ops)
    {
        io = ops;
        Arena a{pool.va,LapisWifi::base,pool.limit,pool.next,0,0};
        if (!httPlan(rx,a,true) || !dpPlan(dp,a,&rx)) return false;
        for (auto &d:env.frame) {
            d.va = arenaAlloc(a,kAssocFrameBytes,&d.bus);
            if (!d.va) return false;
            d.bytes = kAssocFrameBytes;
        }
        env.reoq.va = arenaAlloc(a,stadetail::kStaReoqBytes,&env.reoq.bus);
        if (!env.reoq.va) return false;
        env.reoq.bytes = stadetail::kStaReoqBytes;
        pool.next = a.used;
        httFill(rx);
        auto &h = radio.htt;
        h.ptr = rx.ring[0].head;
        h.ptrBus = rx.ring[0].headBus;
        for (unsigned j=0;j<6;++j) {
            auto &r=rx.ring[j];
            h.rings[j]={r.bus,r.entries,r.entryWords,r.htt,r.kind,r.radio};
        }
        list.entries = entries;
        list.capacity = 64;
        env.ownMac = mac;
        env.scan = &list;
        env.htt = &rx;
        env.reg = &domain;
        env.chanList = &channels;
        radio.ownMac = mac;
        radio.onHtt = [](void *ctx,const uint8_t *p,unsigned n) {
            httReceive(static_cast<Station *>(ctx)->rx,p,n);
        };
        radio.onEvent = [](void *ctx,unsigned id,const uint8_t *p,unsigned n,uint64_t now) {
            static_cast<Station *>(ctx)->event(id,p,n,now);
        };
        radio.ctx = this;
        dpProgram(dp,io,LapisWifi::base);
        return dp.programmed;
    }
    void event(unsigned id,const uint8_t *p,unsigned n,uint64_t now)
    {
        if (id==kWmiEvtRegChanListCcExt || id==kWmiEvtRegChanListCc) {
            if (!regParse(domain,p,n,id==kWmiEvtRegChanListCcExt) || domain.status || domain.rulesDropped)
                fault=-90;
            else chanListBuild(channels,domain,true);
        }
        if (!active && id==kWmiEvtMgmtRx) {
            WmiMgmtRx m{};
            if (!wmiParseMgmtRx(m,p,n)) return;
            auto *entry=scanAdd(list,m);
            if (!entry || m.bytes<36) return;
            auto &ap=menu[entry-entries];
            ap.freq_mhz=entry->freq;
            ap.signal_dbm=entry->rssi;
            ap.beacon_int=entry->beaconInterval;
            ap.caps=entry->capability;
            ap.ssid_len=entry->ssidLength;
            __builtin_memcpy(ap.ssid,entry->ssidRaw,32);
            __builtin_memcpy(ap.bssid,entry->bssid,6);
            ap.observe(m.frame,m.bytes,entry->beacons+entry->probes==1);
            // Retain complete beacon IEs only. Never publish a partial TLV.
            unsigned pos=36;
            while (pos+2<=m.bytes) {
                unsigned end=pos+2+m.frame[pos+1];
                if (end>m.bytes || end-36>sizeof ap.ie) break;
                pos=end;
            }
            ap.ie_len=pos-36;
            __builtin_memcpy(ap.ie,m.frame+36,ap.ie_len);
        }
        if (active && id==kWmiEvtVdevInstallKeyComplete) keyComplete(p,n);
        if (active) staOnEvent(sta,id,p,n,now);
    }

    bool push(LapisWifi::Radio &r, unsigned ep, const uint8_t *p, unsigned n)
    {
        if (!n || n>r.htc.ep[ep].maxMessage || n>2048-8) {fault=-91;return false;}
        const int i=ceClaim(r.ce);
        if (i<0) return false;
        auto &b=r.ce.tx[i];
        if (!htcTakeCredits(r.htc,ep,n+8)) {ceRelease(r.ce,i);return false;}
        __builtin_memcpy(b.va+8,p,n);
        const unsigned total=htcPrepare(r.htc,ep,b.va,n);
        dmaMb();
        if (!total || !ceSend(r.ce,r.io,r.htc.ep[ep].ulPipe,i,total,ep)) {eraseBytes(b.va,n+8);fault=-92;return false;}
        return true;
    }

    void start(uint64_t now)
    {
        StaOptions opt{};
        opt.flags=kStaFlagParams|kStaFlagPeerData|kStaFlagPeerMap|kStaFlagPrefer5;
        opt.holdMs=0;
        opt.rescans=0;
        opt.phy=kPhyLegacy;
        sta.profileSet=false;
        staBegin(sta,opt,env,now);
        bool directed=false;
        for (auto byte:preferred) directed|=byte!=0;
        if (!staSetProfile(sta,target,targetLength,Sm8750WifiSecWpa2Psk,directed?preferred:nullptr)) fault=-93;
        active=1;
        keys.phase=Wpa::M1;
        keys.deadline=now+15000;
    }

    __attribute__((noinline)) void tick(LapisWifi::Radio &r,uint64_t now)
    {
        if (fault) { if (active && keys.phase!=Wpa::Failed) stopPort(7); return; }
        if (r.htt.sent!=6) return;
        for (auto &ring:rx.ring) ring.announced=true;
        if (filters<2) {
            uint8_t msg[80];
            auto n=httBuildRxSelection(msg,sizeof msg,filters);
            if (push(r,r.htt.endpoint,msg,n)) ++filters;
            return;
        }
        httTurn(rx);
        dpPollEx(dp,io,[&](DpRxKind kind,const DpRxMeta &meta,const uint8_t *data,uint32_t len){
            if (!active || !dpAllowEn0Frame(kind,meta,sta.peerCreated,true,sta.bssid,mac,true)) {++rejected;return;}
            ++received;
            if (kind==kDpRxEapol) {
                auto &ap=sta.choice.net;
                keys.receive(data,len,mac,sta.bssid,ap.rsnElement,ap.rsnElementLength);
            } else if (link==2 && !sta.disconnect && len>=14 &&
                       ((data[0]&1) || !__builtin_memcmp(data,mac,6))) {
                if (tb520fu_wifi_input(data,len)) ++delivered;
                else ++inputErrors;
            } else ++skipped;
        },false);
        if (!active || r.phase!=LapisWifi::Complete) return;
        staRun(sta,now);
        if (sta.outLength && push(r,r.endpoint,sta.out,sta.outLength)) staSent(sta,now);
        if (sta.peerMapped && !dp.txReady) dpTxSetupPeer(dp,io,0,kDpPdevSingle,httPeerMapOf(rx,0,sta.bssid));
        port(r,now);
    }
};
}
