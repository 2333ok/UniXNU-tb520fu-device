// SPDX-License-Identifier: BSD-2-Clause-Patent
// 26C5035r ABI and events adapted from UniXNU-tb710fu@4c507c1 Tb710fuWifiApple80211.cpp.
// The UI only sees completed snapshots. Only the resident worker touches CE/DP.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include <libkern/copyio.h>
#include <sys/kern_event.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/kpi_interface.h>
#include <sys/errno.h>
#include "Menu.h"
#include "Wpa.h"
extern "C" int lapis_event(struct kev_msg *) asm("_kev_post_msg");
extern "C" int lapis_pbkdf(const void *,size_t,const void *,size_t,const void *,size_t,size_t,void *) asm("_ccpbkdf2_hmac");

namespace air {
constexpr unsigned long setCmd=0x802869c8UL, getCmd=0xc02869c9UL;
struct apple80211req {
  char req_if_name[16];
  int32_t req_type;
  int32_t req_val;
  uint32_t req_len;
  uint32_t req_kernel;   // the layout's padding: nonzero when req_data is a kernel buffer (a user client's request); an ioctl clears it
  user_addr_t req_data;
};
static_assert(sizeof(apple80211req) == 40 && __builtin_offsetof(apple80211req, req_data) == 32, "request layout");

// request types
enum {
  kSsid = 1, kAuthType = 2, kCipherKey = 3, kChannel = 4, kPowerSave = 5, kTxPower = 7, kRate = 8, kBssid = 9, kScanReq = 10, kScanResult = 11,
  kCardCaps = 12, kState = 13, kPhyMode = 14, kOpMode = 15, kRssi = 16, kNoise = 17, kPower = 19, kAssociate = 20, kAssociateResult = 21,
  kDisassociate = 22, kSupportedChannels = 27, kLocale = 28, kDeauth = 29, kDriverVersion = 43, kHardwareVersion = 44, kCountryCode = 51,
  kRadioInfo = 54, kScanReqMultiple = 86, kScanCacheClear = 90, kCurrentNetwork = 103, kRssiBounds = 106, kChannelsInfo = 207, kHwSupportedChannels = 254,
  kBeaconInfo = 346, kAbortScan = 382, kBeaconScanCache = 390,
};
// The scan request's type field (offset 0x34): 3 asks for the results already held; the framework reads them at once, without waiting
// for the scan-done event.
enum { kScanTypeCached = 3 };
// events
enum {
  kEvPowerChanged = 1, kEvSsidChanged = 2, kEvBssidChanged = 3, kEvLinkChanged = 4,
  kEvAssocDone = 9, kEvScanDone = 10, kEvDriverAvailable = 55,
};
// results of an association, as the framework numbers them
enum { kAssocPending = 0, kAssocOk = 1, kAssocFailed = 2, kAssocTimeout = 9, kAssocBadKey = 21 };

// 24A446 _dispatchAsyncAssocEvent reads ten 52-byte AP records followed by
// result at 0x214 and its validity flag at 0x218. An empty event is unsafe.
struct assoc_event27 {
  uint8_t attempts[10][52];
  uint32_t reserved[2], reason, result, has_result;
};
static_assert(sizeof(assoc_event27) == 540 && __builtin_offsetof(assoc_event27, result) == 0x214 &&
              __builtin_offsetof(assoc_event27, has_result) == 0x218, "24A446 association event");

struct channel { uint32_t version, channel, flags; };
struct channels_list { uint32_t version, count; channel list[401]; uint32_t unused; };           // 4824 bytes
// IO80211 26C5035r scan results use a 0x8e8-byte (2280 B) record with 2048 IE bytes at 0x8c
// and a continuous-clock timestamp (ns) at 0x8d0 that CoreWiFi/airportd uses to age results.
struct scan_result {                                                                              // 2280 bytes (0x8e8)
  uint32_t version; channel ch; uint16_t noise_known; int16_t noise, snr, rssi; uint16_t beacon_interval, capability; uint8_t bssid[6];
  uint8_t rate_count, unused0; uint32_t rates[15]; uint8_t ssid_length, ssid[32], unused1[3]; uint32_t age_ms; uint8_t flags, unused2;
  uint16_t elements_length; uint8_t elements[2048];
  uint8_t unused3[68];
  uint64_t timestamp;
  uint8_t unused4[16];
};
struct assoc_parameters {
  uint32_t ssid_length; uint8_t ssid[32]; uint8_t bssid[6], unused[2];
  uint32_t key_version, key_length, key_cipher; uint16_t key_flags, key_index; uint8_t key[64];
};
struct assoc_request {                                                                            // legacy: 592 bytes
  uint32_t version; uint16_t mode, auth_lower, auth_upper, unused;
  assoc_parameters network; uint8_t rest[0x250 - 0x88];
};
// 24A446 IO80211 __performAssociation uses 32-bit authentication fields. The network
// prefix moves by four bytes; the trailing fields also grow. Both requests use version 1.
struct assoc_request27 {                                                                          // 656 bytes
  uint32_t version; uint16_t mode, unused; uint32_t auth_lower, auth_upper;
  assoc_parameters network; uint8_t rest[0x290 - 0x8c];
};
struct link_event { uint8_t down, unused0[3]; int32_t rssi; uint16_t snr, noise; uint8_t unused1[4]; uint8_t involuntary, unused2[3]; uint32_t reason, subreason; uint8_t unused3[4]; };
// 26C5035r airportd _bsd_80211_event_callback (0x37 / APPLE80211_M_DRIVER_AVAILABLE):
// when en0 attaches after airportd startup (interfaceAdded), airportd initializes
// node->isDriverAvailable = 0 and aborts CoreWiFi AUTO-JOIN with error 37 (DriverUnavailable)
// until this event marks the driver available.
struct driver_available_event {
  uint32_t version, flags, available, event_id;
  int32_t reason, sub_reason, minor_reason;
  char reason_string[128];
};
static_assert(sizeof(scan_result) == 0x8e8 && __builtin_offsetof(scan_result, ssid_length) == 0x60 && __builtin_offsetof(scan_result, age_ms) == 0x84 &&
              __builtin_offsetof(scan_result, elements) == 0x8c && __builtin_offsetof(scan_result, timestamp) == 0x8d0, "scan result layout");
static_assert(sizeof(assoc_parameters) == 0x7c && __builtin_offsetof(assoc_parameters, key) == 0x3c &&
              __builtin_offsetof(assoc_parameters, key_length) == 0x30 &&
              __builtin_offsetof(assoc_parameters, key_cipher) == 0x34, "association network prefix");
static_assert(sizeof(assoc_request) == 592 && __builtin_offsetof(assoc_request, network) == 0x0c, "legacy association layout");
static_assert(sizeof(assoc_request27) == 656 && __builtin_offsetof(assoc_request27, network) == 0x10, "24A446 association layout");
static_assert(sizeof(channels_list) == 4824, "channel list layout");
static_assert(sizeof(link_event) == 32, "link event layout");
static_assert(sizeof(driver_available_event) == 0x9c &&
              __builtin_offsetof(driver_available_event, flags) == 0x04 &&
              __builtin_offsetof(driver_available_event, available) == 0x08 &&
              __builtin_offsetof(driver_available_event, event_id) == 0x0c &&
              __builtin_offsetof(driver_available_event, reason) == 0x10 &&
              __builtin_offsetof(driver_available_event, sub_reason) == 0x14 &&
              __builtin_offsetof(driver_available_event, minor_reason) == 0x18 &&
              __builtin_offsetof(driver_available_event, reason_string) == 0x1c,
              "26C5035r driver availability event");

static IOLock *lock;
static bool sleeping,parked;
static bool power=true,pending,leave,requested,notify,online,joining;
static Profile queued, remembered;
static unsigned backoff;
static uint64_t retry;
static Bss cache[64],current;
static unsigned count,cursor,beaconCursor,assocResult,requests,sets,scans,joins,leaves,errors;
static uint64_t seen,delay;
static struct Status {
    unsigned state,channels,channel_mhz[64],ssid_len;
    int signal_dbm;
    uint32_t freq_mhz;
    uint8_t bssid[6],ssid[32];
    char alpha2[2];
} status;
struct Guard {
    Guard(){ IOLockLock(lock); }
    ~Guard(){ IOLockUnlock(lock); }
};
void post_event(uint32_t code, const void *payload, size_t length) {
  char name[16] = "en0";
  struct kev_msg msg; memset(&msg, 0, sizeof msg);
  msg.vendor_code = KEV_VENDOR_APPLE; msg.kev_class = 6; msg.kev_subclass = 1; msg.event_code = code;
  msg.dv[0].data_length = sizeof name; msg.dv[0].data_ptr = name;
  msg.dv[1].data_length = static_cast<uint32_t>(length); msg.dv[1].data_ptr = const_cast<void *>(payload);
  const int error = lapis_event(&msg);
  if (error) IOLog("TB520FU Apple80211: event %u error %d\n",code,error);
}
void post_driver_available(bool available) {
  driver_available_event ev{};
  ev.version = 1;
  ev.available = available ? 1u : 0u;
  post_event(kEvDriverAvailable, &ev, sizeof ev);
}
void post_if_attached() {


  struct { struct net_event_data data; } payload; memset(&payload, 0, sizeof payload);
  payload.data.if_family = IFNET_FAMILY_ETHERNET; payload.data.if_unit = 0; snprintf(payload.data.if_name, sizeof payload.data.if_name, "en");
  struct kev_msg msg; memset(&msg, 0, sizeof msg);
  msg.vendor_code = KEV_VENDOR_APPLE; msg.kev_class = KEV_NETWORK_CLASS; msg.kev_subclass = KEV_DL_SUBCLASS; msg.event_code = KEV_DL_IF_ATTACHED;
  msg.dv[0].data_length = sizeof payload; msg.dv[0].data_ptr = &payload;
  lapis_event(&msg);
}
void fill_channel(channel &c, uint32_t mhz) {
  c.version = 1;
  if (mhz >= 4900) { c.channel = (mhz - (mhz < 5000 ? 4000 : 5000)) / 5; c.flags = 0x2 | 0x10; } else { c.channel = mhz == 2484 ? 14 : (mhz - 2407) / 5; c.flags = 0x2 | 0x8; }
}
void fill_result(scan_result &r, const Bss &b, uint32_t requestBytes) {
  memset(&r, 0, sizeof r); r.version = 1; fill_channel(r.ch, b.freq_mhz); r.noise_known = 1; r.noise = -95; r.rssi = b.signal_dbm; r.snr = b.signal_dbm + 95;
  r.beacon_interval = b.beacon_int; r.capability = b.caps; memcpy(r.bssid, b.bssid, 6); r.ssid_length = b.ssid_len; memcpy(r.ssid, b.ssid, 32);
  uint64_t now_ns = 0; absolutetime_to_nanoseconds(mach_continuous_time(), &now_ns);
  const uint64_t age_ns = static_cast<uint64_t>(b.age_ms) * 1000000ULL;
  r.flags = b.from_probe ? 1 : 0; // SCAN_RESULT_FROM_PROBE_RSP
  r.age_ms = b.age_ms;
  r.timestamp = now_ns > age_ns ? now_ns - age_ns : 0;
  const uint32_t room = requestBytes > 0x8cu ? (requestBytes - 0x8cu < sizeof r.elements ? requestBytes - 0x8cu : static_cast<uint32_t>(sizeof r.elements)) : 0u;
  r.elements_length = b.ie_len > room ? static_cast<uint16_t>(room) : static_cast<uint16_t>(b.ie_len);
  if (r.elements_length) memcpy(r.elements, b.ie, r.elements_length);
  r.rate_count = 0;
}
int copy_out(const apple80211req &rq, const void *src, size_t size) {
  if (rq.req_len == 0 || !rq.req_data) return EINVAL;
  const size_t n = rq.req_len < size ? rq.req_len : size;
  if (rq.req_kernel) { memcpy(reinterpret_cast<void *>(rq.req_data), src, n); return 0; }
  return copyout(src, rq.req_data, n);
}
// A get that gives no buffer takes a single value in req_val; one with a buffer gets {version, value}.
int answer_value(apple80211req &rq, uint32_t value) {
  if (rq.req_len == 0 || !rq.req_data) { rq.req_val = static_cast<int32_t>(value); return 0; }
  const uint32_t w[2] = { 1, value }; return copy_out(rq, w, sizeof w);
}
// The raw bytes, their length in req_len.
int answer_bytes(apple80211req &rq, const void *src, uint32_t size) {
  if (!rq.req_data) return EINVAL;
  const uint32_t n = rq.req_len < size ? rq.req_len : size; rq.req_len = size;
  // A request the kernel made (the user client's) carries a kernel buffer: copyout refuses it with EFAULT.
  if (rq.req_kernel) { memcpy(reinterpret_cast<void *>(rq.req_data), src, n); return 0; }
  return copyout(src, rq.req_data, n);
}
int copy_in(const apple80211req &rq, void *dst, size_t size) {
  if (!rq.req_data) return EINVAL;
  memset(dst, 0, size);
  const size_t n = rq.req_len < size ? rq.req_len : size;
  if (rq.req_kernel) { memcpy(dst, reinterpret_cast<const void *>(rq.req_data), n); return 0; }
  return copyin(rq.req_data, dst, n);
}
int copy_association(const apple80211req &rq, assoc_parameters &out) {
  // Select only an observed wire layout, never infer it from credential contents.
  if (rq.req_len != sizeof(assoc_request) && rq.req_len != sizeof(assoc_request27)) {

    return EINVAL;
  }
  union { assoc_request legacy; assoc_request27 current; } wire;
  int error = copy_in(rq, &wire, sizeof wire);
  if (!error) {
    if (rq.req_len == sizeof(assoc_request27)) {
      if (wire.current.version != 1) error = EINVAL;
      else { out = wire.current.network; }
    } else {
      if (wire.legacy.version != 1) error = EINVAL;
      else { out = wire.legacy.network; }
    }
  }
  lapissta::eraseBytes(&wire,sizeof wire);
  return error;
}

static int associate(const apple80211req &rq)
{
    assoc_parameters a{};
    Profile p{};
    struct Clear {
        assoc_parameters &a;
        Profile &p;
        ~Clear(){lapissta::eraseBytes(&a,sizeof a); lapissta::eraseBytes(&p,sizeof p);}
    } clear{a,p};
    if (int rc=copy_association(rq,a)) return rc;
    if (!a.ssid_length || a.ssid_length>32 || a.key_length<8 || a.key_length>64) return EINVAL;
    p.length=a.ssid_length;
    memcpy(p.ssid,a.ssid,p.length);
    if (!(a.bssid[0]&1)) memcpy(p.bssid,a.bssid,6);
    if (a.key_cipher==6 && a.key_length==32) memcpy(p.pmk,a.key,32);
    else if (a.key_length==64) {
        for (unsigned n=0;n<64;n++) {
            unsigned c=a.key[n];
            if (c>='0' && c<='9') c-='0';
            else if ((c|32)>='a' && (c|32)<='f') c=(c|32)-'a'+10;
            else return EINVAL;
            p.pmk[n/2]=(p.pmk[n/2]<<4)|c;
        }
    } else if (lapis_pbkdf(lapissta::wifiSha1(),a.key_length,a.key,p.length,p.ssid,4096,32,p.pmk))
        return EINVAL;
    Guard guard;
    if (!power || sleeping) return ENETDOWN;
    if (pending || joining) return EBUSY;
    retry=0;
    lapissta::eraseBytes(&remembered,sizeof remembered);
    queued=p;
    ++joins;
    assocResult=kAssocPending;
    pending=true;
    return 0;
}
static int set(apple80211req &rq)
{
    switch (rq.req_type) {
    case kAssociate: return associate(rq);
    case kPower: {
        uint32_t in[6];
        if (rq.req_len<12 || copy_in(rq,in,sizeof in)) return EINVAL;
        bool up=in[2]!=0;
        {
            Guard guard;
            if (up==power) return 0;
            power=up;
            retry=up && remembered.length ? 1 : 0;
            requested=up;
            if (!up) {
                leave=true; pending=false;
                lapissta::eraseBytes(&queued,sizeof queued);
            }
        }
        post_event(kEvPowerChanged,nullptr,0);
        post_driver_available(up);
        return 0;
    }
    case kScanReq: case kScanReqMultiple: {
        uint32_t in[32]={};
        if (rq.req_type==kScanReq && rq.req_len && copy_in(rq,in,sizeof in)) return EFAULT;
        Guard guard;
        if (!power || sleeping) return ENETDOWN;
        cursor=beaconCursor=0;
        if (in[13]!=kScanTypeCached || !count) requested=true;
        return 0;
    }
    case kDisassociate: case kDeauth: {
        Guard guard;
        ++leaves;
        retry=0;
        if (power && !sleeping) lapissta::eraseBytes(&remembered,sizeof remembered);
        leave=true; pending=false;
        lapissta::eraseBytes(&queued,sizeof queued);
        return 0;
    }
    case kScanCacheClear: case kLocale: case kCountryCode: case kPowerSave:
    case kAuthType: case kCipherKey: case kAbortScan: return 0;
    default: return EOPNOTSUPP;
    }
}
static int get(apple80211req &rq)
{
    const int type=rq.req_type;
    Status st;
    bool gPower;
    unsigned gAssocResult;
    {
        Guard guard;
        st=status;
        gPower=power;
        gAssocResult=assocResult;
    }
  // (not on the stack: the largest answer is 4824 bytes)
  union Out { uint8_t raw[5120]; channels_list chans; scan_result res; };
  Out *outp = static_cast<Out *>(IOMallocData(sizeof(Out)));
  if (!outp) return ENOMEM;
  memset(outp, 0, sizeof(Out));
  struct Free { Out *p; ~Free() { IOFreeData(p, sizeof(Out)); } } freeOut{outp};
  Out &out = *outp;
  uint32_t *w=reinterpret_cast<uint32_t *>(out.raw);
    switch(type) {
    case kPower:
        w[0]=w[1]=1; w[2]=gPower;
        return copy_out(rq,w,24);
    case kState: return answer_value(rq,gPower?st.state:0);
  case kOpMode: return answer_value(rq, 1);   // station
  case kAuthType: w[0] = 1; w[1] = 1; w[2] = st.state>=2 ? 0x10 : 0; w[3] = 0; return copy_out(rq, w, 16);   // {version, lower: open system, upper: WPA2 personal, extension}
  case kPowerSave: return answer_value(rq, 0);
  case kCardCaps: {   // a bitmap, bit n in byte n / 8: AES, AES-CCM, power management, short slot and preamble, WPA2, WME, short guard interval at 20 MHz
    // and 46: the end of a scan is reported by the scan-done event. The framework's scan (IO80211 26C5035r, Apple80211Scan) waits for
    // that event, up to 20 s, only with this bit; without it the results are read the moment the request returns, before the radio scanned.
    static const uint8_t has[] = { 2, 3, 6, 9, 10, 14, 17, 19, 46 };
    for (uint8_t b : has) out.raw[b / 8] |= static_cast<uint8_t>(1u << (b % 8));
    return answer_bytes(rq, out.raw, 12); }
  case kPhyMode: w[0] = 1; w[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x40; w[2] = st.state == 4 ? 0x8 : 0; return copy_out(rq, w, 12);
  case kSsid: if (st.state < 3) return ENOENT; return answer_bytes(rq, st.ssid, st.ssid_len);
  case kBssid: if (st.state < 3) return ENOENT; return answer_bytes(rq, st.bssid, 6);
  case kChannel: if (st.state < 2) return ENOENT; w[0] = 1; fill_channel(*reinterpret_cast<channel *>(out.raw + 4), st.freq_mhz); return copy_out(rq, w, 16);
  // macOS 26C5035r / 24A446 uses signed dBm RSSI bounds for auto-join; without them,
  // the wireless daemon keeps a positive threshold and rejects all negative dBm APs.
  case kRssiBounds: {
    if (rq.req_len < 16) return EINVAL;
    const int32_t bounds[4] = { 1, -127, 0, -80 };
    return copy_out(rq, bounds, sizeof bounds); }
  case kRssi: case kNoise: {   // {version, radios, unit (0: dBm), per chain[4], aggregate, extension per chain[4], its aggregate}
    if (type == kRssi && st.state != 4) return ENOENT;
    const uint32_t v = static_cast<uint32_t>(type == kRssi ? static_cast<int32_t>(st.signal_dbm) : -95);
    w[0] = 1; w[1] = 1; w[2] = 0; for (int i = 3; i < 13; i++) w[i] = v; return copy_out(rq, w, 13 * 4); }
  case kRate: return answer_value(rq, st.state == 4 ? 6 : 0);
  case kTxPower: return answer_value(rq, 15);
  case kDriverVersion: case kHardwareVersion: { const char *v = type == kDriverVersion ? "nativewifi 1" : "WCN7850"; strlcpy(reinterpret_cast<char *>(out.raw), v, 256); return copy_out(rq, out.raw, 256); }
  case kCountryCode: {
    char cc[4] = {'X', 'X', 0, 0};
    if (st.alpha2[0] && st.alpha2[1]) memcpy(cc, st.alpha2, 2);
    if (!rq.req_len || !rq.req_data) { memcpy(&rq.req_val, cc, 4); return 0; }
    return answer_bytes(rq, cc, 3);
  }   // the two letters and a NUL (the daemon asks with a 3-byte buffer)
  case kAssociateResult: return answer_value(rq, static_cast<uint32_t>(gAssocResult));
  case kSupportedChannels: case kHwSupportedChannels: {
    out.chans.version = 1; unsigned n = 0;
    for (; n < st.channels && n < 64; n++) {
      fill_channel(out.chans.list[n], st.channel_mhz[n]);
      out.chans.list[n].flags |= 0x80;
    }
    out.chans.count=n;
    return copy_out(rq,&out.chans,sizeof out.chans);
  }
  case kBeaconInfo: {
    if (rq.req_len!=sizeof(Beacon)) return EINVAL;
    {
        Guard guard;
        if (!online || !current.beacon.length || memcmp(current.bssid,status.bssid,6)) return ENOENT;
        memcpy(out.raw,&current.beacon,4+current.beacon.length);
    }
    return copy_out(rq,out.raw,sizeof(Beacon));
  }
  case kCurrentNetwork: case kScanResult: case kBeaconScanCache: {
    {
        Guard guard;
        if (type==kCurrentNetwork) {
            if (!online) return ENOENT;
            fill_result(out.res,current,rq.req_len);
        } else {
            unsigned &i=type==kScanResult?cursor:beaconCursor;
            if (i>=count) { i=0; return EIO; }
            fill_result(out.res,cache[i++],rq.req_len);
        }
    }
    return copy_out(rq,&out.res,sizeof out.res);
  }
  default: return EOPNOTSUPP;
  }
}

static unsigned reads, scanRequests, rejected, lastSet;
static int request(unsigned long cmd,apple80211req &rq)
{
    if (!lock || (cmd!=setCmd && cmd!=getCmd)) return ENXIO;
    bool write=cmd==setCmd;
    {
        Guard guard;
        ++requests;
        if (write) {
            ++sets;
            lastSet=rq.req_type;
            if (rq.req_type==kScanReq || rq.req_type==kScanReqMultiple) ++scanRequests;
        } else if (rq.req_type==kScanResult) ++reads;
    }
    int rc=write?set(rq):get(rq);
    if (write && rc) { Guard guard; ++rejected; }
    return rc;
}
void results(const Bss *records,unsigned n,const uint32_t *channels,unsigned nchan,const char *country)
{
    if (!lock) return;
    bool first;
    {
        Guard guard;
        first=!scans++;
        count=n<64?n:64;
        memcpy(cache,records,count*sizeof(Bss));
        cursor=beaconCursor=0;
        status.channels=nchan<64?nchan:64;
        memcpy(status.channel_mhz,channels,status.channels*4);
        memcpy(status.alpha2,country,2);
        status.state=0;
        requested=false;
        notify=true;
        delay=0;
    }
    if (first) {
        post_if_attached();
        post_driver_available(true);
    }
}
Action next(bool busy,bool associated,Profile &p,uint64_t now)
{
    if (!lock) return None;
    bool done=false,available=false;
    static uint64_t started;
    static unsigned pulse;
    static const uint32_t offsets[]={1000,3000,6000,15000,30000,60000};
    Action action=None;
    {
        Guard guard;
        if (sleeping) {
            parked=!busy;
            return busy?Leave:None;
        }
        if (!started) started=now;
        if (!busy && power && !pending && pulse<sizeof(offsets)/sizeof(*offsets)
            && now-started>=offsets[pulse]) {
            ++pulse;
            available=true;
            if (pulse>=4 && !scanRequests) requested=true;
        }
        if (notify && now>=delay) {
            notify=false;
            done=true;
            cursor=beaconCursor=0;
            seen=now;
        }
        if (retry && power && !busy && !pending && remembered.length) {
            if (retry==1) retry=now+3500;
            if (now>=retry) {
                retry=0;
                pending=true;
                queued=remembered;
                assocResult=kAssocPending;
            }
        }
        if (leave) {
            leave=false;
            action=Leave;
        } else if (pending && power && !busy) {
            p=queued;
            lapissta::eraseBytes(&queued,sizeof queued);
            pending=false;
            joining=true;
            status.state=2;
            action=Join;
        } else if (pending && associated) action=Leave;
        else if (requested && power) {
            if (busy || now-seen<2500) {
                if (!notify) { delay=now+200; notify=true; }
            } else {
                status.state=1;
                action=Scan;
            }
            requested=false;
        }
    }
    if (available) post_driver_available(true);
    if (done) post_event(kEvScanDone,nullptr,0);
    return action;
}
void finish(bool ok,const uint8_t *bssid,unsigned error)
{
    if (!lock) return;
    assoc_event27 event{};
    link_event link{};
    {
        Guard guard;
        joining=false;
        online=ok;
        status.state=ok?4:0;
        assocResult=ok?kAssocOk:(error==1?kAssocBadKey:error==5?kAssocTimeout:kAssocFailed);
        if (!ok) ++errors;
        event.result=assocResult;
        event.has_result=1;
        memcpy(event.attempts[0],bssid,6);
        if (ok) {
            memset(&current,0,sizeof current);
            for (unsigned i=0;i<count;i++) if (!memcmp(cache[i].bssid,bssid,6)) {
                current=cache[i];
                break;
            }
            status.ssid_len=current.ssid_len;
            memcpy(status.ssid,current.ssid,32);
            memcpy(status.bssid,bssid,6);
            status.freq_mhz=current.freq_mhz;
            status.signal_dbm=current.signal_dbm;
            link.rssi=current.signal_dbm;
            link.noise=uint16_t(-95);
            link.snr=link.rssi>-95?link.rssi+95:0;
        }
    }
    post_event(kEvAssocDone,&event,sizeof event);
    if (ok) {
        post_event(kEvSsidChanged,nullptr,0);
        post_event(kEvBssidChanged,nullptr,0);
        post_event(kEvLinkChanged,&link,sizeof link);
    }
}
void remember(const Profile &profile)
{
    if (!lock) return;
    Guard guard;
    if (!leave && !pending) {
        remembered=profile;
        memset(remembered.bssid,0,6);
        backoff=0;
    }
}
void down(bool unexpected,unsigned reason)
{
    if (!lock) return;
    {
        Guard guard;
        status.state=0;
        online=joining=false;
        if (unexpected && power && !pending && remembered.length && backoff<3) {
            ++backoff;
            retry=1;
            requested=true;
        }
    }
    link_event link{};
    link.down=1;
    link.involuntary=unexpected;
    link.reason=reason;
    post_event(kEvLinkChanged,&link,sizeof link);
    post_event(kEvSsidChanged,nullptr,0);
    post_event(kEvBssidChanged,nullptr,0);
}
// As in TB710FU 33959fa, keep teardown on the resident worker.
// Save the requested radio state separately from the temporary park.
static bool standby(bool entering)
{
    if (!lock) return false;
    Guard guard;
    if (sleeping==entering) return false;
    sleeping=entering;
    parked=false;
    requested=notify=false;
    if (entering) {
        pending=false;
        lapissta::eraseBytes(&queued,sizeof queued);
        retry=0;
    } else {
        requested=power;
        retry=power && remembered.length ? 1 : 0;
    }
    return true;
}
void report()
{
    if (!lock) return;
    Guard guard;
    printf("TB520FU WiFi: menu=%u/%u power=%u state=%u scans=%u aps=%u joins=%u leaves=%u errors=%u result=%u read=%u req=%u rejected=%u last=%u\n",
           requests,sets,power,status.state,scans,count,joins,leaves,errors,assocResult,reads,scanRequests,rejected,lastSet);
}
}
extern "C" bool lapis_menu_init()
{
    air::lock=IOLockAlloc();
    return air::lock!=nullptr;
}
extern "C" int lapis_ioctl(unsigned long cmd,void *data)
{
    if (!data) return EINVAL;
    auto &rq=*static_cast<air::apple80211req *>(data);
    rq.req_kernel=0;
    return air::request(cmd,rq);
}
extern "C" int lapis_user_request(unsigned long cmd,void *data,void *buf,uint32_t capacity)
{
    air::apple80211req rq;
    memcpy(&rq,data,sizeof rq);
    if (rq.req_len>capacity) return EINVAL;
    rq.req_kernel=1;
    rq.req_data=rq.req_len?reinterpret_cast<user_addr_t>(buf):0;
    int rc=air::request(cmd,rq);
    auto *reply=static_cast<air::apple80211req *>(data);
    reply->req_val=rq.req_val;
    reply->req_len=rq.req_len;
    return rc;
}

extern "C" void lapis_wifi_standby(bool entering)
{
    if (!air::standby(entering)) return;
    if (entering) {
        for (unsigned n=0;n<100;++n) {
            {
                air::Guard guard;
                if (air::parked) return;
            }
            IOSleep(10);
        }
        IOLog("lapis standby: WiFi park timeout\n");
    } else {
        bool enabled;
        { air::Guard guard; enabled=air::power; }
        if (enabled) air::post_driver_available(true);
    }
}
