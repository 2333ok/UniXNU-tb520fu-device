// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from onepluspad-2pro-macos@c5dee36f Sm8750Wifi/WifiSae.h. WCN7850 register map from Linux v6.16 ath12k.
#pragma once
#include <stdint.h>
#include "WifiDot11.h"
#include "WifiHw.h"
#include "Sm8750WifiNet.h"

namespace lapissta {

constexpr uint32_t kDot11AuthSae = 3;   // the authentication algorithm the SAE exchange speaks
constexpr uint32_t kDot11AuthTransactionCommit = 1, kDot11AuthTransactionConfirm = 2;
constexpr uint32_t kSaeScalarBytes = 32, kSaeElementBytes = 64;
constexpr uint32_t kSaeGroupBytes = 2, kSaeGroupId = 19;
constexpr uint32_t kSaeCommitBytes = kSaeGroupBytes + kSaeScalarBytes + kSaeElementBytes;   // 98
constexpr uint32_t kSaeSendConfirmBytes = 2, kSaeConfirmBytes = 32;
constexpr uint32_t kSaeConfirmFrameBytes = kSaeSendConfirmBytes + kSaeConfirmBytes;   // 34
constexpr uint32_t kSaePmkidBytes = 16;

inline uint32_t dot11BuildAuthSae(uint8_t *f, uint32_t capacity, const uint8_t *own, const uint8_t *bssid, uint16_t seq,
                                  uint32_t transaction, uint16_t status, const uint8_t *payload, uint32_t payloadBytes)
{
  using namespace dot11detail;
  const uint32_t want = transaction == kDot11AuthTransactionCommit ? kSaeCommitBytes
                        : transaction == kDot11AuthTransactionConfirm ? kSaeConfirmFrameBytes : 0;
  const uint32_t bytes = kDot11HeaderBytes + kDot11AuthBodyBytes + want;
  if (!want || payloadBytes != want || !payload) return 0;
  if (!f || capacity < bytes || !own || !bssid) return 0;
  header(f, kDot11Auth, bssid, own, bssid, seq);
  uint8_t *body = f + kDot11HeaderBytes;
  put16(body, kDot11AuthSae);
  put16(body + 2, uint32_t(uint16_t(transaction)));
  put16(body + 4, status);
  uint8_t *at = body + kDot11AuthBodyBytes;
  for (uint32_t i = 0; i < want; ++i) at[i] = payload[i];
  return bytes;
}

inline bool dot11ParseAuthSae(const uint8_t *f, uint32_t length, uint32_t &transaction, uint16_t &status,
                              const uint8_t *&payload, uint32_t &payloadBytes)
{
  using namespace dot11detail;
  transaction = 0;
  status = 0;
  payload = nullptr;
  payloadBytes = 0;
  if (!f || length < kDot11HeaderBytes + kDot11AuthBodyBytes) return false;
  if ((f[0] & kDot11FcTypeMask) != kDot11FcTypeManagement || (f[0] & kDot11FcSubtypeMask) != kDot11Auth) return false;
  if (get16(f + kDot11HeaderBytes) != kDot11AuthSae) return false;
  transaction = get16(f + kDot11HeaderBytes + 2);
  status = uint16_t(get16(f + kDot11HeaderBytes + 4));
  const uint32_t bodyBytes = length - kDot11HeaderBytes - kDot11AuthBodyBytes;
  if (transaction != kDot11AuthTransactionCommit && transaction != kDot11AuthTransactionConfirm) return false;
  if (bodyBytes != (transaction == kDot11AuthTransactionCommit ? kSaeCommitBytes : kSaeConfirmFrameBytes)) return false;
  payload = f + kDot11HeaderBytes + kDot11AuthBodyBytes;
  payloadBytes = bodyBytes;
  return true;
}

enum SaeRelayState : uint32_t {
  kSaeOff = 0,        // no exchange (no SAE join, or its pieces taken down)
  kSaeWaitCommit,     // the client's commit is waited for (the port's AUTH_TX 1)
  kSaeWaitApCommit,   // our commit is out: the access point's commit is waited for
  kSaeOpen,           // both commits done: the confirms' turn (ours out, theirs waited for, in either order)
  kSaeDone,           // both confirms exchanged and the peer's verified by the supplicant
  kSaeRejected        // the supplicant found a confirm MIC mismatch
};

struct SaeRelay {
  uint32_t state = kSaeOff;
  bool sentCommit = false, seenCommit = false, sentConfirm = false, seenConfirm = false;
  uint16_t commitStatus = 0;   // H&P uses success; H2E uses the SAE Hash-to-Element status.
  bool frameOut = false;   // a frame of ours is in the air, its answer or retransmit awaited
  uint32_t tries = 0;
  uint64_t deadline = 0;
  uint32_t lastTransaction = 0;
  uint8_t lastPayload[kSaeCommitBytes] = {};
  uint32_t lastPayloadBytes = 0;
  uint8_t pmkid[kSaePmkidBytes] = {};
  bool pmkidSet = false;
  uint8_t relayTransaction = 0;
  uint16_t relayStatus = 0;
  uint8_t relayPayload[kSaeCommitBytes] = {};
  uint32_t relayBytes = 0;
  uint32_t relayId = 0;   // one more per frame relayed up (the owner's drain reads it)
  uint32_t commitsTx = 0, confirmsTx = 0, commitsRx = 0, confirmsRx = 0, refused = 0, dropped = 0, timeouts = 0;
  uint32_t verified = 0, confirmMismatch = 0;
};

inline void saeRelayReset(SaeRelay &r)
{
  auto wipe = [](volatile uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) p[i] = 0;
  };
  wipe(r.lastPayload, sizeof r.lastPayload);
  wipe(r.pmkid, sizeof r.pmkid);
  wipe(r.relayPayload, sizeof r.relayPayload);
  const uint32_t commitsTx = r.commitsTx, confirmsTx = r.confirmsTx, commitsRx = r.commitsRx, confirmsRx = r.confirmsRx;
  const uint32_t refused = r.refused, dropped = r.dropped, timeouts = r.timeouts;
  const uint32_t verified = r.verified, confirmMismatch = r.confirmMismatch;
  renew(r);
  r.commitsTx = commitsTx;
  r.confirmsTx = confirmsTx;
  r.commitsRx = commitsRx;
  r.confirmsRx = confirmsRx;
  r.refused = refused;
  r.dropped = dropped;
  r.timeouts = timeouts;
  r.verified = verified;
  r.confirmMismatch = confirmMismatch;
}

inline bool saeRelayDone(const SaeRelay &r)
{
  return r.state == kSaeDone && r.sentCommit && r.seenCommit && r.sentConfirm && r.seenConfirm;
}

namespace saedetail {

inline void keepLast(SaeRelay &r, uint32_t transaction, const uint8_t *payload, uint32_t bytes)
{
  r.lastTransaction = uint8_t(transaction);
  r.lastPayloadBytes = bytes <= kSaeCommitBytes ? bytes : kSaeCommitBytes;
  for (uint32_t i = 0; i < r.lastPayloadBytes; ++i) r.lastPayload[i] = payload[i];
}

inline void keepRelay(SaeRelay &r, uint32_t transaction, uint16_t status, const uint8_t *payload, uint32_t bytes)
{
  r.relayTransaction = uint8_t(transaction <= 255 ? transaction : 0);
  r.relayStatus = status;
  r.relayBytes = bytes <= kSaeCommitBytes ? bytes : kSaeCommitBytes;
  for (uint32_t i = 0; i < r.relayBytes; ++i) r.relayPayload[i] = payload[i];
  ++r.relayId;
}

inline void countSeen(SaeRelay &r, uint32_t transaction)
{
  if (transaction == kDot11AuthTransactionCommit) ++r.commitsRx;
  else ++r.confirmsRx;
}

}  // namespace saedetail

inline void saeRelayBegin(SaeRelay &r, uint64_t nowMs, uint32_t waitMs, bool h2e = false)
{
  saeRelayReset(r);
  r.state = kSaeWaitCommit;
  r.commitStatus = h2e ? SM8750_WIFI_SAE_H2E_STATUS : 0;
  r.deadline = nowMs + waitMs;
}

inline bool saeRelayStatusMatches(const SaeRelay &r, uint32_t transaction, uint16_t status)
{
  return status == (transaction == kDot11AuthTransactionCommit ? r.commitStatus : 0);
}

enum SaePortDecision : uint32_t { kSaePortIdle = 0, kSaePortSend, kSaePortRefused, kSaePortBusy, kSaePortVerdict };

inline SaePortDecision saeRelayPortAuth(SaeRelay &r, uint32_t transaction, uint16_t status, const uint8_t *payload,
                                        uint32_t payloadBytes, const uint8_t *pmkid, uint64_t nowMs, uint32_t frameWaitMs)
{
  using namespace saedetail;
  if (r.state == kSaeOff || r.state == kSaeDone || r.state == kSaeRejected) return kSaePortIdle;
  if (transaction == SM8750_WIFI_8021X_AUTH_TX_VERIFIED || transaction == SM8750_WIFI_8021X_AUTH_TX_MISMATCH) {
    if (status || payloadBytes || pmkid || nowMs > r.deadline || !r.sentCommit || !r.seenCommit ||
        !r.sentConfirm || !r.seenConfirm || !r.pmkidSet || r.relayStatus) {
      ++r.dropped;
      return kSaePortRefused;
    }
    if (transaction == SM8750_WIFI_8021X_AUTH_TX_VERIFIED) {
      ++r.verified;
      r.state = kSaeDone;
    } else {
      ++r.confirmMismatch;
      r.state = kSaeRejected;
    }
    return kSaePortVerdict;
  }
  if (!saeRelayStatusMatches(r, transaction, status)) {
    ++r.dropped;
    return kSaePortRefused;
  }
  const uint32_t want = transaction == kDot11AuthTransactionCommit ? kSaeCommitBytes
                        : transaction == kDot11AuthTransactionConfirm ? kSaeConfirmFrameBytes : 0;
  if (!want || payloadBytes != want || !payload) {
    ++r.dropped;
    return kSaePortRefused;
  }
  if (transaction == kDot11AuthTransactionCommit) {
    if (r.sentCommit) return kSaePortBusy;   // one commit of ours per exchange (a retransmit repeats the frame, not the ask)
    keepLast(r, transaction, payload, payloadBytes);
    r.sentCommit = true;
    r.state = r.seenCommit ? kSaeOpen : kSaeWaitApCommit;
    ++r.commitsTx;
  } else {
    if (!r.seenCommit) {                     // the confirm's order: the access point's commit first, always
      ++r.dropped;
      return kSaePortRefused;
    }
    if (r.sentConfirm) return kSaePortBusy;
    keepLast(r, transaction, payload, payloadBytes);
    r.sentConfirm = true;
    ++r.confirmsTx;
    if (r.state == kSaeWaitApCommit) r.state = kSaeOpen;
  }
  if (pmkid) {
    for (uint32_t i = 0; i < kSaePmkidBytes; ++i) r.pmkid[i] = pmkid[i];
    r.pmkidSet = true;
  }
  r.frameOut = transaction == kDot11AuthTransactionCommit || !r.seenConfirm;
  r.tries = 1;
  r.deadline = nowMs + frameWaitMs;
  return kSaePortSend;
}

inline bool saeRelayAirAuth(SaeRelay &r, uint32_t transaction, uint16_t status, const uint8_t *payload, uint32_t payloadBytes,
                            uint64_t nowMs, uint32_t waitMs)
{
  using namespace saedetail;
  if (r.state == kSaeOff || r.state == kSaeDone || r.state == kSaeRejected) return false;
  const bool commit = transaction == kDot11AuthTransactionCommit;
  if (!commit && transaction != kDot11AuthTransactionConfirm) {
    ++r.dropped;
    return false;
  }
  if (!payload || payloadBytes != (commit ? kSaeCommitBytes : kSaeConfirmFrameBytes)) {
    ++r.dropped;
    return false;
  }
  if (commit ? r.seenCommit : (r.seenConfirm || !r.seenCommit || !r.sentCommit)) return false;   // a repeat of one already processed: nothing to relay
  keepRelay(r, transaction, status, payload, payloadBytes);
  countSeen(r, transaction);
  if (commit) {
    r.seenCommit = true;
    r.frameOut = false;
  } else {
    r.seenConfirm = true;
    r.frameOut = false;
  }
  if (!saeRelayStatusMatches(r, transaction, status)) ++r.refused;
  if (commit) r.state = kSaeOpen;
  r.deadline = nowMs + waitMs;
  return true;
}

enum SaeTick : uint32_t { kSaeTickNone = 0, kSaeTickRetry, kSaeTickFail };

inline SaeTick saeRelayTick(SaeRelay &r, uint64_t nowMs, uint32_t maxTries, uint32_t frameWaitMs)
{
  if (r.state == kSaeOff || r.state == kSaeDone || !r.deadline || nowMs <= r.deadline) return kSaeTickNone;
  if (r.frameOut && r.tries < maxTries) {
    ++r.tries;
    r.deadline = nowMs + frameWaitMs;
    return kSaeTickRetry;
  }
  ++r.timeouts;
  r.state = kSaeOff;
  return kSaeTickFail;
}

}  // namespace lapissta
