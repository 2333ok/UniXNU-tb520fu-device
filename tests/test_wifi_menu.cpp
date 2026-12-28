// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host stand-ins only for the XNU calls below. Test the production request handlers.
#include <cstdio>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cerrno>
#include <cstdlib>
#include <openssl/evp.h>
#include "Menu.h"
#include "Wpa.h"
using user_addr_t=uintptr_t;
struct event_data { unsigned data_length; void *data_ptr; };
struct kev_msg { unsigned vendor_code,kev_class,kev_subclass,event_code; event_data dv[2]; };
struct net_event_data { unsigned if_family,if_unit; char if_name[16]; };
enum {KEV_VENDOR_APPLE=1, KEV_NETWORK_CLASS=1,KEV_DL_SUBCLASS=2,KEV_DL_IF_ATTACHED=3, IFNET_FAMILY_ETHERNET=1};
static int events[60];
static int lapis_event(kev_msg *k) { assert(k->event_code<60); events[k->event_code]++; if(k->event_code==9)assert(k->dv[1].data_length==540);return 0;}
static int copyin(uintptr_t a,void *p,size_t n){memcpy(p,(void*)a,n);return 0;}
static int copyout(const void *p,uintptr_t a,size_t n){memcpy((void*)a,p,n);return 0;}
#define IOLog printf
#define IOMallocData malloc
#define IOFreeData(ptr,n) free(ptr)
#define strlcpy(p,s,n) snprintf(p,n,"%s",s)
using IOLock=int;
static int held;
static IOLock *IOLockAlloc(){return &held;}
static void IOLockLock(int *p){assert(!(*p)++);}
static void IOLockUnlock(int *p){assert(!--*p);}
static uint64_t mach_continuous_time(){return 9000000000;}
static void absolutetime_to_nanoseconds(uint64_t t,uint64_t *p){*p=t;}
namespace lapissta { const void *wifiSha1(){return nullptr;} }
int lapis_pbkdf(const void *,size_t n,const void *p,size_t sn,const void *s,size_t it,size_t len,void *out) {
 return !PKCS5_PBKDF2_HMAC_SHA1((const char*)p,n,(const unsigned char*)s,sn,it,len,(unsigned char*)out);
}
static void IOSleep(unsigned) {assert(!held);}
#include "handlers.inc"
int main(){
 using namespace air;
 assert(lapis_menu_init());
 Bss b{};
 b.ssid_len=3; memcpy(b.ssid,"abc",3); b.bssid[0]=2; b.freq_mhz=5180; b.signal_dbm=-57;
 uint8_t frame[41]={0x80};
 memcpy(frame+16,b.bssid,6);
 frame[37]=3;memcpy(frame+38,b.ssid,3);
 b.observe(frame,sizeof frame,true);
 assert(!b.from_probe && b.beacon.length==sizeof frame);
 frame[0]=0x50;
 b.observe(frame,sizeof frame,false);
 assert(b.from_probe && b.beacon.frame[0]==0x80);
 results(&b,1,&b.freq_mhz,1,"CN");
 Profile p{};
 assert(next(false,false,p,5000)==None && events[kEvScanDone]==1);
 apple80211req rq{};
 rq.req_type=kScanResult;
 scan_result out{};
 rq.req_len=sizeof out;
 assert(!lapis_user_request(getCmd,&rq,&out,sizeof out));
 assert(out.flags==1);
 assert(out.ch.channel==36 && out.ssid_length==3 && out.rssi==-57 && out.timestamp>0);
 assert(lapis_user_request(getCmd,&rq,&out,sizeof out)==EIO);
 rq.req_type=kAssociate;
 assoc_request27 a{};
 a.version=1; a.network.ssid_length=3; memcpy(a.network.ssid,"abc",3);
 a.network.key_length=8; memcpy(a.network.key,"test1234",8);
 rq.req_len=sizeof a;
 assert(lapis_user_request(setCmd,&rq,&a,sizeof a-1)==EINVAL);
 assert(!lapis_user_request(setCmd,&rq,&a,sizeof a));
 assert(next(false,false,p,6000)==Join && p.length==3);
 assert(p.pmk[0] || p.pmk[1] || p.pmk[2]);
 remember(p); finish(true,b.bssid,0);
 rq.req_type=kCurrentNetwork;rq.req_len=sizeof out;
 assert(!lapis_user_request(getCmd,&rq,&out,sizeof out) && out.ssid_length==3);
 Beacon info{};
 rq.req_type=kBeaconInfo;rq.req_len=sizeof info;
 assert(!lapis_user_request(getCmd,&rq,&info,sizeof info));
 assert(info.length==41 && info.frame[0]==0x80 && !memcmp(info.frame+38,"abc",3));
 assert(info.frame[41]==0);
 // CoreWLAN reads the length at offset zero and the first IE at 4 + 36.
 auto *wire=reinterpret_cast<const uint8_t *>(&info);
 assert(wire[0]==41 && wire[4]==0x80 && wire[40]==0 && wire[41]==3 && !memcmp(wire+42,"abc",3));
 rq.req_len=sizeof info-1;
 assert(lapis_user_request(getCmd,&rq,&info,sizeof info)==EINVAL);
 // Empty broadcast SSID must stay empty even if a later directed probe names it.
 frame[0]=0x80;frame[37]=0;
 b.observe(frame,38,true);
 frame[0]=0x50;frame[37]=3;
 b.observe(frame,sizeof frame,false);
 assert(b.beacon.length==38 && b.beacon.frame[37]==0);
 b.observe(frame,sizeof frame,true);
 assert(!b.beacon.length);
 rq.req_type=kScanReq;
 unsigned scan[32]={};rq.req_len=sizeof scan;
 assert(!lapis_user_request(setCmd,&rq,scan,sizeof scan));
 assert(next(true,true,p,6100)==None);
 assert(next(true,true,p,6400)==None && events[kEvScanDone]==2);
 assert(events[kEvAssocDone]==1);
 down(true,4);
 assert(next(false,false,p,9000)==Scan);
 results(&b,1,&b.freq_mhz,1,"CN");
 assert(next(false,false,p,13000)==Join);
 finish(true,b.bssid,0);
 rq.req_type=kBeaconInfo;rq.req_len=sizeof info;
 assert(lapis_user_request(getCmd,&rq,&info,sizeof info)==ENOENT);
 rq.req_type=kDisassociate;rq.req_len=0;
 assert(!lapis_user_request(setCmd,&rq,nullptr,0));
 assert(next(true,true,p,14000)==Leave);
 down(false,0);
 assert(next(false,false,p,28000)==None && !remembered.length && !held);
 rq.req_type=kPower;
 unsigned powerMsg[6]={1,1,0};rq.req_len=sizeof powerMsg;
 assert(!lapis_user_request(setCmd,&rq,powerMsg,sizeof powerMsg));
 assert(next(false,false,p,30000)==Leave);
 assert(standby(true) && next(false,false,p,30100)==None && parked);
 assert(standby(false) && !air::power && !requested && !retry);
 assert(next(false,false,p,30200)==None);
 rq.req_type=kScanReq;rq.req_len=0;
 assert(lapis_user_request(setCmd,&rq,nullptr,0)==ENETDOWN);
 rq.req_type=kPower;rq.req_len=sizeof powerMsg;powerMsg[2]=1;
 assert(!lapis_user_request(setCmd,&rq,powerMsg,sizeof powerMsg));
 assert(next(false,false,p,31000)==Scan);
 rq.req_type=kAssociate;rq.req_len=sizeof a;
 a.network.ssid_length=33;
 assert(lapis_user_request(setCmd,&rq,&a,sizeof a)==EINVAL);
 a.network.ssid_length=3;a.network.key_length=65;
 assert(lapis_user_request(setCmd,&rq,&a,sizeof a)==EINVAL);
 a.network.key_length=32;a.network.key_cipher=6;
 memset(a.network.key,7,32);
 assert(!lapis_user_request(setCmd,&rq,&a,sizeof a));
 assert(next(false,false,p,35000)==Join && p.pmk[31]==7);
 remember(p);
 finish(true,b.bssid,0);
 assert(standby(true) && !standby(true));
 assert(next(true,true,p,36000)==Leave);
 down(false,0);
 assert(next(false,false,p,37000)==None && parked);
 assert(standby(false) && !standby(false));
 assert(next(false,false,p,38000)==Scan);
 assert(next(false,false,p,42000)==Join && p.pmk[31]==7);
 puts("Apple80211 scan / WPA2 / reconnect / leave passed");
}
