// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
namespace air {
struct Bss {
    uint32_t freq_mhz,age_ms;
    int32_t signal_dbm;
    uint16_t beacon_int,caps,ie_len;
    uint8_t bssid[6],ssid_len,ssid[32],ie[2048];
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
