// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f drivers/soc/wifi/Sm8750Wifi/
// WifiWmi.h and WifiAssoc.h. WCN7850 layout checked against Linux v6.16 ath12k.
#pragma once
#include "WifiRadioDefs.h"

namespace LapisWifi {
struct WmiWriter {
  uint8_t *buffer = nullptr;
  uint32_t capacity = 0, length = 0;
  bool overflow = false;
};

inline void wmiBegin(WmiWriter &w, uint8_t *buffer, uint32_t capacity, uint32_t command)
{
  w = WmiWriter{buffer, capacity, 0, false};
  if (!buffer || capacity < kWmiCmdHeaderBytes) {
    w.overflow = true;
    return;
  }
  const uint32_t header = command & kWmiCmdIdMask;
  for (unsigned i = 0; i < 4; ++i) buffer[i] = uint8_t(header >> (8 * i));
  w.length = kWmiCmdHeaderBytes;
}

inline uint32_t wmiEnd(const WmiWriter &w) { return w.overflow ? 0 : w.length; }

// A TLV of `bytes` (the value's length): the value, zeroed, or null when it would not fit. The length the header carries is
// the padded one, which is what the firmware's own host writes and what lets a reader that walks by the header's length land
// on the next TLV (a value that is not a whole number of words is padded with zeros).
inline uint8_t *wmiTlv(WmiWriter &w, uint32_t tag, uint32_t bytes)
{
  if (bytes > kWmiTlvLenMask) w.overflow = true;
  if (w.overflow) return nullptr;
  const uint32_t padded = (bytes + 3u) & ~3u;
  if (padded > kWmiTlvLenMask || padded + kWmiTlvHeaderBytes > w.capacity - w.length) {
    w.overflow = true;
    return nullptr;
  }
  uint8_t *at = w.buffer + w.length;
  const uint32_t header = (padded & kWmiTlvLenMask) | (tag & 0xffffu) << kWmiTlvTagShift;
  for (unsigned i = 0; i < 4; ++i) at[i] = uint8_t(header >> (8 * i));
  for (uint32_t i = 0; i < padded; ++i) at[kWmiTlvHeaderBytes + i] = 0;
  w.length += kWmiTlvHeaderBytes + padded;
  return at + kWmiTlvHeaderBytes;
}

// A structure's own TLV: its header counts only the words after it, which is how the firmware reads the structures that carry
// one (the initialisation command, the resource configuration, a virtual device, a scan).
inline uint8_t *wmiStruct(WmiWriter &w, uint32_t tag, uint32_t words)
{
  if (words > kWmiTlvLenMask / 4) w.overflow = true;
  return wmiTlv(w, tag, words * 4);
}

inline void wmiPut(uint8_t *at, uint32_t word, uint32_t value)
{
  if (!at) return;
  for (unsigned i = 0; i < 4; ++i) at[word * 4 + i] = uint8_t(value >> (8 * i));
}

inline uint32_t wmiGet(const uint8_t *at, uint32_t word)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < 4; ++i) v |= uint32_t(at[word * 4 + i]) << (8 * i);
  return v;
}

struct WmiTlvRef {
  uint32_t tag = 0, length = 0;
  const uint8_t *value = nullptr;
};

// The TLVs of an event's payload, one call each. False when there is nothing left or the next header lies about its length.
// The walk advances by exactly the length the header carries, as the firmware's own host does: a firmware that does not pad a
// value is then still read correctly, and one that does pad it counts the padding in the length.
inline bool wmiNext(const uint8_t *&at, uint32_t &left, WmiTlvRef &out)
{
  if (!at || left < kWmiTlvHeaderBytes) return false;
  const uint32_t header = wmiGet(at, 0);
  const uint32_t length = header & kWmiTlvLenMask;
  if (length + kWmiTlvHeaderBytes > left) return false;
  out.tag = header >> kWmiTlvTagShift;
  out.length = length;
  out.value = at + kWmiTlvHeaderBytes;
  at += kWmiTlvHeaderBytes + length;
  left -= kWmiTlvHeaderBytes + length;
  return true;
}

// The first TLV of a tag in an event's payload (the payload is what follows the 4-byte header).
inline const uint8_t *wmiFind(const uint8_t *payload, uint32_t length, uint32_t tag, uint32_t *size)
{
  const uint8_t *at = payload;
  uint32_t left = length;
  WmiTlvRef tlv;
  while (wmiNext(at, left, tlv))
    if (tlv.tag == tag) {
      if (size) *size = tlv.length;
      return tlv.value;
    }
  return nullptr;
}

inline uint32_t wmiEventId(const uint8_t *message, uint32_t length)
{
  return length < kWmiCmdHeaderBytes ? 0 : wmiGet(message, 0) & kWmiCmdIdMask;
}

struct WmiServiceReady {
  bool seen = false;
  uint32_t fwBuild = 0, phyCapability = 0, rfChains = 0, htCaps = 0, vhtCaps = 0, sysCaps = 0, memRequests = 0,
           scanChannels = 0, boardId = 0, supportedMacs = 0, dbsHwModes = 0, chainMask = 0, defaultHwMode = 0;
  uint32_t serviceBitmap[4] = {};
  bool bitmapSeen = false, heBitmapSeen = false, he = false;

  uint32_t hwMode = 0, phyMap = 0, hwModeConfig = 0;
  uint32_t regCap1 = 0, regCap2 = 0, regModes = 0;
  bool regCapsSeen = false;
  bool db2dbm = false;
};

// The fields this level needs, read by their place in the structure (a firmware that sends a shorter one is not a failure: what
// is missing stays zero and the log says so).
inline bool wmiParseServiceReady(WmiServiceReady &out, const uint8_t *payload, uint32_t length)
{
  uint32_t size = 0;
  const uint8_t *ev = wmiFind(payload, length, kWmiTagServiceReadyEvent, &size);
  if (!ev || size < 4 * 20) return false;
  out.seen = true;
  out.fwBuild = wmiGet(ev, 0);
  out.phyCapability = wmiGet(ev, 7);
  out.rfChains = wmiGet(ev, 9);
  out.htCaps = wmiGet(ev, 10);
  out.vhtCaps = wmiGet(ev, 11);
  out.sysCaps = wmiGet(ev, 15);
  out.memRequests = wmiGet(ev, 18);
  out.scanChannels = wmiGet(ev, 19);
  if (size >= 4 * 21) out.boardId = wmiGet(ev, 20);
  if (size >= 4 * 27) out.supportedMacs = wmiGet(ev, 26);
  if (size >= 4 * 29) out.dbsHwModes = wmiGet(ev, 28);
  if (size >= 4 * 30) out.chainMask = wmiGet(ev, 29);
  if (size >= 4 * 31) out.defaultHwMode = wmiGet(ev, 30);
  uint32_t bitmapSize = 0;
  const uint8_t *bitmap = wmiFind(payload, length, kWmiTagArrayUint32, &bitmapSize);
  // WMI_SERVICE_READY encodes 4 bits per 32-bit word (ath12k_wmi_service_bitmap_copy, wmi.c:679).
  out.heBitmapSeen = bitmap && bitmapSize >= 32 * 4;
  out.he = out.heBitmapSeen && (wmiGet(bitmap, kWmiSvc11ax / 4) & (1u << (kWmiSvc11ax % 4)));
  if (bitmap && bitmapSize >= 16) {
    for (unsigned i = 0; i < 4; ++i) out.serviceBitmap[i] = wmiGet(bitmap, i);
    out.bitmapSeen = true;
  }
  return true;
}
inline void wmiBuildResourceConfig(uint8_t *cfg, uint32_t chainMask, bool extReg)
{
  if (!cfg) return;
  const uint32_t chains = chainMask ? chainMask : 3u;
  wmiPut(cfg, 0, kWmiCfgNumVdevs);
  wmiPut(cfg, 1, kWmiCfgNumPeers);
  wmiPut(cfg, 2, kWmiCfgNumOffloadPeers);
  wmiPut(cfg, 3, kWmiCfgNumOffloadReorderBuffs);
  wmiPut(cfg, 4, kWmiCfgNumPeerKeys);
  wmiPut(cfg, 5, kWmiCfgNumTids);
  wmiPut(cfg, 6, kWmiCfgAstSkidLimit);
  wmiPut(cfg, 7, chains);
  wmiPut(cfg, 8, chains);
  wmiPut(cfg, 9, kWmiCfgRxTimeoutLoPri);
  wmiPut(cfg, 10, kWmiCfgRxTimeoutLoPri);
  wmiPut(cfg, 11, kWmiCfgRxTimeoutLoPri);
  wmiPut(cfg, 12, kWmiCfgRxTimeoutHiPri);
  wmiPut(cfg, 13, kWmiCfgDecapModeNativeWifi);
  wmiPut(cfg, 14, kWmiCfgScanMaxPending);
  wmiPut(cfg, 15, kWmiCfgBmissOffloadMaxVdev);
  wmiPut(cfg, 16, kWmiCfgRoamOffloadMaxVdev);
  wmiPut(cfg, 17, kWmiCfgRoamOffloadMaxApProfiles);
  wmiPut(cfg, 21, kWmiCfgTxDbgLogSize);
  wmiPut(cfg, 26, kWmiCfgVowConfig);
  wmiPut(cfg, 27, kWmiCfgGtkOffloadMaxVdev);
  wmiPut(cfg, 28, kWmiCfgNumMsduDesc);
  wmiPut(cfg, 29, kWmiCfgMaxFragEntries);
  wmiPut(cfg, 30, kWmiCfgNumTdlsVdevs);
  wmiPut(cfg, 31, kWmiCfgNumTdlsConnTableEntries);
  wmiPut(cfg, 32, kWmiCfgBeaconTxOffloadMaxVdev);
  wmiPut(cfg, 33, kWmiCfgNumMulticastFilterEntries);
  wmiPut(cfg, 34, kWmiCfgNumWowFilters);
  wmiPut(cfg, 43, kWmiCfgFlag1);
  wmiPut(cfg, 53, kWmiCfgUsePdevId);
  wmiPut(cfg, 56, kWmiCfgPeerMapUnmapVersion);
  wmiPut(cfg, 67, kWmiCfgFlags2);
  // ath12k_wmi_copy_resource_config: only announce extended rules if
  // service 281 was offered. WCN7850 has no REO QREF service.
  if (extReg) wmiPut(cfg, 68, 1u << 4);
}

// The initialisation command: the fixed structure (its host interface versions are all zero, which is what this firmware's own
// host sends), the resource configuration, and an empty array of memory chunks (this chip's firmware asks for none; a firmware
// that does ask is a failure of this level, reported by the owner, since nothing here may hand it memory it did not plan for).
inline uint32_t wmiBuildInit(WmiWriter &w, uint8_t *buffer, uint32_t capacity, uint32_t chainMask, bool extReg)
{
  wmiBegin(w, buffer, capacity, kWmiCmdInit);
  uint8_t *fixed = wmiStruct(w, kWmiTagInitCmd, 7);   // six words of interface version, then the number of memory chunks
  if (fixed) wmiPut(fixed, 6, 0);
  uint8_t *cfg = wmiStruct(w, kWmiTagResourceConfig, kWmiResourceConfigWords);
  wmiBuildResourceConfig(cfg, chainMask, extReg);
  (void)wmiTlv(w, kWmiTagArrayStruct, 0);             // no memory chunks
  return wmiEnd(w);
}

struct WmiReady {
  bool seen = false;
  uint8_t mac[6] = {};
  uint8_t extraMac[6] = {};      // the first of the addresses the array behind the event carries, when there is one
  bool extraMacSeen = false;
  uint32_t status = 0, dscpTables = 0, extraMacs = 0, totalPeers = 0, maxAstIndex = 0;
};

// An address is usable for a virtual device when it is neither all zeros nor a group address (bit 0 of its first byte).
inline bool wmiMacUsable(const uint8_t *mac)
{
  if (!mac || (mac[0] & 1)) return false;
  for (unsigned i = 0; i < 6; ++i)
    if (mac[i]) return true;
  return false;
}
inline bool wmiParseReady(WmiReady &out, const uint8_t *payload, uint32_t length)
{
  uint32_t size = 0;
  const uint8_t *ev = wmiFind(payload, length, kWmiTagReadyEvent, &size);
  if (!ev || size < 4 * 13) return false;
  out.seen = true;
  for (unsigned i = 0; i < 6; ++i) out.mac[i] = ev[24 + i];
  out.status = wmiGet(ev, 8);
  out.dscpTables = wmiGet(ev, 9);
  out.extraMacs = wmiGet(ev, 10);
  out.totalPeers = wmiGet(ev, 11);
  if (size >= 4 * 14) out.maxAstIndex = wmiGet(ev, 13);
  // Behind the event the firmware may carry an array of addresses (as many as word 10 says). This chip's own host only uses
  // them when it has more than one radio, but on this unit the event's own address is all zeros and one such address is

  if (out.extraMacs) {
    uint32_t arraySize = 0;
    const uint8_t *array = wmiFind(payload, length, kWmiTagArrayFixedStruct, &arraySize);
    if (array && arraySize >= 8) {
      for (unsigned i = 0; i < 6; ++i) out.extraMac[i] = array[i];
      out.extraMacSeen = wmiMacUsable(out.extraMac);
    }
  }
  return true;
}

// The fixed structure is eleven words (identifier, type, subtype, the MAC address and its padding, how many stream entries
// follow, the radio, and four the host leaves zero), then one stream entry per band.
inline uint32_t wmiBuildVdevCreateTyped(WmiWriter &w, uint8_t *buffer, uint32_t capacity, uint32_t vdevId, uint32_t type,
                                        uint32_t subtype, const uint8_t *mac, uint32_t pdevId, uint32_t chains)
{
  wmiBegin(w, buffer, capacity, kWmiCmdVdevCreate);
  uint8_t *cmd = wmiStruct(w, kWmiTagVdevCreateCmd, 11);
  if (cmd) {
    wmiPut(cmd, 0, vdevId);
    wmiPut(cmd, 1, type);
    wmiPut(cmd, 2, subtype);
    for (unsigned i = 0; i < 6; ++i) cmd[3 * 4 + i] = mac ? mac[i] : 0;
    wmiPut(cmd, 5, kWmiBandCount);
    wmiPut(cmd, 6, pdevId);
    wmiPut(cmd, 9, 0);                            // the statistics identifier is not valid
    wmiPut(cmd, 10, kWmiVdevStatsIdInvalid);
  }
  // One stream entry per band inside an array of structures; each entry carries its own TLV header, as a structure in an array
  // of structures does.
  uint8_t *array = wmiTlv(w, kWmiTagArrayStruct, kWmiBandCount * 4 * 4);
  if (array)
    for (uint32_t band = 0; band < kWmiBandCount; ++band) {
      uint8_t *entry = array + band * 16;
      const uint32_t header = 3 * 4 | (uint32_t(kWmiTagVdevTxrxStreams) & 0xffffu) << kWmiTlvTagShift;
      for (unsigned i = 0; i < 4; ++i) entry[i] = uint8_t(header >> (8 * i));
      wmiPut(entry + 4, 0, band);
      wmiPut(entry + 4, 1, chains ? chains : 1);
      wmiPut(entry + 4, 2, chains ? chains : 1);
    }
  return wmiEnd(w);
}

inline uint32_t wmiBuildVdevCreate(WmiWriter &w, uint8_t *buffer, uint32_t capacity, uint32_t vdevId, const uint8_t *mac,
                                   uint32_t pdevId, uint32_t chains)
{
  return wmiBuildVdevCreateTyped(w, buffer, capacity, vdevId, kWmiVdevTypeStation, kWmiVdevSubtypeNone, mac, pdevId, chains);
}

struct WmiScanRequest {
  uint32_t scanId = kWmiScanId, requestorId = kWmiScanRequestorId, vdevId = 0;
  uint32_t channels[kAssocChannelCount] = {};
  uint32_t channelCount = 0;
  uint32_t dwellActiveMs = kWmiScanDwellActiveMs, dwellPassiveMs = kWmiScanDwellPassiveMs;
  uint32_t maxScanTimeMs = kWmiScanMaxTimeMs;
};

// The channel list this level scans: the 2.4 GHz band, then the 5 GHz band's channels that need no radar detection.
inline uint32_t wmiBuildStartScan(WmiWriter &w, uint8_t *buffer, uint32_t capacity, const WmiScanRequest &request)
{
  if (!request.channelCount || request.channelCount > kAssocChannelCount) return 0;
  wmiBegin(w, buffer, capacity, kWmiCmdStartScan);
  uint8_t *cmd = wmiStruct(w, kWmiTagStartScanCmd, kWmiStartScanWords);
  if (cmd) {
    wmiPut(cmd, 0, request.scanId);
    wmiPut(cmd, 1, request.requestorId);
    wmiPut(cmd, 2, request.vdevId);
    wmiPut(cmd, 3, kWmiScanPriorityZero);
    wmiPut(cmd, 4, kWmiScanEvStarted | kWmiScanEvCompleted | kWmiScanEvBssChannel | kWmiScanEvForeignChannel |
                       kWmiScanEvDequeued | kWmiScanEvStartFailed);
    wmiPut(cmd, 5, request.dwellActiveMs);
    wmiPut(cmd, 6, request.dwellPassiveMs);
    wmiPut(cmd, 7, kWmiScanMinRestMs);
    wmiPut(cmd, 8, kWmiScanMaxRestMs);
    wmiPut(cmd, 12, request.maxScanTimeMs);
    wmiPut(cmd, 13, kWmiScanProbeDelayMs);
    wmiPut(cmd, 14, kWmiScanFlagPassive | kWmiScanFlagChanStatEvent);
    wmiPut(cmd, 16, request.channelCount);
    wmiPut(cmd, 17, 1); // broadcast BSSID, no directed names or probe IEs
    wmiPut(cmd, 35, kWmiScanDwellActive2GhzMs);   // none of its own for the 2.4 GHz band: it takes the general one
    wmiPut(cmd, 36, kWmiScanDwell6GhzMs);         // and the 6 GHz band's two, which this scan never reaches
    wmiPut(cmd, 37, kWmiScanDwell6GhzMs);
  }
  uint8_t *channels = wmiTlv(w, kWmiTagArrayUint32, request.channelCount * 4);
  if (channels)
    for (uint32_t i = 0; i < request.channelCount; ++i) wmiPut(channels, i, request.channels[i]);
  wmiTlv(w, kWmiTagArrayFixedStruct, 0);
  uint8_t *bssid = wmiTlv(w, kWmiTagArrayFixedStruct, 8);   // one address entry: six bytes and two of padding
  if (bssid)
    for (unsigned i = 0; i < 6; ++i) bssid[i] = 0xff;
  wmiTlv(w, kWmiTagArrayByte, 0);
  return wmiEnd(w);
}
struct WmiScanEvent {
  uint32_t type = 0, reason = 0, freq = 0, requestorId = 0, scanId = 0, vdevId = 0, tsfTimestamp = 0;
};

inline bool wmiParseScanEvent(WmiScanEvent &out, const uint8_t *payload, uint32_t length)
{
  uint32_t size = 0;
  const uint8_t *ev = wmiFind(payload, length, kWmiTagScanEvent, &size);
  if (!ev || size < 4 * 6) return false;
  out.type = wmiGet(ev, 0);
  out.reason = wmiGet(ev, 1);
  out.freq = wmiGet(ev, 2);
  out.requestorId = wmiGet(ev, 3);
  out.scanId = wmiGet(ev, 4);
  out.vdevId = wmiGet(ev, 5);
  out.tsfTimestamp = size >= 4 * 7 ? wmiGet(ev, 6) : 0;
  return true;
}
struct WmiMgmtRx {
  uint32_t channel = 0, snr = 0, rate = 0, phyMode = 0, bytes = 0, status = 0, flags = 0, freq = 0;
  uint32_t tsfDelta = 0, pdevId = 0;
  uint64_t rxTsf = 0;
  bool hasTsf = false;
  int32_t rssi = 0;          // the header's own word, kept for the log
  int32_t signalDbm = 0;     // the signal-to-noise ratio plus the noise floor: what a list shows
  const uint8_t *frame = nullptr;
};

// The management frame of a scan result: its header and then the frame itself.
inline bool wmiParseMgmtRx(WmiMgmtRx &out, const uint8_t *payload, uint32_t length)
{
  uint32_t size = 0;
  const uint8_t *hdr = wmiFind(payload, length, kWmiTagMgmtRxHeader, &size);
  if (!hdr || size < 4 * 12) return false;
  out.channel = wmiGet(hdr, 0);
  out.snr = wmiGet(hdr, 1);
  out.rate = wmiGet(hdr, 2);
  out.phyMode = wmiGet(hdr, 3);
  out.bytes = wmiGet(hdr, 4);
  out.status = wmiGet(hdr, 5);
  out.flags = wmiGet(hdr, 10);
  out.rssi = int32_t(wmiGet(hdr, 11));
  out.tsfDelta = size >= 4 * 13 ? wmiGet(hdr, 12) : 0;
  if (size >= 4 * 15) {
    out.rxTsf = uint64_t(wmiGet(hdr, 13)) | (uint64_t(wmiGet(hdr, 14)) << 32);
    out.hasTsf = true;
  } else {
    out.rxTsf = 0;
    out.hasTsf = false;
  }
  out.pdevId = size >= 4 * 16 ? wmiGet(hdr, 15) : 0;
  out.freq = size >= 4 * 17 ? wmiGet(hdr, 16) : 0;
  if (out.snr > 255) return false;
  out.signalDbm = int32_t(out.snr) + kNoiseFloorDbm;
  uint32_t frameBytes = 0;
  const uint8_t *frame = wmiFind(payload, length, kWmiTagArrayByte, &frameBytes);
  if (!frame || !out.bytes || out.bytes > frameBytes) return false;
  out.frame = frame;
  return true;
}
struct RegRule {
  uint32_t startKhz = 0, endKhz = 0;   // the event carries MHz; these are kept as the event gives them
  uint32_t maxBwMhz = 0;
  int32_t powerDbm = 0;
  uint32_t flags = 0;
};

struct RegDomain {
  bool seen = false, extended = false;
  uint32_t status = 0, pdevId = 0, country = 0, numPhy = 0, countryId = 0, domainCode = 0, dfsRegion = 0, phyBitmap = 0;
  uint32_t minBw24 = 0, maxBw24 = 0, minBw5 = 0, maxBw5 = 0, rules24 = 0, rules5 = 0;
  RegRule rule[kRegRulesMax * 2];
  uint32_t ruleCount = 0, rulesDropped = 0;
  char alpha2[3] = {};
};

// The event's fourteen common words, then its rules. A rule's words: start (15:0) and end (31:16) frequency in MHz; the
// largest bandwidth (15:0), the power in dBm (23:16) and the antenna gain (31:24); the flags (15:0). The extended form has one
// word more per rule, and its header is longer — both are read by taking the rule array as the array of structures it is.
inline bool regParse(RegDomain &out, const uint8_t *payload, uint32_t length, bool extended)
{
  const uint32_t tag = extended ? uint32_t(kWmiTagRegChanListCcExtEvent) : uint32_t(kWmiTagRegChanListCcEvent);
  uint32_t size = 0;
  const uint8_t *ev = wmiFind(payload, length, tag, &size);
  if (!ev || size < kRegEventWords * 4) return false;
  out = {};
  out.seen = true;
  out.extended = extended;
  out.status = wmiGet(ev, 0);
  out.pdevId = wmiGet(ev, 1);
  out.country = wmiGet(ev, 2);
  out.numPhy = wmiGet(ev, 3);
  out.countryId = wmiGet(ev, 4);
  out.domainCode = wmiGet(ev, 5);
  out.dfsRegion = wmiGet(ev, 6);
  out.phyBitmap = wmiGet(ev, 7);
  out.minBw24 = wmiGet(ev, 8);
  out.maxBw24 = wmiGet(ev, 9);
  out.minBw5 = wmiGet(ev, 10);
  out.maxBw5 = wmiGet(ev, 11);
  out.rules24 = wmiGet(ev, 12);
  out.rules5 = wmiGet(ev, 13);
  // The country is two characters in the low half of its word (a domain with none leaves them zero).
  const uint32_t a = out.country & 0xffu, b = (out.country >> 8) & 0xffu;
  out.alpha2[0] = (a >= 0x20 && a < 0x7f) ? char(a) : '?';
  out.alpha2[1] = (b >= 0x20 && b < 0x7f) ? char(b) : '?';
  out.alpha2[2] = 0;
  // The rules: an array of structures, each with its own header. The count the event gives is believed only as far as the
  // array really reaches (a firmware that says more rules than it sent must not walk us off the message).
  if (out.rules24 > kRegRulesMax || out.rules5 > kRegRulesMax) return false;
  const uint32_t wantRules = out.rules24 + out.rules5;
  uint32_t arraySize = 0;
  const uint8_t *array = wmiFind(payload, length, kWmiTagArrayStruct, &arraySize);
  if (!array || !wantRules) return true;
  const uint32_t words = extended ? kRegRuleExtWords : kRegRuleWords;
  const uint32_t stride = kWmiTlvHeaderBytes + words * 4;
  for (uint32_t i = 0; i < wantRules; ++i) {
    if ((i + 1) * stride > arraySize) {
      out.rulesDropped = wantRules - i;
      break;
    }
    const uint32_t header = wmiGet(array + i * stride, 0);
    // WCN7850 build 1103006c uses legacy tag 0x260 with extended
    // four-word rules inside 0x3aa. The outer event determines the stride.
    const unsigned ruleTag = header >> 16;
    if ((header & kWmiTlvLenMask) != words*4 ||
        (ruleTag != 0x260 && !(extended && ruleTag == 0x3a9))) return false;
    const uint8_t *at = array + i * stride + kWmiTlvHeaderBytes;
    if (out.ruleCount == sizeof out.rule / sizeof out.rule[0]) {
      out.rulesDropped = wantRules - i;
      break;
    }
    RegRule &rule = out.rule[out.ruleCount++];
    const uint32_t freq = wmiGet(at, 0), power = wmiGet(at, 1), flags = wmiGet(at, 2);
    rule.startKhz = freq & 0xffffu;
    rule.endKhz = (freq >> 16) & 0xffffu;
    rule.maxBwMhz = power & 0xffffu;
    rule.powerDbm = int32_t(int8_t((power >> 16) & 0xffu));
    rule.flags = flags & 0xffffu;
  }
  return true;
}
struct RegChannel {
  uint32_t freq = 0;
  bool indoor = false, passive = false, radar = false, allowed = false;
  int32_t powerDbm = 20;
  uint32_t maxBwMhz = 20;
};

inline bool regChannel(const RegDomain &reg, uint32_t freq, RegChannel &out)
{
  out = {};
  out.freq = freq;
  const uint32_t low = freq - 10, high = freq + 10;
  for (uint32_t i = 0; i < reg.ruleCount; ++i) {
    const RegRule &rule = reg.rule[i];
    if (low < rule.startKhz || high > rule.endKhz) continue;
    if (rule.flags & (kRegRuleFlagDisabled | kRegRuleFlagNo20Mhz)) return false;
    out.allowed = true;
    out.indoor = (rule.flags & kRegRuleFlagIndoorOnly) != 0;
    out.radar = (rule.flags & kRegRuleFlagRadar) != 0;
    // A channel the domain forbids transmitting on first (no initiating radiation) is a passive one, and so is a radar
    // channel: a station may listen there but must not speak before it has heard a beacon.
    out.passive = out.radar || (rule.flags & kRegRuleFlagNoIr) != 0;
    out.powerDbm = rule.powerDbm;
    out.maxBwMhz = rule.maxBwMhz;
    return true;
  }
  return false;
}
struct ChanListEntry {
  uint32_t freq = 0, info = 0, reg1 = 0, reg2 = 0;
};

struct ChanList {
  ChanListEntry entry[kWmiChanListMax];
  uint32_t count = 0, left24 = 0, left5 = 0, passive = 0, radar = 0;
};

inline uint32_t chanInfoWord(const RegChannel &channel, uint32_t mode)
{
  uint32_t info = mode & kWmiChanInfoModeMask;
  if (channel.passive) info |= kWmiChanInfoPassive;
  if (channel.radar) info |= kWmiChanInfoDfs;
  // The passive survey uses legacy 20 MHz channels.
  return info;
}

// The regulatory event turned into the channel list: every channel of WifiHw.h its rules allow. The powers go in in half dBm,
// which is the unit of this command (a started device's own are whole dBm).
inline void chanListBuild(ChanList &list, const RegDomain &reg, bool with5GHz)
{
  list = ChanList{};
  for (unsigned band = 0; band < 2; ++band) {
    if (band == 1 && !with5GHz) break;
    const uint32_t *channels = band ? kScanChannels5 : kScanChannels24;
    const unsigned count = band ? unsigned(sizeof kScanChannels5 / sizeof kScanChannels5[0])
                                : unsigned(sizeof kScanChannels24 / sizeof kScanChannels24[0]);
    for (unsigned i = 0; i < count; ++i) {
      RegChannel channel;
      if (!regChannel(reg, channels[i], channel) || !channel.allowed) {
        if (band) ++list.left5;
        else ++list.left24;
        continue;
      }
      if (list.count == kWmiChanListMax) {
        if (band) ++list.left5;
        else ++list.left24;
        continue;
      }
      ChanListEntry &entry = list.entry[list.count++];
      if (channel.radar || channel.maxBwMhz < 20) { --list.count; continue; }
      channel.passive = true;
      entry.freq = channel.freq;
      entry.info = chanInfoWord(channel, band ? kWmiModeLegacy5 : kWmiModeLegacy24);
      const uint32_t halfDbm = uint32_t(uint8_t(channel.powerDbm * 2));
      entry.reg1 = halfDbm << 8 | halfDbm << 16;   // the largest and the regulatory power; the least stays zero
      entry.reg2 = halfDbm << 8;                   // the antenna gain stays zero, the largest transmit power is the same
      if (channel.passive) ++list.passive;
      if (channel.radar) ++list.radar;
    }
  }
}

// The command: the fixed structure (how many channels, the flags, the radio), then an array of channel structures, each with
// its own header and six words.
inline uint32_t assocBuildChanList(WmiWriter &w, uint8_t *buffer, uint32_t capacity, const ChanList &list, bool append)
{
  wmiBegin(w, buffer, capacity, kWmiCmdScanChanList);
  uint8_t *cmd = wmiStruct(w, kWmiTagScanChanListCmd, 3);
  if (cmd) {
    wmiPut(cmd, 0, list.count);
    wmiPut(cmd, 1, append ? kWmiChanListAppend : 0u);
    wmiPut(cmd, 2, kWmiPdevIdSoc);
  }
  const uint32_t stride = kWmiTlvHeaderBytes + kWmiChannelWords * 4;
  uint8_t *array = wmiTlv(w, kWmiTagArrayStruct, list.count * stride);
  if (array)
    for (uint32_t i = 0; i < list.count; ++i) {
      uint8_t *at = array + i * stride;
      const uint32_t header = kWmiChannelWords * 4 | (uint32_t(kWmiTagChannel) & 0xffffu) << kWmiTlvTagShift;
      for (unsigned k = 0; k < 4; ++k) at[k] = uint8_t(header >> (8 * k));
      uint8_t *fields = at + kWmiTlvHeaderBytes;
      wmiPut(fields, 0, list.entry[i].freq);
      wmiPut(fields, 1, list.entry[i].freq);   // the first centre frequency: a 20 MHz channel is its own
      wmiPut(fields, 2, 0);
      wmiPut(fields, 3, list.entry[i].info);
      wmiPut(fields, 4, list.entry[i].reg1);
      wmiPut(fields, 5, list.entry[i].reg2);
    }
  return wmiEnd(w);
}
inline uint32_t assocBuildSetHwMode(WmiWriter &w, uint8_t *buffer, uint32_t capacity, uint32_t mode)
{
  wmiBegin(w, buffer, capacity, kWmiCmdPdevSetHwMode);
  uint8_t *cmd = wmiStruct(w, kWmiTagPdevSetHwModeCmd, 3);
  if (cmd) {
    wmiPut(cmd, 0, kWmiPdevIdSoc);
    wmiPut(cmd, 1, mode);
    wmiPut(cmd, 2, 0);
  }
  return wmiEnd(w);
}
}
