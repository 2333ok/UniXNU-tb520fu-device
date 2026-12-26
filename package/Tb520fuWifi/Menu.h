// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
namespace air {
// APPLE80211_IOC_BEACON_INFO (346), 26C5035r. Retain the received
// management frame, independent of the merged SSID used to join.
struct Beacon {
    uint32_t length;
    uint8_t frame[2048];
    uint8_t reserved[4];
};
static_assert(sizeof(Beacon)==0x808 && __builtin_offsetof(Beacon,frame)==4, "beacon info layout");
struct Bss {
    uint32_t freq_mhz,age_ms;
    int32_t signal_dbm;
    uint16_t beacon_int,caps,ie_len;
    uint8_t bssid[6],ssid_len,ssid[32],ie[2048];
    Beacon beacon;
    bool from_probe;
    void observe(const uint8_t *frame,unsigned bytes,bool fresh) {
        if (fresh) beacon.length=0;
        from_probe=(frame[0]&0xfc)==0x50;
        if (from_probe) return;
        beacon.length=0;
        if (bytes<36 || bytes>sizeof beacon.frame || (frame[0]&0xfc)!=0x80 ||
            __builtin_memcmp(frame+16,bssid,6)) return;
        beacon.length=bytes;
        __builtin_memcpy(beacon.frame,frame,bytes);
    }
};
struct Profile {
    uint8_t ssid[32],length,bssid[6],pmk[32];
};
enum Action { None, Scan, Join, Leave };
void results(const Bss *,unsigned,const uint32_t *,unsigned,const char *);
Action next(bool busy,bool associated,Profile &,uint64_t now);
void finish(bool ok,const uint8_t *bssid,unsigned error);
void remember(const Profile &);
void down(bool unexpected,unsigned reason);
void report();
}
