// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f Sm8750Wifi/WifiHw.h. WCN7850 register map from Linux v6.16 ath12k.
#pragma once
#include <stddef.h>
#include <stdint.h>
#if __has_include(<new>)
#include <new>
#else
void *operator new(size_t, void *) noexcept;
#endif

namespace lapissta {
constexpr uint32_t kMsiVectorDp = 3;
enum {
  Sm8750WifiSecOpen = 0,
  Sm8750WifiSecWpa2Psk = 1,
  Sm8750WifiSecSae = 2,
  Sm8750WifiSecWpa2Enterprise = 3,
  Sm8750WifiSecWpa2EnterpriseSha256 = 4,
};
enum { Sm8750WifiProfileBssid = 1u << 0, Sm8750WifiProfileMac = 1u << 1 };

static inline int sm8750_wifi_security_is_enterprise(uint8_t security)
{
  return security == Sm8750WifiSecWpa2Enterprise || security == Sm8750WifiSecWpa2EnterpriseSha256;
}

template <class T>
inline void renew(T &x)
{
  x.~T();
  ::new (static_cast<void *>(&x)) T();
}
constexpr uint32_t kUnitReo = 0x00a38000, kUnitTcl = 0x00a44000, kUnitWbm = 0x00a34000;
constexpr uint32_t kUnitCe0Src = 0x01b80000, kUnitCe0Dst = 0x01b81000, kUnitCe1Src = 0x01b82000, kUnitCe1Dst = 0x01b83000;
constexpr uint32_t kReo1RingHp = 0x3048, kReo2RingHp = 0x3050, kReoSw0RingHp = 0x3088, kReoCmdHp = 0x3020, kSw2ReoHp = 0x3028,
                   kReoStatusHp = 0x30a8;
constexpr uint32_t kTcl1RingHp = 0x2000, kTcl2RingHp = 0x2008, kTclRingHp = 0x2028, kTclStatusHp = 0x2048;
constexpr uint32_t kWbmIdleLinkHp = 0x30b8, kWbmSwReleaseHp = 0x3010, kWbm0ReleaseHp = 0x30c8, kWbm1ReleaseHp = 0x30d0;
constexpr uint32_t kRingBaseMsb = 0x04, kRingId = 0x08, kRingMisc = 0x10;
constexpr uint32_t kSrcRingTpAddrLo = 0x1c, kSrcRingTpAddrHi = 0x20, kSrcRingConsumerInt0 = 0x30, kSrcRingConsumerInt1 = 0x34;
constexpr uint32_t kDstRingHpAddrLo = 0x14, kDstRingHpAddrHi = 0x18, kDstRingProducerInt = 0x24;
constexpr uint32_t kRingMsiAddrLo = 0x48, kRingMsiAddrHi = 0x4c, kRingMsiData = 0x50, kRingMsiEnable = 1u << 8;
constexpr uint32_t kRingIntTimerShift = 16, kDstRingIntTimerUnitShift = 3;
constexpr uint32_t kCeStatusIrqUs = 4096;
constexpr uint32_t kDpRxIrqEntries = 128, kDpRxIrqUs = 500, kDpTxIrqEntries = 256, kDpTxIrqUs = 1000, kDpErrIrqUs = 256;
constexpr uint32_t kRingBaseMsbAddrHi = 0xffu, kRingBaseMsbSizeShift = 8, kRingBaseMsbSizeMask = 0xfffffu;
constexpr uint32_t kCeRingSizeMaxWords = 0xffffu;   // what a copy-engine ring's size field takes, narrower than the field
constexpr uint32_t kRingIdEntrySizeMask = 0xffu, kRingIdRingIdShift = 8;
constexpr uint32_t kRingMiscEnable = 1u << 6, kRingMiscLoopCountDisable = 1u << 1;
constexpr uint32_t kRingAddrLowMask = 0xffffffffu, kRingAddrHiShift = 32;
constexpr uint32_t kWmiCmdHeaderBytes = 4, kWmiTlvHeaderBytes = 4;
constexpr uint32_t kWmiCmdIdMask = 0xffffffu;
constexpr uint32_t kWmiTlvLenMask = 0xffffu, kWmiTlvTagShift = 16;
enum WmiCommand : uint32_t {
  kWmiCmdInit = 0x00001, kWmiCmdStartScan = 0x03001, kWmiCmdStopScan = 0x03002, kWmiCmdScanChanList = 0x03003,
  kWmiCmdPdevSetParam = 0x04003, kWmiCmdPdevSetHwMode = 0x0401e, kWmiCmdVdevCreate = 0x05001, kWmiCmdVdevDelete = 0x05002,
};
enum WmiEvent : uint32_t {
  kWmiEvtServiceReady = 0x00001, kWmiEvtReady = 0x00002, kWmiEvtServiceAvailable = 0x00003, kWmiEvtScan = 0x03001,
  kWmiEvtChanInfo = 0x04002, kWmiEvtServiceReadyExt = 0x04009, kWmiEvtPdevSetHwModeResp = 0x04010,
  kWmiEvtServiceReadyExt2 = 0x04022, kWmiEvtVdevDeleteResp = 0x05006, kWmiEvtMgmtRx = 0x07001, kWmiEvtDebugMessage = 0x1d003,
  kWmiEvtDiag = 0x1d011, kWmiEvtRegChanListCc = 0x3a001, kWmiEvtRegChanListCcExt = 0x3a003,
};
enum WmiTag : uint32_t {
  kWmiTagArrayUint32 = 0x010, kWmiTagArrayByte = 0x011, kWmiTagArrayStruct = 0x012, kWmiTagArrayFixedStruct = 0x013,
  kWmiTagServiceReadyEvent = 0x020, kWmiTagHalRegCapabilities = 0x021, kWmiTagHostMemRequest = 0x022, kWmiTagReadyEvent = 0x023,
  kWmiTagScanEvent = 0x024, kWmiTagMgmtRxHeader = 0x02c, kWmiTagInitCmd = 0x04a, kWmiTagResourceConfig = 0x04b,
  kWmiTagHostMemoryChunk = 0x04c, kWmiTagStartScanCmd = 0x04d, kWmiTagStopScanCmd = 0x04e, kWmiTagChannel = 0x050,
  kWmiTagPdevSetParamCmd = 0x052, kWmiTagVdevCreateCmd = 0x056, kWmiTagVdevDeleteCmd = 0x057,
  kWmiTagVdevTxrxStreams = 0x19b, kWmiTagServiceReadyExtEvent = 0x1ac, kWmiTagVdevDeleteRespEvent = 0x1c2,
  kWmiTagPdevSetHwModeCmd = 0x203, kWmiTagPdevSetHwModeResp = 0x206, kWmiTagMacPhyCapabilities = 0x210,
  kWmiTagHwModeCapabilities = 0x211, kWmiTagSocMacPhyHwModeCaps = 0x212, kWmiTagHalRegCapabilitiesExt = 0x213,
  kWmiTagSocHalRegCapabilities = 0x214, kWmiTagServiceAvailableEvent = 0x22f,
  kWmiTagPdevBandToMac = 0x24b, kWmiTagHeRateSet = 0x285,
  kWmiTagServiceReadyExt2Event = 0x334, kWmiTagMacPhyCapabilitiesExt = 0x36f,
};
constexpr uint32_t kWmiSvc11ax = 98;
constexpr uint32_t kWmiSvcDb2Dbm = 178, kWmiSvcExtFirst = 128;
constexpr uint32_t kWmiResourceConfigWords = 72;
constexpr uint32_t kWmiCfgNumVdevs = 4, kWmiCfgNumPeers = 16, kWmiCfgNumTids = 32, kWmiCfgNumOffloadPeers = 3,
                   kWmiCfgNumOffloadReorderBuffs = 3, kWmiCfgNumPeerKeys = 2, kWmiCfgAstSkidLimit = 16,
                   kWmiCfgRxTimeoutLoPri = 100, kWmiCfgRxTimeoutHiPri = 40, kWmiCfgDecapModeNativeWifi = 1,
                   kWmiCfgScanMaxPending = 4, kWmiCfgBmissOffloadMaxVdev = 3, kWmiCfgRoamOffloadMaxVdev = 3,
                   kWmiCfgRoamOffloadMaxApProfiles = 8, kWmiCfgTxDbgLogSize = 1024, kWmiCfgVowConfig = 0,
                   kWmiCfgGtkOffloadMaxVdev = 2, kWmiCfgNumMsduDesc = 0x400, kWmiCfgMaxFragEntries = 0xa,
                   kWmiCfgNumTdlsVdevs = 1, kWmiCfgNumTdlsConnTableEntries = 8, kWmiCfgBeaconTxOffloadMaxVdev = 2,
                   kWmiCfgNumMulticastFilterEntries = 0x20, kWmiCfgNumWowFilters = 0x16, kWmiCfgRxBatchmode = 1,
                   kWmiCfgPeerMapUnmapVersion = 1, kWmiCfgUsePdevId = 1;
constexpr uint32_t kWmiCfgFlag1 = (1u << 5) | (1u << 18);
constexpr uint32_t kWmiCfgFlags2 = (1u << 9) | (1u << 18);
constexpr uint32_t kWmiMaxMemRequests = 32;       // how many the firmware may ask for in its service-ready event
constexpr uint32_t kWmiPdevIdSoc = 0;
constexpr uint32_t kWmiVdevTypeStation = 2, kWmiVdevSubtypeNone = 0;
constexpr uint32_t kWmiBandCount = 2;             // the stream entries a virtual device carries: 2.4 GHz and 5 GHz
constexpr uint32_t kWmiVdevStatsIdInvalid = 0xff;
constexpr uint32_t kWmiStartScanWords = 39;       // the start-scan structure's words after its TLV header
constexpr uint32_t kWmiStopScanOne = 0;           // stop the scan of this identifier (and not every scan of the radio)
constexpr uint32_t kWmiScanId = 0xa000, kWmiScanRequestorId = 1;
constexpr uint32_t kWmiScanPriorityZero = 0;
constexpr uint32_t kWmiScanFlagPassive = 0x1, kWmiScanFlagChanStatEvent = 0x10, kWmiScanFlagFilterProbeReq = 0x20;
constexpr uint32_t kWmiScanDwellActiveMs = 50, kWmiScanDwellPassiveMs = 150, kWmiScanMinRestMs = 50,
                   kWmiScanMaxRestMs = 500, kWmiScanProbeDelayMs = 5, kWmiScanMaxTimeMs = 20000;
constexpr uint32_t kWmiScanDwellActive2GhzMs = 0, kWmiScanDwell6GhzMs = 70;
enum WmiScanEventType : uint32_t {
  kWmiScanEvStarted = 1u << 0, kWmiScanEvCompleted = 1u << 1, kWmiScanEvBssChannel = 1u << 2,
  kWmiScanEvForeignChannel = 1u << 3, kWmiScanEvDequeued = 1u << 4, kWmiScanEvPreempted = 1u << 5,
  kWmiScanEvStartFailed = 1u << 6, kWmiScanEvRestarted = 1u << 7, kWmiScanEvForeignChannelExit = 1u << 8,
};
enum WmiScanReason : uint32_t {
  kWmiScanReasonCompleted = 0, kWmiScanReasonCancelled = 1, kWmiScanReasonPreempted = 2, kWmiScanReasonTimedOut = 3,
  kWmiScanReasonInternalFailure = 4,
};
constexpr uint32_t kScanChannels24[] = {2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472};
constexpr uint32_t kScanChannels5[] = {5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825};
constexpr unsigned kScanChannelCount24 = sizeof kScanChannels24 / sizeof kScanChannels24[0];
constexpr unsigned kScanChannelCount5 = sizeof kScanChannels5 / sizeof kScanChannels5[0];
constexpr unsigned kScanChannelMax = kScanChannelCount24 + kScanChannelCount5;
constexpr unsigned kScanEntriesMax = 128;
constexpr unsigned kSsidMax = 32;                 // 802.11: a service set identifier is at most 32 bytes
constexpr uint32_t kScanNamesMax = 9;
constexpr uint32_t kWmiRxStatusErrCrc = 0x01, kWmiRxStatusErrDecrypt = 0x08, kWmiRxStatusErrMic = 0x10,
                   kWmiRxStatusErrKeyCacheMiss = 0x20;
constexpr uint32_t kWmiRxStatusBad = kWmiRxStatusErrCrc | kWmiRxStatusErrDecrypt | kWmiRxStatusErrMic |
                                     kWmiRxStatusErrKeyCacheMiss;
constexpr int32_t kNoiseFloorDbm = -95;
constexpr int32_t kMacRoamTriggerDbm = -75;
constexpr uint32_t kDot11FcTypeMask = 0x0c, kDot11FcSubtypeMask = 0xf0, kDot11FcTypeManagement = 0x00;
constexpr uint32_t kDot11SubtypeProbeResponse = 0x50, kDot11SubtypeBeacon = 0x80;
constexpr uint32_t kDot11HeaderBytes = 24, kDot11BeaconFixedBytes = 12;   // timestamp, interval, capability
constexpr uint32_t kDot11ElementSsid = 0, kDot11ElementDsParams = 3;
constexpr uint32_t kWmiTimeoutMs = 10000;         // the deadline of each level 6 step (the firmware's own is five seconds)
constexpr uint32_t kScanWaitMsDefault = 12000;    // how long the scan itself may take before the level gives up on it

constexpr uint32_t kWmiHwModeDbs = 1;             // the mode a single-radio chip of this family is put in
constexpr uint32_t kWmiPdevParamTxChainMask = 0x01, kWmiPdevParamRxChainMask = 0x02, kWmiPdevParamDynamicBw = 0x0a,
                   kWmiPdevParamPmfQos = 0x22, kWmiPdevParamArpAcOverride = 0x23, kWmiPdevParamMeshMcastEnable = 0x8f;
constexpr uint8_t kLocalMac[6] = {0x02, 0x50, 0x49, 0x41, 0x4e, 0x04};
constexpr uint32_t kPreHwMode = 1u << 0, kPrePdevParams = 1u << 1, kPreChanList = 1u << 2, kPreVdevMac = 1u << 3,
                   kPreRegWait = 1u << 4, kPrePace = 1u << 5, kPreNoScan = 1u << 6;
constexpr uint32_t kPreRxRings = 1u << 7, kPreDiag = 1u << 8, kPreRbmSw1 = 1u << 9;
constexpr uint32_t kPreDefault = kPreHwMode | kPrePdevParams | kPreChanList | kPreVdevMac | kPreRegWait | kPrePace |
                                 kPreRxRings | kPreDiag;
constexpr uint32_t kPreRegWaitMsDefault = 2000;   // for the firmware's regulatory event, which it sends after the init
constexpr uint32_t kPrePaceMsDefault = 50;        // between the pieces, so that a log names the last command before a death
constexpr uint32_t kPreHoldMsDefault = 8000;      // with kPreNoScan: how long the level holds after the virtual device

constexpr uint32_t kHttMsgVersionReq = 0x00, kHttMsgSrngSetup = 0x0b, kHttMsgRxRingSelectionCfg = 0x0c;
constexpr uint32_t kHttT2hVersionConf = 0x00, kHttT2hPeerMap = 0x03;
constexpr uint32_t kHttVersionMajor = 3;          // the major version this host speaks
constexpr uint32_t kHttOptionTclMetadataVersion = 5, kHttOptionTclMetadataLength = 4, kHttTclMetadataV2 = 2;
constexpr uint32_t kHttSrngSetupWords = 13;
constexpr uint32_t kHttSrngLoopCountDisable = 1u << 25;
enum HttRingKind : uint32_t { kHttHwToSw = 0, kHttSwToHw = 1, kHttSwToSw = 2 };
enum HttRingId : uint32_t {
  kHttRingRxdmaHostBuf = 0, kHttRingRxdmaMonitorStatus = 1, kHttRingHost1ToFwRxbuf = 5, kHttRingRxdmaNonMonitorDest = 7,
};
constexpr uint32_t kRxBufEntryWords = 2, kRxDmaDstEntryWords = 8;
constexpr uint32_t kRxBufRbmFw = 4, kRxBufRbmSw1 = 6;
constexpr uint32_t kRxBufAddrHiMask = 0xffu, kRxBufRbmShift = 8, kRxBufCookieShift = 12, kRxBufCookieMask = 0xfffffu;
constexpr uint32_t kRxRefillEntries = 4096, kRxMacBufEntries = 2048, kRxErrDstEntries = 1024, kRxMonStatusEntries = 64;
constexpr uint32_t kRxBufferBytes = 2048, kRxRadios = 2;
constexpr uint32_t kWmiEvtUpdateStats = 0x1d004;
constexpr uint32_t kWmiCmdRequestStats = 0x16001;
constexpr uint32_t kWmiTagChanInfoEvent = 0x026, kWmiTagRequestStatsCmd = 0x08f, kWmiTagStatsEvent = 0x046;
constexpr uint32_t kWmiStatsPdev = 1u << 2, kWmiStatsVdev = 1u << 3;
constexpr uint32_t kWmiVdevStatsWords = 41;
constexpr uint32_t kWmiStatsEventWords = 11, kWmiPdevStatsWords = 44, kWmiPdevStatsRxAt = 30;

enum WmiStaCommand : uint32_t {
  kWmiCmdVdevStart = 0x05003, kWmiCmdVdevRestart = 0x05004, kWmiCmdVdevUp = 0x05005, kWmiCmdVdevStop = 0x05006,
  kWmiCmdVdevDown = 0x05007, kWmiCmdVdevSetParam = 0x05008, kWmiCmdVdevInstallKey = 0x05009, kWmiCmdPeerCreate = 0x06001,
  kWmiCmdPeerDelete = 0x06002, kWmiCmdPeerFlushTids = 0x06003, kWmiCmdPeerSetParam = 0x06004, kWmiCmdPeerAssoc = 0x06005,
  kWmiCmdMgmtTxSend = 0x07008, kWmiCmdStaPowersaveMode = 0x09001,
};
enum WmiStaEvent : uint32_t {
  kWmiEvtVdevStartResp = 0x05001, kWmiEvtVdevStopped = 0x05002, kWmiEvtVdevInstallKeyComplete = 0x05003,
  kWmiEvtPeerStaKickout = 0x06001, kWmiEvtPeerAssocConf = 0x06006, kWmiEvtPeerDeleteResp = 0x06007,
  kWmiEvtMgmtTxCompletion = 0x07006,
};
enum WmiStaTag : uint32_t {
  kWmiTagVdevStartRespEvent = 0x028, kWmiTagVdevStoppedEvent = 0x029, kWmiTagPeerStaKickoutEvent = 0x02b,
  kWmiTagScanChanListCmd = 0x04f, kWmiTagVdevStartCmd = 0x058, kWmiTagVdevUpCmd = 0x05c, kWmiTagVdevStopCmd = 0x05d,
  kWmiTagVdevInstallKeyCompleteEvent = 0x02a, kWmiTagVdevDownCmd = 0x05e, kWmiTagVdevSetParamCmd = 0x05f,
  kWmiTagVdevInstallKeyCmd = 0x060, kWmiTagPeerCreateCmd = 0x061, kWmiTagPeerDeleteCmd = 0x062, kWmiTagPeerFlushTidsCmd = 0x063,
  kWmiTagPeerSetParamCmd = 0x064, kWmiTagPeerAssocCmd = 0x065, kWmiTagVhtRateSet = 0x066, kWmiTagStaPowersaveModeCmd = 0x06c,
  kWmiTagMgmtTxSendCmd = 0x1a6, kWmiTagMgmtTxComplEvent = 0x1a7, kWmiTagPeerAssocConfEvent = 0x1b2,
  kWmiTagPeerDeleteRespEvent = 0x1c3, kWmiTagRegRule = 0x260, kWmiTagRegChanListCcEvent = 0x261, kWmiTagRegRuleExt = 0x3a9,
  kWmiTagRegChanListCcExtEvent = 0x3aa, kWmiTagMloPeerCreateParams = 0x3d5,
};
constexpr uint32_t kRegEventWords = 14, kRegExtEventWords = 78;
constexpr uint32_t kRegRuleWords = 3, kRegRuleExtWords = 4;
constexpr uint32_t kRegRuleFlagDisabled = 1u << 0, kRegRuleFlagNoIr = 1u << 1, kRegRuleFlagRadar = 1u << 3,
                   kRegRuleFlagNoHt40 = 1u << 4, kRegRuleFlagNoOfdm = 1u << 6, kRegRuleFlagNo80Mhz = 1u << 7,
                   kRegRuleFlagNo160Mhz = 1u << 8, kRegRuleFlagIndoorOnly = 1u << 9, kRegRuleFlagNo20Mhz = 1u << 11;
constexpr uint32_t kRegPhyBitmapNo11ax = 1u << 5;
constexpr unsigned kRegRulesMax = 16;             // per band; a country has a handful
constexpr uint32_t kRegStatusPass = 0;
constexpr uint32_t kWmiCmdSetCurrentCountry = 0x3a001;
constexpr uint32_t kWmiTagSetCurrentCountryCmd = 0x25f;
constexpr uint32_t kCountryWaitMsDefault = 3000;  // for that event (the Ubuntu tree's own wait for a domain update)
constexpr uint32_t kWmiChannelWords = 6;
constexpr uint32_t kWmiChanInfoModeMask = 0x3f, kWmiChanInfoPassive = 1u << 7, kWmiChanInfoDfs = 1u << 10,
                   kWmiChanInfoAllowHt = 1u << 11, kWmiChanInfoAllowVht = 1u << 12, kWmiChanInfoAllowHe = 1u << 17;
constexpr uint32_t kWmiChanListAppend = 1u << 0;
constexpr unsigned kWmiChanListMax = 58;          // channels per command, as this firmware's own host sends them
constexpr uint32_t kWmiModeLegacy5 = 0, kWmiModeLegacy24 = 1, kWmiModeLegacy24Cck = 2;
constexpr uint32_t kWmiModeHt20 = 4, kWmiModeHt20G = 5, kWmiModeHt40 = 6, kWmiModeHt40G = 7, kWmiModeVht20 = 8,
                   kWmiModeVht40 = 9, kWmiModeVht80 = 10, kWmiModeHe20 = 16, kWmiModeHe40 = 17, kWmiModeHe80 = 18,
                   kWmiModeHe160 = 20;
constexpr uint32_t kWmiPeerFlagHe = 0x400, kWmiPeerFlagHt = 0x1000, kWmiPeerFlag40 = 0x2000, kWmiPeerFlagStbc = 0x8000,
                   kWmiPeerFlagLdpc = 0x10000, kWmiPeerFlagDynMimoPs = 0x20000, kWmiPeerFlagStaticMimoPs = 0x40000,
                   kWmiPeerFlagSpatialMux = 0x200000, kWmiPeerFlagVht = 0x02000000, kWmiPeerFlag80 = 0x04000000,
                   kWmiPeerFlag160Mhz = 0x40000000;
constexpr uint32_t kWmiRcDs = 0x01, kWmiRcCw40 = 0x02, kWmiRcSgi = 0x04, kWmiRcHt = 0x08, kWmiRcTxStbc = 0x20,
                   kWmiRcRxStbcShift = 6, kWmiRcTs = 0x200;
constexpr uint32_t kWmiChanInfoHt40Plus = 1u << 6;
constexpr uint32_t kDot11ElementVhtCap = 191, kDot11ElementVhtOperation = 192;
constexpr uint32_t kDot11HtCapBytes = 26, kDot11VhtCapBytes = 12;
constexpr uint16_t kDot11HtCapLdpc = 0x0001, kDot11HtCap40 = 0x0002, kDot11HtCapSmPsMask = 0x000c, kDot11HtCapSmPsDisabled = 0x000c,
                   kDot11HtCapSmPsStatic = 0x0000, kDot11HtCapSmPsDynamic = 0x0004, kDot11HtCapSgi20 = 0x0020,
                   kDot11HtCapSgi40 = 0x0040, kDot11HtCapTxStbc = 0x0080, kDot11HtCapRxStbcMask = 0x0300;
constexpr uint32_t kDot11HtCapRxStbcShift = 8;
constexpr uint32_t kDot11VhtCapMaxMpduMask = 0x3u, kDot11VhtCapMaxMpdu11454 = 0x2u,
                   kDot11VhtCapRxLdpc = 0x10, kDot11VhtCapSgi80 = 0x20, kDot11VhtCapTxStbc = 0x80,
                   kDot11VhtCapRxStbc1 = 0x100, kDot11VhtCapRxStbcMask = 7u << 8,
                   kDot11VhtCapAmpduShift = 23, kDot11VhtCapAmpduMask = 7u << 23;
constexpr uint32_t kAssocChannels24[] = {2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472};
constexpr uint32_t kAssocChannels5[] = {5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320, 5500, 5520, 5540, 5560, 5580,
                                        5600, 5620, 5640, 5660, 5680, 5700, 5720, 5745, 5765, 5785, 5805, 5825};
constexpr unsigned kAssocChannelCount = sizeof kAssocChannels24 / sizeof kAssocChannels24[0] +
                                        sizeof kAssocChannels5 / sizeof kAssocChannels5[0];
constexpr uint32_t kWmiVdevStartWords = 28;
constexpr uint32_t kWmiVdevStartLdpcRx = 1u << 3, kWmiVdevStartPmf = 1u << 1;
constexpr uint32_t kWmiMbssidNonMbssidAp = 1u << 0;
constexpr uint32_t kWmiVdevStartOk = 0;
constexpr uint32_t kWmiVdevUpWords = 8, kWmiVdevStartRespWords = 6;
constexpr uint32_t kWmiVdevParamBmissCountMax = 0x11, kWmiVdevParamBmissFirstBcnt = 0x12, kWmiVdevParamBmissFinalBcnt = 0x13,
                   kWmiVdevParamNss = 0x22, kWmiVdevParamDropUnencry = 0x2f, kWmiVdevParamSetHeMuMode = 0x8002;
constexpr uint32_t kWmiPeerFlushTidsWords = 4;
constexpr uint32_t kWmiStaPsOff = 0, kWmiStaPsOn = 1;
constexpr uint32_t kWmiPeerTypeDefault = 0;
constexpr uint32_t kWmiPeerParamAuthorize = 3;
constexpr uint32_t kWmiPeerAssocWords = 61, kWmiVhtRateSetWords = 5;
constexpr uint32_t kWmiInstallKeyWords = 25;
constexpr uint32_t kWmiKeyPairwise = 0, kWmiKeyGroup = 1;
constexpr uint32_t kWmiCipherNone = 0, kWmiCipherTkip = 2, kWmiCipherCcmp = 4, kWmiCipherCmac = 7;
constexpr uint32_t kWmiTkipMicBytes = 8;   // each Michael key of a TKIP key (transmit, then receive)
constexpr uint32_t kWmiPeerFlagAuth = 0x1, kWmiPeerFlagQos = 0x2, kWmiPeerFlagNeedPtk4Way = 0x4, kWmiPeerFlagNeedGtk2Way = 0x10,
                   kWmiPeerFlagPmf = 0x08000000;
constexpr uint32_t kWmiRateCck = 0x80;            // a legacy rate byte: 500 kb/s units, bit 7 for the CCK rates
constexpr uint32_t kAssocListenInterval = 5;      // beacons, as this firmware's own host and its 802.11 layer send it
constexpr uint32_t kWmiMgmtTxWords = 8, kWmiMgmtTxInlineMax = 64;
constexpr uint32_t kWmiMgmtTxStatusOk = 0;        // WMI_MGMT_TX_COMP_TYPE_COMPLETE_OK: acknowledged
constexpr uint32_t kWmiMgmtTxStatusDiscard = 1;   // WMI_MGMT_TX_COMP_TYPE_DISCARD: transient firmware drop (e.g. MCC channel switch)
constexpr uint32_t kWmiMgmtTxStatusNoAck = 3;     // WMI_MGMT_TX_COMP_TYPE_COMPLETE_NO_ACK: peer did not ACK (off-channel)
constexpr uint8_t kDot11AssocRequest = 0x00, kDot11AssocResponse = 0x10, kDot11Disassoc = 0xa0, kDot11Auth = 0xb0,
                  kDot11Deauth = 0xc0;
constexpr uint32_t kDot11AuthOpen = 0, kDot11AuthBodyBytes = 6, kDot11AssocRespFixedBytes = 6;
constexpr uint16_t kDot11CapEss = 0x0001, kDot11CapPrivacy = 0x0010, kDot11CapShortPreamble = 0x0020,
                   kDot11CapShortSlot = 0x0400;
constexpr uint32_t kDot11ElementRates = 1, kDot11ElementTim = 5, kDot11ElementRsn = 48, kDot11ElementExtRates = 50,
                   kDot11ElementRsnxe = 244;
constexpr uint8_t kRsnxeSaeH2e = 0x20;
constexpr uint16_t kDot11ReasonLeaving = 3;
constexpr uint32_t kRsnOui = 0x000fac;
constexpr uint8_t kRsnCipherTkip = 2, kRsnCipherCcmp = 4, kRsnAkm8021x = 1, kRsnAkmPsk = 2, kRsnAkm8021xSha256 = 5,
                  kRsnAkmPskSha256 = 6, kRsnAkmSae = 8;
constexpr uint8_t kRsnMgmtCipherBipCmac128 = 6;
constexpr uint16_t kRsnCapMfpRequired = 1u << 6, kRsnCapMfpCapable = 1u << 7;
constexpr uint32_t kCcmpHdrBytes = 8, kCcmpMicBytes = 8;
constexpr uint8_t kCcmpExtIv = 0x20;
constexpr uint32_t kAssocProfileWaitMs = 600000;  // for the join profile (machdep.sm8750_wifi_join), after level 6's scan
constexpr uint32_t kAssocFrameWaitMs = 500, kAssocFrameTries = 3;   // an authentication or association answer, and retries
constexpr uint32_t kAssocHoldMs = 30000;          // associated: how long the level watches the link before its teardown
constexpr uint32_t kAssocScanDwellMs = 300;       // the targeted scan's passive dwell on the network's channel
constexpr uint32_t kBgScanId = 0xa020;             // level 7's background scan after a fast restart (published)
constexpr uint32_t kAssocScanId = 0xa010;          // level 7's own scans: clear of level 6's 0xa000 and 0xa002
constexpr uint32_t kNameScanId = 0xa030;           // the menu's scans for a name (WifiNameScan.h), this and the next in turn
constexpr uint32_t kAssocFrameBuffers = 4, kAssocFrameBytes = 1024;

constexpr uint32_t kWmiVdevParamTxEncapType = 0x30, kWmiVdevParamRxDecapType = 0x5b;
constexpr uint32_t kWmiTxRxRaw = 0, kWmiTxRxNativeWifi = 1, kWmiTxRxEthernet = 2;
constexpr uint32_t kWmiCmdStaPowersaveParam = 0x09002, kWmiTagStaPowersaveParamCmd = 0x06d;
constexpr uint32_t kWmiStaPsParamRxWakePolicy = 0, kWmiStaPsParamTxWakeThreshold = 1, kWmiStaPsParamPspollCount = 2;
constexpr uint32_t kWmiStaPsParamInactivityTime = 3;
constexpr uint32_t kWmiStaPsRxWakePolicyWake = 0, kWmiStaPsTxWakeThresholdAlways = 1, kWmiStaPsPspollCountNoMax = 0;
constexpr uint32_t kWmiPdevParamTxPowerLimit2g = 0x03, kWmiPdevParamTxPowerLimit5g = 0x04;
constexpr uint32_t kWmiTxPowerLimitValue = 30u | 1u << 8;
constexpr uint32_t kWmiPeerParamDefaultRouting = 19;
constexpr uint32_t kDpRxHashEnable = 1, kDpReoDestRing = 1;
constexpr uint32_t kWmiCmdPeerReorderQueueSetup = 0x06013, kWmiTagReorderQueueSetupCmd = 0x225;
constexpr uint32_t kWmiReorderQueueSetupWords = 9;
constexpr uint32_t kStaTids = 17, kStaNonQosTid = 16;
constexpr uint32_t kReoQueueAlign = 128, kReoQueueWords = 32, kReoQueueExtWords = 32, kReoQueueExtCount = 3;
constexpr uint32_t kReoQueueQosBytes = (kReoQueueWords + kReoQueueExtCount * kReoQueueExtWords) * 4;   // 512
constexpr uint32_t kReoQueueNonQosBytes = kReoQueueWords * 4;                                          // 128
constexpr uint32_t kReoDescOwnerReo = 4, kReoDescTypeQueue = 8, kReoDescTypeQueueExt = 9;
constexpr uint32_t kReoQueueMagic0 = 0xddbeef, kReoQueueMagic1 = 0xadbeef, kReoQueueMagic2 = 0xbdbeef,
                   kReoQueueMagic3 = 0xcdbeef;
constexpr uint32_t kReoQueueVld = 1u << 0, kReoQueueAssocLinkCounterShift = 1, kReoQueueAcShift = 5, kReoQueueRetry = 1u << 8,
                   kReoQueueBaWindowShift = 11, kReoQueueBaWindowMask = 0x3ffu, kReoQueuePnCheck = 1u << 21,
                   kReoQueuePnSizeShift = 25, kReoQueueIgnoreAmpdu = 1u << 27, kReoQueueSsnShift = 1, kReoQueueSsnMask = 0xfffu;
constexpr uint32_t kHttT2hPeerUnmap = 0x04, kHttT2hPeerMap2 = 0x1e, kHttT2hPeerUnmap2 = 0x1f, kHttT2hPeerMap3 = 0x2b;
constexpr uint32_t kWmiTagRoamEvent = 0x030;
constexpr uint32_t kWmiEvtRoam = 0x0b001;
constexpr uint32_t kWmiRoamReasonMask = 0xf, kWmiRoamReasonBeaconMiss = 2;
constexpr uint16_t kDot11CapSpectrumMgmt = 0x0100, kDot11CapQos = 0x0200;
constexpr uint32_t kDot11ElementPowerCap = 33, kDot11ElementSupportedChannels = 36, kDot11ElementHtCap = 45, kDot11ElementHtOperation = 61,
                   kDot11ElementVendor = 221;
constexpr uint32_t kDot11AuthRespSeq = 2, kDot11AssocRespFixed = 6;
constexpr uint16_t kDot11StatusSuccess = 0;
constexpr uint32_t kStaFrameSeqShift = 4;
constexpr uint32_t kStaListenInterval = kAssocListenInterval;   // what the association request and the peer's association say

constexpr uint32_t kDpTcl1R0 = kUnitTcl + 0x900, kDpTcl1R2 = kUnitTcl + 0x2000;
constexpr uint32_t kDpWbm2Sw0R0 = kUnitWbm + 0xe08, kDpWbm2Sw0R2 = kUnitWbm + 0x30c8;
constexpr uint32_t kDpWbm2SwR0Stride = 0xe80 - 0xe08, kDpWbm2SwR2Stride = 8;
constexpr uint32_t kDpReo2Sw1R0 = kUnitReo + 0x4e4, kDpReo2Sw1R2 = kUnitReo + 0x3048;
constexpr uint32_t kDpReo2Sw0R0 = kUnitReo + 0x8a4, kDpReo2Sw0R2 = kUnitReo + 0x3088;
constexpr uint32_t kDpIdleLinkR0 = kUnitWbm + 0xd3c, kDpIdleLinkR2 = kUnitWbm + 0x30b8;
constexpr uint32_t kDpSw2Wbm0R0 = kUnitWbm + 0x37c, kDpSw2Wbm0R2 = kUnitWbm + kWbmSwReleaseHp;
constexpr uint32_t kDpRingIdReo2Sw0 = 0, kDpRingIdReo2Sw1 = 1, kDpRingIdWbm2Sw0 = 128;
constexpr uint32_t kDpTclEntryWords = 8, kDpWbmEntryWords = 8, kDpReoEntryWords = 8, kDpIdleEntryWords = 2;
constexpr uint32_t kRingMiscNoRingId = 1u << 0;
constexpr uint32_t kDpReoGenEnable = kUnitReo + 0x0, kDpReoMiscCtrl = kUnitReo + 0xb7c, kDpReoAgingIx0 = kUnitReo + 0xb08;
constexpr uint32_t kDpReoDestIx2 = kUnitReo + 0x0c, kDpReoDestIx3 = kUnitReo + 0x10;
constexpr uint32_t kDpReoGenAgingList = 1u << 2, kDpReoGenAgingFlush = 1u << 3;
constexpr uint32_t kDpReoMiscFragMask = 0xfu << 17, kDpReoMiscBarMask = 0xfu << 21;
constexpr uint32_t kDpReoAgingBeUs = 100 * 1000, kDpReoAgingVoUs = 40 * 1000;
constexpr uint32_t kDpReoHashAllSw1 = 0x11111111u;
constexpr uint32_t kDpTclBankConfig = 0x00a4408c;
constexpr uint32_t kDpBankEncapEthernet = 2u << 1, kDpBankIndexLookup = 1u << 9, kDpBankAddrY = 1u << 11,
                   kDpBankVdevCheck = 1u << 14;
constexpr uint32_t kDpBankStation = kDpBankEncapEthernet | kDpBankIndexLookup | kDpBankAddrY | kDpBankVdevCheck;
constexpr uint32_t kDpRbmSw0 = 5, kDpRbmSw1 = 6, kDpRbmIdleDescDev0 = 1;
constexpr uint32_t kDpTclBankShift = 2, kDpTclCmdNumShift = 16, kDpTclVdevShift = 24, kDpTclTidShift = 4, kDpTclPmacShift = 9;
constexpr uint32_t kDpTclTidOverwrite = 1u << 0, kDpTclToFw = 1u << 21, kDpTclCacheSetShift = 20;
constexpr uint32_t kDpTclCksumIp4 = 1u << 16, kDpTclCksumUdp4 = 1u << 17, kDpTclCksumUdp6 = 1u << 18,
                   kDpTclCksumTcp4 = 1u << 19, kDpTclCksumTcp6 = 1u << 20;
constexpr uint32_t kDpTclMetaVdevType = 1, kDpTclMetaVdevShift = 3, kDpTclMetaPdevShift = 11;
constexpr uint32_t kDpRelSrcMask = 0x7, kDpRelSrcTqm = 0, kDpRelSrcRxdma = 1, kDpRelSrcReo = 2, kDpRelSrcFw = 3,
                   kDpRelSrcSw = 4;
constexpr uint32_t kDpRelBmActShift = 3, kDpRelBmActPutInIdle = 0;
constexpr uint32_t kDpRelDescTypeShift = 6, kDpRelDescTypeMsduLink = 1;
constexpr uint32_t kDpTqmReasonShift = 13, kDpTqmReasonMask = 0xf;
constexpr uint32_t kDpEntrInfo1At = 24, kDpEntrRxdmaPushMask = 0x3u, kDpEntrRxdmaErrShift = 2,
                   kDpEntrRxdmaErrMask = 0x1fu;
constexpr uint32_t kDpEntrPushErrDetected = 0, kDpEntrPushRouting = 1, kDpEntrPushRxFlush = 2;
constexpr uint32_t kDpRxdmaFatalErrMask = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 6) | (1u << 7) | (1u << 8) |
                                          (1u << 9) | (1u << 13);
constexpr uint32_t kDpReoSwCookieCfg1 = kUnitReo + 0x54, kDpWbmCookieConvert = kUnitWbm + 0x94;
constexpr uint32_t kDpReoCookieEnables = (1u << 19) | (1u << 20), kDpWbmCookieEnables = 0x13e;
constexpr uint32_t kDpMsduFirst = 1u << 0, kDpMsduLast = 1u << 1, kDpMsduContinuation = 1u << 2;
constexpr uint32_t kDpMsduLenShift = 3, kDpMsduLenMask = 0x3fff;
constexpr uint32_t kDpReoBufTypeLinkDesc = 1u << 0, kDpReoPushShift = 1, kDpReoErrShift = 3;
constexpr uint32_t kRxDescBytes = 400, kRxDescInfo5 = 50, kRxDescInfo7 = 68, kRxDescInfo10 = 80, kRxDescInfo11 = 84,
                   kRxDescPeerMeta = 92, kRxDescPpduTsHi = 104, kRxDescPpduTsLo = 112, kRxDescInfo13 = 128,
                   kRxDescInfo14 = 132, kRxDescMpduInfo2 = 180, kRxDescMpduInfo4 = 196, kRxDescPeerId = 194,
                   kRxDescMpduInfo6 = 204, kRxDescMpduFctrl = 208, kRxDescMpduAddr1 = 212, kRxDescMpduAddr2 = 218,
                   kRxDescMpduAddr3 = 224;
constexpr uint32_t kRxDescMsduEndTag = 0, kRxDescMpduStartTag = 144, kRxDescPktHdr = 272;
constexpr uint32_t kRxDescInfo5ToDs = 1u << 2, kRxDescInfo5FromDs = 1u << 14;
constexpr uint32_t kRxDescL3PadShift = 10, kRxDescL3PadMask = 0x3, kRxDescFirstMsdu = 1u << 12, kRxDescLastMsdu = 1u << 13;
constexpr uint32_t kRxDescAmsduParserErr = 1u << 15, kRxDescMpduAmsduPresent = 1u << 30;
constexpr uint32_t kRxMpduFctrlValid = 1u << 0, kRxMpduAddr1Valid = 1u << 2, kRxMpduAddr2Valid = 1u << 3,
                   kRxMpduAddr3Valid = 1u << 4, kRxMpduFromDs = 1u << 16, kRxMpduToDs = 1u << 17,
                   kRxMpduEncrypted = 1u << 18;
constexpr uint32_t kRxMpduCoreAddrValid = kRxMpduFctrlValid | kRxMpduAddr1Valid | kRxMpduAddr2Valid | kRxMpduAddr3Valid;
constexpr uint32_t kRxDescMsduLenMask = 0x3fff, kRxDescDecapShift = 8, kRxDescDecapMask = 0x3;
constexpr uint32_t kRxDescIpv4 = 1u << 10, kRxDescIpv6 = 1u << 11, kRxDescTcp = 1u << 12, kRxDescUdp = 1u << 13,
                   kRxDescIpFrag = 1u << 14, kRxDescIpFixedHdrValid = 1u << 19, kRxDescIpExtnHdrValid = 1u << 20,
                   kRxDescTcpUdpHdrValid = 1u << 21;
constexpr uint32_t kRxDescTcpUdpCksumFail = 1u << 18, kRxDescIpCksumFail = 1u << 19;
constexpr uint32_t kRxDescMcbc = 1u << 2, kRxDescNullData = 1u << 7, kRxDescAmsduErr = 1u << 12,
                   kRxDescAmsduAddrMismatch = 1u << 22;
constexpr uint32_t kRxDescErrors = (1u << 31) | (1u << 29) | (1u << 28) | (1u << 27) | kRxDescAmsduAddrMismatch |
                                   (1u << 17) | (1u << 16) | kRxDescAmsduErr;
constexpr uint32_t kRxDescMsduDone = 1u << 31, kRxDescTidShift = 15, kRxDescTidMask = 0xf;
constexpr uint32_t kRxDecapRaw = 0, kRxDecapNativeWifi = 1, kRxDecapEthernet = 2, kRxDecap8023 = 3;
constexpr uint32_t kHttRxSelectionWords = 18;
constexpr uint32_t kHttRxSelOffsetValid = 1u << 26, kHttRxSelRxMon = 1u << 28;
constexpr uint32_t kHttRxSelCtrlBar = 1u << 24;
constexpr uint32_t kHttRxSelDataMcast = 1u << 18, kHttRxSelDataMdMcast = 1u << 19, kHttRxSelDataMoMcast = 1u << 20;
constexpr uint32_t kHttRxSelDataUcast = 1u << 21, kHttRxSelDataMdUcast = 1u << 22, kHttRxSelDataMoUcast = 1u << 23;
constexpr uint32_t kHttRxSelDataNull = 1u << 24;
constexpr uint32_t kHttRxSelDataAwdl =
    kHttRxSelDataMdMcast | kHttRxSelDataMoMcast | kHttRxSelDataMdUcast | kHttRxSelDataMoUcast;
constexpr uint32_t kHttRxSelTlvs = (1u << 0) | (1u << 2) | (1u << 3);
constexpr uint16_t kEtherTypeEapol = 0x888e;
constexpr uint32_t kDpPdevSingle = 0;

}  // namespace lapissta
