// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f drivers/soc/wifi/Sm8750Wifi/
// WifiHw.h. WCN7850 layout checked against Linux v6.16 ath12k.
#pragma once
#include "WifiChannels.h"

namespace LapisWifi {
enum CePipeDir : uint32_t { kCeDirNone = 0, kCeDirIn = 1, kCeDirOut = 2, kCeDirInOut = 3, kCeDirHostToHost = 4 };
constexpr uint32_t kCeFlagsDefault = 0, kCeFlagNoInterrupt = 8;
struct CePipeConfig { uint32_t pipe, dir, entries, bytesMax, flags; };

constexpr CePipeConfig kCePipes[] = {
  {0, kCeDirOut, 32, 2048, kCeFlagsDefault},
  {1, kCeDirIn, 32, 2048, kCeFlagsDefault},
  {2, kCeDirIn, 32, 2048, kCeFlagsDefault},
  {3, kCeDirOut, 32, 2048, kCeFlagsDefault},
  {4, kCeDirOut, 256, 256, kCeFlagsDefault | kCeFlagNoInterrupt},
  {5, kCeDirIn, 32, 2048, kCeFlagsDefault},
  {6, kCeDirInOut, 32, 16384, kCeFlagsDefault},
  {7, kCeDirHostToHost, 0, 0, kCeFlagsDefault | kCeFlagNoInterrupt},
  {8, kCeDirInOut, 32, 16384, kCeFlagsDefault},
};
constexpr unsigned kCePipeCount = sizeof kCePipes / sizeof kCePipes[0];

struct CeServiceConfig { uint32_t service, dir, pipe; };
constexpr uint32_t kSvcCtrl = 0x0001, kSvcWmiControl = 0x0100, kSvcWmiDataBe = 0x0101, kSvcWmiDataBk = 0x0102,
                   kSvcWmiDataVi = 0x0103, kSvcWmiDataVo = 0x0104, kSvcHttData = 0x0300;
constexpr CeServiceConfig kCeServices[] = {
  {kSvcWmiDataVo, kCeDirOut, 3}, {kSvcWmiDataVo, kCeDirIn, 2},
  {kSvcWmiDataBk, kCeDirOut, 3}, {kSvcWmiDataBk, kCeDirIn, 2},
  {kSvcWmiDataBe, kCeDirOut, 3}, {kSvcWmiDataBe, kCeDirIn, 2},
  {kSvcWmiDataVi, kCeDirOut, 3}, {kSvcWmiDataVi, kCeDirIn, 2},
  {kSvcWmiControl, kCeDirOut, 3}, {kSvcWmiControl, kCeDirIn, 2},
  {kSvcCtrl, kCeDirOut, 0}, {kSvcCtrl, kCeDirIn, 2},
  {kSvcHttData, kCeDirOut, 4}, {kSvcHttData, kCeDirIn, 1},
};
constexpr unsigned kCeServiceCount = sizeof kCeServices / sizeof kCeServices[0];
constexpr uint32_t kUnitCe0Src = 0x01b80000, kUnitCe0Dst = 0x01b81000, kUnitCe1Src = 0x01b82000, kUnitCe1Dst = 0x01b83000;
constexpr uint32_t kCeUnitStride = 0x2000;
constexpr uint32_t kCeStatusRingBase = 0x58;
constexpr uint32_t kCeR2Hp = 0x400, kCeR2Tp = 0x404;
constexpr uint32_t kCeStatusR2Hp = 0x408, kCeStatusR2Tp = 0x40c;
constexpr uint32_t kCeDstRingCtrl = 0xb0;
constexpr uint32_t kCeDstRingCtrlMaxLen = 0xffffu;

constexpr uint32_t kRingBaseMsb = 0x04, kRingId = 0x08, kRingMisc = 0x10;
constexpr uint32_t kSrcRingTpAddrLo = 0x1c, kSrcRingTpAddrHi = 0x20, kSrcRingConsumerInt0 = 0x30, kSrcRingConsumerInt1 = 0x34;
constexpr uint32_t kDstRingHpAddrLo = 0x14, kDstRingHpAddrHi = 0x18, kDstRingProducerInt = 0x24;

constexpr uint32_t kRingMsiAddrLo = 0x48, kRingMsiAddrHi = 0x4c, kRingMsiData = 0x50, kRingMsiEnable = 1u << 8;
constexpr uint32_t kRingIntTimerShift = 16, kDstRingIntTimerUnitShift = 3;

constexpr uint32_t kCeStatusIrqUs = 4096;
constexpr uint32_t kDpRxIrqEntries = 128, kDpRxIrqUs = 500, kDpTxIrqEntries = 256, kDpTxIrqUs = 1000, kDpErrIrqUs = 256;

constexpr uint32_t kRingBaseMsbAddrHi = 0xffu, kRingBaseMsbSizeShift = 8, kRingBaseMsbSizeMask = 0xfffffu;
constexpr uint32_t kCeRingSizeMaxWords = 0xffffu;
constexpr uint32_t kRingIdEntrySizeMask = 0xffu, kRingIdRingIdShift = 8;
constexpr uint32_t kRingMiscEnable = 1u << 6, kRingMiscLoopCountDisable = 1u << 1;
constexpr uint32_t kRingAddrLowMask = 0xffffffffu, kRingAddrHiShift = 32;

constexpr uint32_t kRingIdCe0Src = 64, kRingIdCe0Dst = 81, kRingIdCe0DstStatus = 100;

constexpr uint32_t kCeSrcDescWords = 4, kCeDstDescWords = 2, kCeStatusDescWords = 4;

constexpr uint32_t kCeDescAddrHiMask = 0xffu, kCeDescLenShift = 16, kCeDescLenMask = 0xffffu;
constexpr uint32_t kCeDescGather = 1u << 11, kCeDescByteSwap = 1u << 9;
constexpr uint32_t kCeDescMetaMask = 0xffffu, kCeDescRingIdShift = 20;

constexpr uint32_t kCeStatusLenShift = 16, kCeStatusLenMask = 0xffffu;

struct CeHostPipe { uint8_t pipe; uint32_t srcEntries, dstEntries, bufferBytes; };
constexpr CeHostPipe kCeHostPipes[] = {
  {0, 16, 0, 0},
  {1, 0, 32, 2048},
  {2, 0, 64, 2048},
  {3, 32, 0, 0},
  {4, 32, 0, 0},
};
constexpr unsigned kCeHostPipeCount = sizeof kCeHostPipes / sizeof kCeHostPipes[0];
constexpr unsigned kCePipeCtrlOut = 0, kCePipeDataIn = 1, kCePipeMsgIn = 2, kCePipeMsgOut = 3, kCePipeHttOut = 4;

constexpr uint32_t kCeControlMask = 0x0fu, kCePipeMaskWithHtt = 0x1fu;
constexpr uint32_t kCeSendBuffers = 8;
constexpr uint32_t kCeSendBufferBytes = 2048;
constexpr uint32_t kCeDstKeepFree = 2;
constexpr uint32_t kHtcHeaderBytes = 8;
constexpr uint32_t kHtcHdrEndpointMask = 0xffu, kHtcHdrFlagsShift = 8, kHtcHdrLengthShift = 16;
constexpr uint32_t kHtcFlagNeedCreditUpdate = 0x01, kHtcFlagTrailerPresent = 0x02;
constexpr uint32_t kHtcCtrlTrailerShift = 0, kHtcCtrlSequenceShift = 8;
enum HtcMessage : uint16_t {
  kHtcMsgReady = 1, kHtcMsgConnectService = 2, kHtcMsgConnectServiceResp = 3, kHtcMsgSetupComplete = 4,
  kHtcMsgSetupCompleteEx = 5, kHtcMsgSuspendComplete = 6, kHtcMsgNackSuspend = 7, kHtcMsgWakeFromSuspend = 8,
};

constexpr uint32_t kHtcReadyCreditCountShift = 16, kHtcReadyCreditSizeMask = 0xffffu, kHtcReadyEndpointsShift = 16;
constexpr uint32_t kHtcMsgIdMask = 0xffffu, kHtcServiceShift = 16;
constexpr uint32_t kHtcConnFlagsMask = 0xffffu, kHtcConnRecvAllocShift = 8;
constexpr uint32_t kHtcConnFlagDisableCreditFlow = 1u << 3;
constexpr uint32_t kHtcRespStatusMask = 0xffu, kHtcRespEndpointShift = 8, kHtcRespMaxMessageShift = 16;
constexpr uint32_t kHtcConnStatusSuccess = 0;

constexpr uint32_t kHtcRecordCredits = 1, kHtcRecordHeaderBytes = 4, kHtcCreditReportBytes = 4;

constexpr unsigned kHtcEndpoints = 9, kHtcMaxControlMessage = 256, kHtcMaxMessage = 4096;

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

constexpr uint32_t kWmiCfgFlag1 = 1u << 5;
constexpr uint32_t kWmiCfgFlags2 = 1u << 9;
constexpr uint32_t kWmiMaxMemRequests = 32;
constexpr uint32_t kWmiPdevIdSoc = 0;

constexpr uint32_t kWmiVdevTypeStation = 2, kWmiVdevSubtypeNone = 0;
constexpr uint32_t kWmiBandCount = 2;
constexpr uint32_t kWmiVdevStatsIdInvalid = 0xff;
constexpr uint32_t kWmiStartScanWords = 39;
constexpr uint32_t kWmiStopScanOne = 0;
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
constexpr unsigned kSsidMax = 32;

constexpr uint32_t kScanNamesMax = 9;

constexpr uint32_t kWmiRxStatusErrCrc = 0x01, kWmiRxStatusErrDecrypt = 0x08, kWmiRxStatusErrMic = 0x10,
                   kWmiRxStatusErrKeyCacheMiss = 0x20;
constexpr uint32_t kWmiRxStatusBad = kWmiRxStatusErrCrc | kWmiRxStatusErrDecrypt | kWmiRxStatusErrMic |
                                     kWmiRxStatusErrKeyCacheMiss;

constexpr int32_t kNoiseFloorDbm = -95;

constexpr int32_t kMacRoamTriggerDbm = -75;

constexpr uint32_t kDot11FcTypeMask = 0x0c, kDot11FcSubtypeMask = 0xf0, kDot11FcTypeManagement = 0x00;
constexpr uint32_t kDot11SubtypeProbeResponse = 0x50, kDot11SubtypeBeacon = 0x80;
constexpr uint32_t kDot11HeaderBytes = 24, kDot11BeaconFixedBytes = 12;
constexpr uint32_t kDot11ElementSsid = 0, kDot11ElementDsParams = 3;
constexpr uint32_t kWmiTimeoutMs = 10000;
constexpr uint32_t kWmiHwModeDbs = 1;
constexpr uint32_t kRegEventWords = 14, kRegExtEventWords = 78;
constexpr uint32_t kRegRuleWords = 3, kRegRuleExtWords = 4;
constexpr uint32_t kRegRuleFlagDisabled = 1u << 0, kRegRuleFlagNoIr = 1u << 1, kRegRuleFlagRadar = 1u << 3,
                   kRegRuleFlagNoHt40 = 1u << 4, kRegRuleFlagNoOfdm = 1u << 6, kRegRuleFlagNo80Mhz = 1u << 7,
                   kRegRuleFlagNo160Mhz = 1u << 8, kRegRuleFlagIndoorOnly = 1u << 9, kRegRuleFlagNo20Mhz = 1u << 11;
constexpr uint32_t kRegPhyBitmapNo11ax = 1u << 5;
constexpr unsigned kRegRulesMax = 16;
constexpr uint32_t kWmiChannelWords = 6;
constexpr uint32_t kWmiChanInfoModeMask = 0x3f, kWmiChanInfoPassive = 1u << 7, kWmiChanInfoDfs = 1u << 10,
                   kWmiChanInfoAllowHt = 1u << 11, kWmiChanInfoAllowVht = 1u << 12, kWmiChanInfoAllowHe = 1u << 17;
constexpr uint32_t kWmiChanListAppend = 1u << 0;
constexpr uint32_t kWmiModeLegacy5 = 0, kWmiModeLegacy24 = 1, kWmiModeLegacy24Cck = 2;
constexpr uint32_t kRingMiscNoRingId = 1u << 0;
constexpr unsigned kMsiVectorCe = 3;
constexpr unsigned kAssocChannelCount = kScanChannelMax, kWmiChanListMax = kScanChannelMax;
constexpr unsigned kWmiTagScanChanListCmd = 0x04f, kWmiTagRegChanListCcEvent = 0x261, kWmiTagRegChanListCcExtEvent = 0x3aa;
}
