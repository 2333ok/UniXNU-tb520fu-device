// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB520FU AppleKeyStore extensions for macOS 27.3 (26C5035r):
// 1. Per-UID software user keybags (adapted from onepluspad-2pro-macos@111362e0)
//    preserving 100% backward compatibility with upstream AppleKeyStoreState
//    system-bag wrapping and existing keychain-2.db items.
// 2. Software NIST P-256/P-384 and Kyber-768/1024 / ML-KEM-768/1024 reference
//    keys on selector 43 (adapted from onepluspad-2pro-macos@4c735967,
//    0d2219df, c017fa07) using prelinked com.apple.kec.corecrypto.
// 3. Notification arming & capability selectors (100/102/103/107/150).
//
// Security boundary: software-only keys derived from /chosen/unique-chip-id.
// Hardware SEP attestation (oa/osa/osc/oga/etc., key type 6, anon bit 0x40)
// and constrained SecAccessControl ACLs remain explicitly rejected.
#include "Tb520fuKeyStoreExt.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef TB520FU_AKS_HOST_TEST
#include <IOKit/IOBSD.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOUserClient.h>
#include <libkern/crypto/sha2.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wextern-c-compat"
#include <libkern/crypto/crypto_internal.h>
#pragma clang diagnostic pop
#include <ptrauth.h>
#include <sys/kauth.h>
#include <sys/random.h>
#else
#include <stdlib.h>
#endif

extern "C" {
volatile uint32_t tb520fu_aks_userbag_ops = 0;
volatile uint32_t tb520fu_aks_refkey_ok = 0;
volatile uint32_t tb520fu_aks_refkey_err = 0;
volatile uint32_t tb520fu_aks_corecrypto_bound = 0;
#ifndef TB520FU_AKS_HOST_TEST
extern uint32_t native_aks_lock_state(void);
extern size_t native_aks_device_id(uint8_t *out, size_t capacity);
#endif
}

namespace tb520fu_aks {

constexpr uint32_t kSelCreateBag = 2;
constexpr uint32_t kSelSaveBag = 3;
constexpr uint32_t kSelUnloadBag = 4;
constexpr uint32_t kSelSetSystem = 5;
constexpr uint32_t kSelLoadBag = 6;
constexpr uint32_t kSelLockState = 7;
constexpr uint32_t kSelWrapKey = 10;
constexpr uint32_t kSelUnwrapKey = 11;
constexpr uint32_t kSelUnlockBag = 12;
constexpr uint32_t kSelLockBag = 13;
constexpr uint32_t kSelGetSystem = 14;
constexpr uint32_t kSelDeviceState = 17;
constexpr uint32_t kSelBagUuid = 23;
constexpr uint32_t kSelExtendedDeviceState = 35;
constexpr uint32_t kSelGeneration = 40;
constexpr uint32_t kSelRefKey = 43;
constexpr uint32_t kSelNotify0 = 100;
constexpr uint32_t kSelNotifyArm = 102;
constexpr uint32_t kSelNotifyQuery = 103;
constexpr uint32_t kSelSeSupportInRmIsSet = 107;
constexpr uint32_t kSelInternalState = 142;
constexpr uint32_t kSelSystemCapability = 150;
constexpr uint32_t kSelCacheFlow = 160;

constexpr size_t kTagBytes = 8;
constexpr size_t kMaxKeyBytes = 256;
constexpr size_t kUserBlobBytes = 24;
constexpr uint64_t kSystemHandle = 0;
constexpr uint64_t kLockedState = 1;
constexpr uint64_t kUnlockedSinceBoot = 4;
constexpr uint32_t kStateFlags = 4;
constexpr uint32_t kUnlockedState = 0;
constexpr uint32_t kMinUserUid = 500;
constexpr int32_t kStagingHandle = 1;
constexpr int32_t kSessionHandle = -2;
constexpr int32_t kDeviceHandle = -3;
constexpr int32_t kSystemKeychainHandle = -6;

constexpr int32_t kRcSuccess = 0;
constexpr int32_t kRcError = static_cast<int32_t>(0xe00002bc);
constexpr int32_t kRcNoSpace = static_cast<int32_t>(0xe00002bd);
constexpr int32_t kRcNoMemory = static_cast<int32_t>(0xe00002bd);
constexpr int32_t kRcBadArgument = static_cast<int32_t>(0xe00002c2);
constexpr int32_t kRcUnsupported = static_cast<int32_t>(0xe00002c7);
constexpr int32_t kRcNotPermitted = static_cast<int32_t>(0xe00002e2);
constexpr int32_t kRcUnsupportedMode = static_cast<int32_t>(0xe00002e6);
constexpr int32_t kRcNotFound = static_cast<int32_t>(0xe00002f0);

// Client capabilities evaluated additively from task entitlements on open().
constexpr uint32_t kCapState = 1u << 0;
constexpr uint32_t kCapKeys = 1u << 1;
constexpr uint32_t kCapBags = 1u << 2;
constexpr uint32_t kCapRefKey = 1u << 3;
constexpr uint32_t kCapInfo = 1u << 4;
constexpr uint32_t kCapBagUuid = 1u << 5;

constexpr size_t kMaxRefKeyDerBytes = 16384;
constexpr size_t kMaxRefKeyEdBytes = 4096;
constexpr size_t kMaxRefKeyDigestBytes = 128;
constexpr size_t kMaxEcFullBytes = 145;      // P-384 X9.63: 97 + 48
constexpr size_t kMaxRefKeyPubBytes = 1568;  // Kyber/ML-KEM-1024 pubkey
constexpr size_t kMaxRefKeyFullBytes = 4736; // Kyber/ML-KEM-1024 pub + priv
constexpr size_t kMaxEcSigBytes = 128;
constexpr size_t kCcecCtxBytes = 256;
constexpr size_t kRefKeyNonceBytes = 16;
constexpr size_t kRefKeyMacBytes = 32;
constexpr size_t kRefKeyUuidBytes = 16;
constexpr int64_t kRefKeyVersion = 1;

constexpr int64_t kRefKeyTypeEc256 = 4, kRefKeyTypeEc256Compact = 5;
constexpr int64_t kRefKeyTypeEc384 = 7, kRefKeyTypeEc384Compact = 8;
constexpr int64_t kRefKeyTypeKyber768 = 9, kRefKeyTypeKyber1024 = 10;
constexpr int64_t kRefKeyTypeMlKem768 = 13, kRefKeyTypeMlKem1024 = 14;
constexpr int64_t kRefKeyOptAnonAttest = 0x40;
constexpr uint32_t kRefKeyClassMask = 0x1fu;
constexpr uint32_t kRefKeyClassWku = 20u;

inline void wipe(void *buf, size_t n)
{
    volatile uint8_t *p = static_cast<volatile uint8_t *>(buf);
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

inline bool ctEqual(const uint8_t *a, const uint8_t *b, size_t n)
{
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < n; ++i) diff = static_cast<uint8_t>(diff | static_cast<uint8_t>(a[i] ^ b[i]));
    return diff == 0;
}

inline void putLe32(uint8_t out[4], uint32_t v)
{
    out[0] = static_cast<uint8_t>(v);
    out[1] = static_cast<uint8_t>(v >> 8);
    out[2] = static_cast<uint8_t>(v >> 16);
    out[3] = static_cast<uint8_t>(v >> 24);
}

inline void putLe64(uint8_t out[8], uint64_t v)
{
    putLe32(out, static_cast<uint32_t>(v));
    putLe32(out + 4, static_cast<uint32_t>(v >> 32));
}

inline uint32_t getLe32(const uint8_t in[4])
{
    return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) |
           (static_cast<uint32_t>(in[2]) << 16) | (static_cast<uint32_t>(in[3]) << 24);
}

inline bool normHandle(uint64_t raw, int32_t &out)
{
    const uint64_t hi = raw >> 32;
    if (hi != 0 && hi != 0xffffffffULL) return false;
    out = static_cast<int32_t>(static_cast<uint32_t>(raw));
    return !(hi == 0xffffffffULL && out >= 0);
}

inline bool isSystemBag(uint64_t raw)
{
    int32_t h = 0;
    return normHandle(raw, h) && (h == 0 || h == kDeviceHandle);
}

struct ByteSpan {
    const uint8_t *data;
    size_t len;
};

#ifndef TB520FU_AKS_HOST_TEST
inline void sha256Chunks(const ByteSpan *chunks, size_t count, uint8_t out[32])
{
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    for (size_t i = 0; i < count; ++i) {
        if (chunks[i].data && chunks[i].len) SHA256_Update(&ctx, chunks[i].data, chunks[i].len);
    }
    SHA256_Final(out, &ctx);
    wipe(&ctx, sizeof(ctx));
}

inline void hmacSha256(const uint8_t *key, size_t keyLen, const ByteSpan *chunks, size_t count, uint8_t out[32])
{
    uint8_t block[64];
    memset(block, 0, sizeof(block));
    if (keyLen > sizeof(block)) {
        const ByteSpan k{key, keyLen};
        sha256Chunks(&k, 1, block);
    } else if (keyLen) {
        memcpy(block, key, keyLen);
    }
    uint8_t ipad[64], opad[64];
    for (size_t i = 0; i < 64; ++i) {
        ipad[i] = static_cast<uint8_t>(block[i] ^ 0x36u);
        opad[i] = static_cast<uint8_t>(block[i] ^ 0x5cu);
    }
    SHA256_CTX ctx;
    uint8_t inner[32];
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, ipad, sizeof(ipad));
    for (size_t i = 0; i < count; ++i) {
        if (chunks[i].data && chunks[i].len) SHA256_Update(&ctx, chunks[i].data, chunks[i].len);
    }
    SHA256_Final(inner, &ctx);

    SHA256_Init(&ctx);
    SHA256_Update(&ctx, opad, sizeof(opad));
    SHA256_Update(&ctx, inner, sizeof(inner));
    SHA256_Final(out, &ctx);

    wipe(block, sizeof(block));
    wipe(ipad, sizeof(ipad));
    wipe(opad, sizeof(opad));
    wipe(inner, sizeof(inner));
    wipe(&ctx, sizeof(ctx));
}

inline void randomBytes(uint8_t *dst, size_t len)
{
    read_random(dst, static_cast<unsigned int>(len));
}

inline bool deviceKey(uint8_t key[32])
{
    static uint8_t cached[32];
    static volatile bool ready = false;
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) {
        uint8_t id[32];
        const size_t n = native_aks_device_id(id, sizeof(id));
        if (!n) return false;
        static const uint8_t domain[] = "UniXNU AppleKeyStore v1";
        const ByteSpan chunks[2] = {{domain, sizeof(domain) - 1}, {id, n}};
        sha256Chunks(chunks, 2, cached);
        wipe(id, sizeof(id));
        __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
    }
    memcpy(key, cached, 32);
    return true;
}
#endif // !TB520FU_AKS_HOST_TEST

inline void wrapTag(const uint8_t key[32], const uint8_t *plain, size_t n, uint8_t tag[kTagBytes])
{
    uint8_t digest[32];
    const uint8_t label = 'T';
    const ByteSpan chunks[3] = {{key, 32}, {&label, 1}, {plain, n}};
    sha256Chunks(chunks, (plain && n) ? 3 : 2, digest);
    memcpy(tag, digest, kTagBytes);
    wipe(digest, sizeof(digest));
}

inline void wrapStream(const uint8_t key[32], const uint8_t tag[kTagBytes],
                       const uint8_t *in, uint8_t *out, size_t n)
{
    const uint8_t label = 'S';
    for (size_t at = 0; at < n; at += 32) {
        const uint8_t ctr[4] = {
            static_cast<uint8_t>(at >> 5), static_cast<uint8_t>(at >> 13),
            static_cast<uint8_t>(at >> 21), static_cast<uint8_t>(at >> 29),
        };
        uint8_t digest[32];
        const ByteSpan chunks[4] = {{key, 32}, {&label, 1}, {tag, kTagBytes}, {ctr, 4}};
        sha256Chunks(chunks, 4, digest);
        for (size_t i = 0; i < 32 && at + i < n; ++i) out[at + i] = static_cast<uint8_t>(in[at + i] ^ digest[i]);
        wipe(digest, sizeof(digest));
    }
}

inline bool userBagUuid(uint32_t uid, uint8_t uuid[16])
{
    uint8_t dev[32], digest[32], ule[4];
    if (!deviceKey(dev)) return false;
    const uint8_t label = 'V';
    putLe32(ule, uid);
    const ByteSpan chunks[3] = {{dev, 32}, {&label, 1}, {ule, 4}};
    sha256Chunks(chunks, 3, digest);
    memcpy(uuid, digest, 16);
    wipe(dev, sizeof(dev));
    wipe(digest, sizeof(digest));
    return true;
}

inline bool userClassKey(uint32_t uid, uint32_t keyclass, uint8_t key[32])
{
    uint8_t dev[32], uuid[16], ule[4], cle[4];
    if (!deviceKey(dev) || !userBagUuid(uid, uuid)) {
        wipe(dev, sizeof(dev));
        return false;
    }
    const uint8_t label = 'K';
    putLe32(ule, uid);
    putLe32(cle, keyclass);
    const ByteSpan chunks[5] = {{dev, 32}, {&label, 1}, {ule, 4}, {uuid, 16}, {cle, 4}};
    sha256Chunks(chunks, 5, key);
    wipe(dev, sizeof(dev));
    wipe(uuid, sizeof(uuid));
    return true;
}

inline bool encodeUserBlob(uint32_t uid, uint8_t blob[kUserBlobBytes])
{
    uint8_t dev[32], digest[32];
    if (!deviceKey(dev)) return false;
    memcpy(blob, "UKB2", 4);
    putLe32(blob + 4, 1);
    putLe32(blob + 8, uid);
    putLe32(blob + 12, 0);
    const uint8_t label = 'B';
    const ByteSpan chunks[3] = {{dev, 32}, {&label, 1}, {blob, 16}};
    sha256Chunks(chunks, 3, digest);
    memcpy(blob + 16, digest, kTagBytes);
    wipe(dev, sizeof(dev));
    wipe(digest, sizeof(digest));
    return true;
}

inline bool decodeUserBlob(const uint8_t *blob, size_t len, uint32_t &uidOut)
{
    if (!blob || len != kUserBlobBytes || memcmp(blob, "UKB2", 4) != 0 ||
        getLe32(blob + 4) != 1 || getLe32(blob + 12) != 0) {
        return false;
    }
    const uint32_t uid = getLe32(blob + 8);
    if (uid != 0 && uid < kMinUserUid) return false;
    uint8_t expected[kUserBlobBytes];
    if (!encodeUserBlob(uid, expected)) return false;
    const bool ok = ctEqual(expected + 16, blob + 16, kTagBytes);
    wipe(expected, sizeof(expected));
    if (!ok) return false;
    uidOut = uid;
    return true;
}

// ---- ASN.1 DER helpers (single-pass validated SET/SEQUENCE reader & sorted writer) ----

struct DerSlice {
    const uint8_t *data = nullptr;
    size_t len = 0;
};

inline bool derKeyIs(const uint8_t *p, size_t n, const char *lit)
{
    const size_t l = strlen(lit);
    return n == l && (l == 0 || memcmp(p, lit, l) == 0);
}

inline bool derHeader(const uint8_t *p, size_t n, size_t &off, uint8_t &tag, size_t &len)
{
    if (!p || off + 2 > n) return false;
    tag = p[off++];
    uint8_t b = p[off++];
    if ((b & 0x80u) == 0) {
        len = b;
    } else {
        const size_t cnt = b & 0x7fu;
        if (cnt == 0 || cnt > 4 || off + cnt > n || p[off] == 0) return false;
        len = 0;
        for (size_t i = 0; i < cnt; ++i) len = (len << 8) | p[off++];
        if (len < 0x80u) return false;
    }
    return len <= n - off;
}

inline bool decodeDerInt64(const uint8_t *p, size_t n, int64_t &out)
{
    if (!p || !n || n > 8) return false;
    if (n > 1 && ((p[0] == 0x00 && (p[1] & 0x80) == 0) || (p[0] == 0xff && (p[1] & 0x80) != 0))) return false;
    uint64_t v = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(p[0])));
    for (size_t i = 1; i < n; ++i) v = (v << 8) | p[i];
    out = static_cast<int64_t>(v);
    return true;
}

struct DerDictItem {
    DerSlice key;
    uint8_t tag;
    DerSlice body, tlv;
};

inline bool derDictNext(const DerSlice &dict, size_t &at, DerDictItem &entry)
{
    uint8_t tag = 0;
    size_t len = 0;
    if (at == 0 && (!dict.data || !derHeader(dict.data, dict.len, at, tag, len) || tag != 0x31 || at + len != dict.len)) {
        at = 0;
        return false;
    }
    if (at == dict.len) return false;
    size_t p = at, keyLen = 0, valueLen = 0;
    if (!derHeader(dict.data, dict.len, p, tag, len) || tag != 0x30) return false;
    const size_t end = p + len;
    if (!derHeader(dict.data, end, p, tag, keyLen) || tag != 0x0c || !keyLen) return false;
    entry.key = DerSlice{dict.data + p, keyLen};
    p += keyLen;
    const size_t value = p;
    if (!derHeader(dict.data, end, p, entry.tag, valueLen) || p + valueLen != end) return false;
    entry.body = DerSlice{dict.data + p, valueLen};
    entry.tlv = DerSlice{dict.data + value, end - value};
    at = end;
    return true;
}

inline bool derDictLookup(const uint8_t *p, size_t n, const char *wantKey,
                          bool &found, uint8_t &valTag, DerSlice &valBody, DerSlice &valTlv)
{
    found = false;
    valTag = 0;
    valBody = {};
    valTlv = {};
    const DerSlice dict{p, n};
    DerDictItem e{};
    size_t at = 0;
    while (derDictNext(dict, at, e)) {
        if (!derKeyIs(e.key.data, e.key.len, wantKey)) continue;
        if (found) return false;
        found = true;
        valTag = e.tag;
        valBody = e.body;
        valTlv = e.tlv;
    }
    return at && at == n;
}

// Reject constrained SecAccessControl ACLs (passcode/biometrics/app-password "prp")
// because software keys cannot enforce Secure Enclave access constraints.
inline bool refKeyUseIsUnconstrained(const DerSlice &external)
{
    bool found = false;
    uint8_t tag = 0;
    DerSlice body{}, acl{};
    if (!external.len || external.data[0] != 0x31) return true;
    if (!derDictLookup(external.data, external.len, "acl", found, tag, body, acl)) return false;
    if (!found) return true;
    DerDictItem e{};
    size_t at = 0;
    while (derDictNext(acl, at, e)) {
        const bool operation = e.key.data[0] == 'o' || derKeyIs(e.key.data, e.key.len, "dacl");
        if (!operation || e.tag != 0x01 || e.body.len != 1 || !e.body.data[0]) return false;
    }
    return at && at == acl.len;
}

struct DerWriter {
    uint8_t *p;
    size_t cap;
    size_t n = 0;
    bool ok = true;

    static size_t lenWidth(size_t l)
    {
        if (l < 0x80u) return 1;
        size_t cnt = 0;
        for (size_t t = l; t; t >>= 8) ++cnt;
        return 1 + cnt;
    }
    void put(uint8_t b)
    {
        if (ok && n < cap) p[n++] = b;
        else ok = false;
    }
    void putBytes(const uint8_t *src, size_t l)
    {
        if (!l) return;
        if (ok && l <= cap - n) {
            memcpy(p + n, src, l);
            n += l;
        } else {
            ok = false;
        }
    }
    void len(size_t l)
    {
        if (l < 0x80u) {
            put(static_cast<uint8_t>(l));
            return;
        }
        uint8_t tmp[8];
        size_t cnt = 0;
        for (size_t t = l; t; t >>= 8) tmp[cnt++] = static_cast<uint8_t>(t & 0xffu);
        put(static_cast<uint8_t>(0x80u | cnt));
        while (cnt--) put(tmp[cnt]);
    }
};

inline size_t derIntegerContent(int64_t v, uint8_t out[9])
{
    const uint64_t uv = static_cast<uint64_t>(v);
    uint8_t raw[8];
    for (int i = 0; i < 8; ++i) raw[i] = static_cast<uint8_t>(uv >> (56 - 8 * i));
    size_t start = 0;
    if (v >= 0) {
        while (start < 7 && raw[start] == 0 && (raw[start + 1] & 0x80) == 0) ++start;
    } else {
        while (start < 7 && raw[start] == 0xff && (raw[start + 1] & 0x80) != 0) ++start;
    }
    size_t n = 0;
    while (start < 8) out[n++] = raw[start++];
    return n;
}

struct DerDictField {
    const char *key;
    uint8_t tag; // 0x02 = INTEGER, 0x04 = OCTET STRING, 0 = raw TLV
    int64_t intVal;
    const uint8_t *bytes;
    size_t len;
};

inline size_t encodeSortedDerDict(const DerDictField *fields, size_t count,
                                  uint8_t *out, size_t cap, uint8_t *scratch, size_t scratchCap)
{
    if (count > 12) return 0;
    struct Slice { size_t off, len; } slices[12];
    DerWriter sw{scratch, scratchCap};
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        uint8_t intBuf[9];
        const size_t kl = strlen(fields[i].key);
        const size_t keyPart = 1 + DerWriter::lenWidth(kl) + kl;
        const size_t valLen = fields[i].tag == 0x02 ? derIntegerContent(fields[i].intVal, intBuf) : fields[i].len;
        const size_t valPart = fields[i].tag == 0 ? valLen : (1 + DerWriter::lenWidth(valLen) + valLen);
        const size_t body = keyPart + valPart;
        const size_t start = sw.n;
        sw.put(0x30);
        sw.len(body);
        sw.put(0x0c);
        sw.len(kl);
        sw.putBytes(reinterpret_cast<const uint8_t *>(fields[i].key), kl);
        if (fields[i].tag == 0) {
            sw.putBytes(fields[i].bytes, valLen);
        } else {
            sw.put(fields[i].tag);
            sw.len(valLen);
            sw.putBytes(fields[i].tag == 0x02 ? intBuf : fields[i].bytes, valLen);
        }
        if (!sw.ok) return 0;
        slices[i] = Slice{start, sw.n - start};
        total += slices[i].len;
    }
    for (size_t i = 1; i < count; ++i) {
        const Slice cur = slices[i];
        size_t j = i;
        while (j > 0) {
            const Slice prev = slices[j - 1];
            const size_t cmpLen = prev.len < cur.len ? prev.len : cur.len;
            const int cmp = memcmp(scratch + prev.off, scratch + cur.off, cmpLen);
            if (cmp < 0 || (cmp == 0 && prev.len <= cur.len)) break;
            slices[j] = prev;
            --j;
        }
        slices[j] = cur;
    }
    DerWriter w{out, cap};
    w.put(0x31);
    w.len(total);
    for (size_t i = 0; i < count; ++i) w.putBytes(scratch + slices[i].off, slices[i].len);
    return w.ok ? w.n : 0;
}

inline size_t encodeDerOctetString(const uint8_t *bytes, size_t n, uint8_t *out, size_t cap)
{
    DerWriter w{out, cap};
    w.put(0x04);
    w.len(n);
    w.putBytes(bytes, n);
    return w.ok ? w.n : 0;
}

inline size_t encodeDeviceState(uint8_t *out, size_t cap, int64_t ss, int64_t sls, int64_t bh)
{
    const DerDictField fields[10] = {
        {"bh", 0x02, bh, nullptr, 0},
        {"sas", 0x02, 0, nullptr, 0},
        {"sb", 0x02, 0, nullptr, 0},
        {"sfa", 0x02, 0, nullptr, 0},
        {"sgpe", 0x02, 0, nullptr, 0},
        {"sgs", 0x02, 0, nullptr, 0},
        {"sls", 0x02, sls, nullptr, 0},
        {"sms", 0x02, 0, nullptr, 0},
        {"srcd", 0x02, 0, nullptr, 0},
        {"ss", 0x02, ss, nullptr, 0},
    };
    uint8_t scratch[192];
    return encodeSortedDerDict(fields, 10, out, cap, scratch, sizeof(scratch));
}

// ---- Per-UID software user keybag store (adapted from onepluspad-2pro-macos@111362e0) ----

class UserBagStore {
    struct Node {
        uint32_t uid;
        bool registered;
        bool unlocked;
        Node *next;
    };
    struct Staging {
        bool active;
        bool unlocked;
        uint32_t uid;
    };
#ifndef TB520FU_AKS_HOST_TEST
    IOLock *fLock = nullptr;
    void lock() const { if (fLock) IOLockLock(fLock); }
    void unlock() const { if (fLock) IOLockUnlock(fLock); }
    static Node *allocNode() {
        Node *n = static_cast<Node *>(IOMallocData(sizeof(Node)));
        if (n) memset(n, 0, sizeof(Node));
        return n;
    }
    static void freeNode(Node *n) { IOFreeData(n, sizeof(Node)); }
#else
    void lock() const {}
    void unlock() const {}
    static Node *allocNode() { return static_cast<Node *>(calloc(1, sizeof(Node))); }
    static void freeNode(Node *n) { free(n); }
#endif
    Node *fHead = nullptr;
    Staging fStaging{false, false, 0};

    Node *findLocked(uint32_t uid) const
    {
        for (Node *n = fHead; n; n = n->next) {
            if (n->uid == uid) return n;
        }
        return nullptr;
    }

    Node *ensureLocked(uint32_t uid, bool defaultUnlocked)
    {
        if (Node *n = findLocked(uid)) return n;
        Node *n = allocNode();
        if (!n) return nullptr;
        n->uid = uid;
        n->registered = false;
        n->unlocked = defaultUnlocked;
        n->next = fHead;
        fHead = n;
        return n;
    }

public:
    bool init()
    {
#ifndef TB520FU_AKS_HOST_TEST
        if (!fLock) fLock = IOLockAlloc();
        return fLock != nullptr;
#else
        return true;
#endif
    }

    void destroy()
    {
        lock();
        Node *n = fHead;
        fHead = nullptr;
        fStaging = Staging{false, false, 0};
        unlock();
        while (n) {
            Node *next = n->next;
            freeNode(n);
            n = next;
        }
#ifndef TB520FU_AKS_HOST_TEST
        if (fLock) {
            IOLockFree(fLock);
            fLock = nullptr;
        }
#endif
    }

    int32_t createBag(int32_t &handleOut)
    {
        uint8_t dev[32];
        if (!deviceKey(dev)) return kRcError;
        wipe(dev, sizeof(dev));
        lock();
        fStaging = Staging{true, true, 0};
        unlock();
        handleOut = kStagingHandle;
        return kRcSuccess;
    }

    int32_t loadBag(const uint8_t *blob, size_t len, int32_t &handleOut)
    {
        uint32_t uid = 0;
        if (!decodeUserBlob(blob, len, uid)) return kRcError;
        lock();
        fStaging = Staging{true, false, uid};
        unlock();
        handleOut = kStagingHandle;
        return kRcSuccess;
    }

    int32_t saveBag(uint64_t rawHandle, uint8_t blob[kUserBlobBytes])
    {
        int32_t h = 0;
        if (!normHandle(rawHandle, h)) return kRcError;
        uint32_t uid = 0;
        bool ok = false;
        lock();
        if (h == kStagingHandle) {
            ok = fStaging.active;
            uid = fStaging.uid;
        } else if (h < -3) {
            const int64_t neg = -static_cast<int64_t>(h);
            if (neg >= kMinUserUid && neg <= 0x7fffffffLL) {
                Node *n = findLocked(static_cast<uint32_t>(neg));
                if (n && n->registered) {
                    ok = true;
                    uid = n->uid;
                }
            }
        }
        unlock();
        if (!ok) return kRcError;
        return encodeUserBlob(uid, blob) ? kRcSuccess : kRcError;
    }

    int32_t setSystem(uint64_t rawHandle, uint64_t rawTarget, uint32_t callerUid)
    {
        int32_t h = 0, t = 0;
        if (!normHandle(rawHandle, h) || !normHandle(rawTarget, t) || h != kStagingHandle) return kRcError;
        uint32_t uid = 0;
        if (t == 0) uid = 0;
        else if (t == kDeviceHandle) uid = callerUid;
        else if (t >= static_cast<int32_t>(kMinUserUid)) uid = static_cast<uint32_t>(t);
        else return kRcError;

        lock();
        if (!fStaging.active || (uid != 0 && fStaging.uid != 0 && fStaging.uid != uid)) {
            unlock();
            return kRcError;
        }
        int32_t rc = kRcSuccess;
        if (uid >= kMinUserUid) {
            Node *n = ensureLocked(uid, fStaging.unlocked);
            if (!n) {
                rc = kRcNoMemory;
            } else {
                n->registered = true;
                n->unlocked = fStaging.unlocked;
                fStaging.uid = uid;
            }
        }
        unlock();
        return rc;
    }

    int32_t unloadBag(uint64_t rawHandle)
    {
        int32_t h = 0;
        if (!normHandle(rawHandle, h)) return kRcError;
        bool ok = false;
        lock();
        if (h == kStagingHandle) {
            ok = fStaging.active;
            fStaging = Staging{false, false, 0};
        } else if (h < -3) {
            const int64_t neg = -static_cast<int64_t>(h);
            if (neg >= kMinUserUid && neg <= 0x7fffffffLL) {
                if (Node *n = findLocked(static_cast<uint32_t>(neg)); n && n->registered) {
                    n->registered = false;
                    n->unlocked = false;
                    ok = true;
                }
            }
        }
        unlock();
        return ok ? kRcSuccess : kRcError;
    }

    int32_t setUnlocked(uint64_t rawHandle, bool unlocked)
    {
        int32_t h = 0;
        if (!normHandle(rawHandle, h)) return kRcError;
        int32_t rc = kRcError;
        lock();
        if (h == kStagingHandle) {
            if (fStaging.active) {
                fStaging.unlocked = unlocked;
                if (fStaging.uid >= kMinUserUid) {
                    if (Node *n = ensureLocked(fStaging.uid, unlocked)) n->unlocked = unlocked;
                }
                rc = kRcSuccess;
            }
        } else if (h < -3) {
            const int64_t neg = -static_cast<int64_t>(h);
            if (neg >= kMinUserUid && neg <= 0x7fffffffLL) {
                Node *n = ensureLocked(static_cast<uint32_t>(neg), unlocked);
                if (!n) {
                    rc = kRcNoMemory;
                } else {
                    n->unlocked = unlocked;
                    rc = kRcSuccess;
                }
            }
        }
        unlock();
        return rc;
    }

    bool queryStaging(uint32_t &uidOut, bool &unlockedOut) const
    {
        lock();
        const bool ok = fStaging.active;
        if (ok) {
            uidOut = fStaging.uid;
            unlockedOut = fStaging.unlocked;
        }
        unlock();
        return ok;
    }

    bool queryUser(uint32_t uid, bool requireRegistered, bool &unlockedOut) const
    {
        if (uid < kMinUserUid) return false;
        lock();
        const Node *n = findLocked(uid);
        bool ok = false;
        if (requireRegistered) {
            if (n && n->registered) {
                unlockedOut = n->unlocked;
                ok = true;
            }
        } else {
            unlockedOut = n ? n->unlocked : true;
            ok = true;
        }
        unlock();
        return ok;
    }
};

#ifndef TB520FU_AKS_HOST_TEST

// ---- Prelinked com.apple.kec.corecrypto runtime binding (macOS 27.3 26C5035r) ----
// Verified against kernelcache.release.mac17j (SHA-256 d1003b5143ffd88439b4d45b6017f587171cfe6855660bed05370a2ea5db9fe9).
struct ccec_cp;
struct ccrng_state;
struct cckem_info;
struct cckem_full_ctx { const struct cckem_info *info; };
struct cckem_pub_ctx { const struct cckem_info *info; };
using ccec_const_cp_t = const struct ccec_cp *;
using ccec_full_ctx_t = void *;
using ccec_pub_ctx_t = void *;
using cckem_full_ctx_t = struct cckem_full_ctx *;
using cckem_pub_ctx_t = struct cckem_pub_ctx *;

struct CoreCryptoApi {
    ccec_const_cp_t (*ccec_cp_256)(void);
    ccec_const_cp_t (*ccec_cp_384)(void);
    struct ccrng_state *(*ccrng)(int *);
    int (*ccec_compact_generate_key)(ccec_const_cp_t, struct ccrng_state *, ccec_full_ctx_t);
    void (*ccec_x963_export)(int, uint8_t *, ccec_full_ctx_t);
    int (*ccec_x963_import_priv)(ccec_const_cp_t, size_t, const uint8_t *, ccec_full_ctx_t);
    int (*ccec_x963_import_pub)(ccec_const_cp_t, size_t, const uint8_t *, ccec_pub_ctx_t);
    int (*ccec_compact_import_pub)(ccec_const_cp_t, size_t, const uint8_t *, ccec_pub_ctx_t);
    int (*ccec_sign)(ccec_full_ctx_t, size_t, const uint8_t *, size_t *, uint8_t *, struct ccrng_state *);
    int (*ccecdh_compute_shared_secret)(ccec_full_ctx_t, ccec_pub_ctx_t, size_t *, uint8_t *, struct ccrng_state *);
    const struct cckem_info *(*cckem_kyber768)(void);
    const struct cckem_info *(*cckem_kyber1024)(void);
    const struct cckem_info *(*cckem_mlkem768)(void);
    const struct cckem_info *(*cckem_mlkem1024)(void);
    size_t (*cckem_sizeof_full_ctx)(const struct cckem_info *);
    size_t (*cckem_sizeof_pub_ctx)(const struct cckem_info *);
    void (*cckem_full_ctx_init)(cckem_full_ctx_t, const struct cckem_info *);
    void (*cckem_pub_ctx_init)(cckem_pub_ctx_t, const struct cckem_info *);
    cckem_pub_ctx_t (*cckem_public_ctx)(cckem_full_ctx_t);
    int (*cckem_generate_key)(cckem_full_ctx_t, struct ccrng_state *);
    int (*cckem_encapsulate)(const cckem_pub_ctx_t, size_t, uint8_t *, size_t, uint8_t *, struct ccrng_state *);
    int (*cckem_decapsulate)(const cckem_full_ctx_t, size_t, const uint8_t *, size_t, uint8_t *);
    int (*cckem_export_pubkey)(const cckem_pub_ctx_t, size_t *, uint8_t *);
    int (*cckem_export_privkey)(const cckem_full_ctx_t, size_t *, uint8_t *);
    int (*cckem_import_privkey)(const struct cckem_info *, size_t, const uint8_t *, cckem_full_ctx_t);
    int (*cckem_import_pubkey)(const struct cckem_info *, size_t, const uint8_t *, cckem_pub_ctx_t);
    size_t (*cckem_encapsulated_key_nbytes_info)(const struct cckem_info *);
    size_t (*cckem_shared_key_nbytes_info)(const struct cckem_info *);
    size_t (*cckem_pubkey_nbytes_info)(const struct cckem_info *);
    size_t (*cckem_privkey_nbytes_info)(const struct cckem_info *);
};

CoreCryptoApi gCc = {};
volatile uint32_t gCcState = 0; // 0 = uninit, 1 = ok, 2 = failed

template <typename Fn>
inline Fn bindCcFunc(uint64_t linkedVa, int64_t slide)
{
    void *raw = reinterpret_cast<void *>(static_cast<uintptr_t>(linkedVa + static_cast<uint64_t>(slide)));
    void *signedPtr = ptrauth_sign_unauthenticated(raw, ptrauth_key_function_pointer, 0);
    return reinterpret_cast<Fn>(signedPtr);
}

bool ensureCoreCrypto()
{
    const uint32_t st = __atomic_load_n(&gCcState, __ATOMIC_ACQUIRE);
    if (st == 1u) return true;
    if (st == 2u) return false;
    if (!g_crypto_funcs) return false;

    constexpr uint64_t kLinkedCcrng = 0xfffffe000b8ed440ULL;
    constexpr uint64_t kLinkedAesCbcEnc = 0xfffffe0008ab3628ULL;

    bool haveSlide = false;
    int64_t slide = 0;
    if (g_crypto_funcs->ccrng_fn) {
        const uintptr_t live = reinterpret_cast<uintptr_t>(
            ptrauth_strip(reinterpret_cast<void *>(g_crypto_funcs->ccrng_fn), ptrauth_key_function_pointer));
        const int64_t s = static_cast<int64_t>(live - static_cast<uintptr_t>(kLinkedCcrng));
        if ((static_cast<uint64_t>(s) & 0x3fffULL) == 0ULL) {
            slide = s;
            haveSlide = true;
        }
    }
    if (!haveSlide && g_crypto_funcs->ccaes_cbc_encrypt) {
        const uintptr_t live = reinterpret_cast<uintptr_t>(g_crypto_funcs->ccaes_cbc_encrypt);
        const int64_t s = static_cast<int64_t>(live - static_cast<uintptr_t>(kLinkedAesCbcEnc));
        if ((static_cast<uint64_t>(s) & 0x3fffULL) == 0ULL) {
            slide = s;
            haveSlide = true;
        }
    }
    if (!haveSlide) {
        __atomic_store_n(&gCcState, 2u, __ATOMIC_RELEASE);
        printf("TB520FU AKS: corecrypto slide check failed (ccrng=%p aes=%p)\n",
               reinterpret_cast<void *>(g_crypto_funcs->ccrng_fn),
               static_cast<const void *>(g_crypto_funcs->ccaes_cbc_encrypt));
        return false;
    }

    gCc.ccec_cp_256 = bindCcFunc<decltype(gCc.ccec_cp_256)>(0xfffffe000b8bb358ULL, slide);
    gCc.ccec_cp_384 = bindCcFunc<decltype(gCc.ccec_cp_384)>(0xfffffe000b8bbfa0ULL, slide);
    gCc.ccrng = bindCcFunc<decltype(gCc.ccrng)>(0xfffffe000b8ed440ULL, slide);
    gCc.ccec_compact_generate_key = bindCcFunc<decltype(gCc.ccec_compact_generate_key)>(0xfffffe000b8e6d50ULL, slide);
    gCc.ccec_x963_export = bindCcFunc<decltype(gCc.ccec_x963_export)>(0xfffffe000b8c6b28ULL, slide);
    gCc.ccec_x963_import_priv = bindCcFunc<decltype(gCc.ccec_x963_import_priv)>(0xfffffe000b8c6d60ULL, slide);
    gCc.ccec_x963_import_pub = bindCcFunc<decltype(gCc.ccec_x963_import_pub)>(0xfffffe000b8c7044ULL, slide);
    gCc.ccec_compact_import_pub = bindCcFunc<decltype(gCc.ccec_compact_import_pub)>(0xfffffe000b89acccULL, slide);
    gCc.ccec_sign = bindCcFunc<decltype(gCc.ccec_sign)>(0xfffffe000b8c580cULL, slide);
    gCc.ccecdh_compute_shared_secret = bindCcFunc<decltype(gCc.ccecdh_compute_shared_secret)>(0xfffffe000b8ca5acULL, slide);
    gCc.cckem_kyber768 = bindCcFunc<decltype(gCc.cckem_kyber768)>(0xfffffe000b8ce078ULL, slide);
    gCc.cckem_kyber1024 = bindCcFunc<decltype(gCc.cckem_kyber1024)>(0xfffffe000b8ce150ULL, slide);
    gCc.cckem_mlkem768 = bindCcFunc<decltype(gCc.cckem_mlkem768)>(0xfffffe000b8d2184ULL, slide);
    gCc.cckem_mlkem1024 = bindCcFunc<decltype(gCc.cckem_mlkem1024)>(0xfffffe000b8bc4e4ULL, slide);
    gCc.cckem_sizeof_full_ctx = bindCcFunc<decltype(gCc.cckem_sizeof_full_ctx)>(0xfffffe000b8c0d78ULL, slide);
    gCc.cckem_sizeof_pub_ctx = bindCcFunc<decltype(gCc.cckem_sizeof_pub_ctx)>(0xfffffe000b8c0d88ULL, slide);
    gCc.cckem_full_ctx_init = bindCcFunc<decltype(gCc.cckem_full_ctx_init)>(0xfffffe000b8c0d98ULL, slide);
    gCc.cckem_pub_ctx_init = bindCcFunc<decltype(gCc.cckem_pub_ctx_init)>(0xfffffe000b8c0dd0ULL, slide);
    gCc.cckem_public_ctx = bindCcFunc<decltype(gCc.cckem_public_ctx)>(0xfffffe000b8c0e08ULL, slide);
    gCc.cckem_generate_key = bindCcFunc<decltype(gCc.cckem_generate_key)>(0xfffffe000b8c0a90ULL, slide);
    gCc.cckem_encapsulate = bindCcFunc<decltype(gCc.cckem_encapsulate)>(0xfffffe000b8f6cccULL, slide);
    gCc.cckem_decapsulate = bindCcFunc<decltype(gCc.cckem_decapsulate)>(0xfffffe000b8f6e38ULL, slide);
    gCc.cckem_export_pubkey = bindCcFunc<decltype(gCc.cckem_export_pubkey)>(0xfffffe000b8c0b50ULL, slide);
    gCc.cckem_export_privkey = bindCcFunc<decltype(gCc.cckem_export_privkey)>(0xfffffe000b8c0b98ULL, slide);
    gCc.cckem_import_privkey = bindCcFunc<decltype(gCc.cckem_import_privkey)>(0xfffffe000b8c0c50ULL, slide);
    gCc.cckem_import_pubkey = bindCcFunc<decltype(gCc.cckem_import_pubkey)>(0xfffffe000b8c0b68ULL, slide);
    gCc.cckem_encapsulated_key_nbytes_info = bindCcFunc<decltype(gCc.cckem_encapsulated_key_nbytes_info)>(0xfffffe000b8c0d30ULL, slide);
    gCc.cckem_shared_key_nbytes_info = bindCcFunc<decltype(gCc.cckem_shared_key_nbytes_info)>(0xfffffe000b8c0d3cULL, slide);
    gCc.cckem_pubkey_nbytes_info = bindCcFunc<decltype(gCc.cckem_pubkey_nbytes_info)>(0xfffffe000b8c0cf8ULL, slide);
    gCc.cckem_privkey_nbytes_info = bindCcFunc<decltype(gCc.cckem_privkey_nbytes_info)>(0xfffffe000b8c0d14ULL, slide);

    int rngErr = 0;
    if (!gCc.ccec_cp_256() || !gCc.ccrng(&rngErr) || rngErr != 0) {
        __atomic_store_n(&gCcState, 2u, __ATOMIC_RELEASE);
        printf("TB520FU AKS: corecrypto self-check failed rngErr=%d\n", rngErr);
        return false;
    }
    __atomic_store_n(&tb520fu_aks_corecrypto_bound, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&gCcState, 1u, __ATOMIC_RELEASE);
    printf("TB520FU AKS: corecrypto EC+KEM bound (slide=0x%llx)\n", static_cast<unsigned long long>(slide));
    return true;
}

UserBagStore gStore;
volatile uint32_t gNotifyArmed = 0;

struct ScopedBuf {
    uint8_t *data = nullptr;
    size_t len = 0;
    ScopedBuf() = default;
    ScopedBuf(const ScopedBuf &) = delete;
    ScopedBuf &operator=(const ScopedBuf &) = delete;
    ~ScopedBuf()
    {
        if (data) {
            wipe(data, len);
            IOFreeData(data, len);
        }
    }
    int32_t alloc(size_t n)
    {
        if (!n) return kRcBadArgument;
        if (data) {
            wipe(data, len);
            IOFreeData(data, len);
            data = nullptr;
            len = 0;
        }
        data = static_cast<uint8_t *>(IOMallocData(n));
        if (!data) return kRcNoMemory;
        len = n;
        return kRcSuccess;
    }
};

int32_t readInput(IOExternalMethodArguments *args, uint8_t *dst, size_t cap, size_t &lenOut)
{
    lenOut = 0;
    if (args->structureInputDescriptor) {
        IOMemoryDescriptor *md = args->structureInputDescriptor;
        const size_t n = md->getLength();
        if (!n || n > cap) return kRcBadArgument;
        const IOReturn prep = md->prepare(kIODirectionOut);
        if (prep != kIOReturnSuccess) return static_cast<int32_t>(prep);
        const IOByteCount got = md->readBytes(0, dst, n);
        md->complete(kIODirectionOut);
        if (got != n) return kRcError;
        lenOut = n;
        return kRcSuccess;
    }
    if (!args->structureInput || !args->structureInputSize || args->structureInputSize > cap) {
        return kRcBadArgument;
    }
    memcpy(dst, args->structureInput, args->structureInputSize);
    lenOut = args->structureInputSize;
    return kRcSuccess;
}

int32_t readInputAlloc(IOExternalMethodArguments *args, size_t maxBytes, ScopedBuf &buf)
{
    const size_t n = args->structureInputDescriptor ? args->structureInputDescriptor->getLength()
                                                    : args->structureInputSize;
    if (!n || n > maxBytes) return kRcBadArgument;
    int32_t rc = buf.alloc(n);
    if (rc != kRcSuccess) return rc;
    size_t got = 0;
    rc = readInput(args, buf.data, buf.len, got);
    if (rc != kRcSuccess || got != buf.len) return rc != kRcSuccess ? rc : kRcBadArgument;
    return kRcSuccess;
}

int32_t writeOutput(IOExternalMethodArguments *args, const uint8_t *data, size_t n)
{
    if (args->structureOutputDescriptor) {
        IOMemoryDescriptor *md = args->structureOutputDescriptor;
        if (n > md->getLength()) return kRcNoSpace;
        if (n > 0) {
            const IOReturn prep = md->prepare(kIODirectionIn);
            if (prep != kIOReturnSuccess) return static_cast<int32_t>(prep);
            const IOByteCount wrote = md->writeBytes(0, data, n);
            md->complete(kIODirectionIn);
            if (wrote != n) return kRcNoSpace;
        }
        args->structureOutputDescriptorSize = static_cast<uint32_t>(n);
        return kRcSuccess;
    }
    if (n > 0) {
        if (!args->structureOutput || n > args->structureOutputSize) return kRcNoSpace;
        memcpy(args->structureOutput, data, n);
    }
    args->structureOutputSize = static_cast<uint32_t>(n);
    return kRcSuccess;
}

int32_t resolveUser(uint64_t raw, bool forCrypto, uint32_t caps, uint32_t callerUid,
                    uint32_t &uidOut, int32_t &canonOut, bool &unlockedOut)
{
    int32_t h = 0;
    if (!normHandle(raw, h)) return kRcError;
    if (h == kStagingHandle) {
        if ((caps & kCapBags) == 0 || forCrypto) return kRcError;
        uint32_t uid = 0;
        bool unlocked = false;
        if (!gStore.queryStaging(uid, unlocked)) return kRcError;
        uidOut = uid;
        canonOut = kStagingHandle;
        unlockedOut = unlocked;
        return kRcSuccess;
    }
    if (h == kSessionHandle) {
        if ((caps & kCapKeys) == 0 || callerUid < kMinUserUid) return kRcError;
        bool unlocked = false;
        if (!gStore.queryUser(callerUid, false, unlocked)) return kRcError;
        uidOut = callerUid;
        canonOut = -static_cast<int32_t>(callerUid);
        unlockedOut = unlocked;
        return kRcSuccess;
    }
    if (h < -3) {
        if (h == kSystemKeychainHandle) return kRcError;
        const int64_t neg = -static_cast<int64_t>(h);
        if (neg < kMinUserUid || neg > 0x7fffffffLL) return kRcNotFound;
        const uint32_t uid = static_cast<uint32_t>(neg);
        if ((caps & kCapBags) != 0 && !forCrypto) {
            bool unlocked = false;
            if (!gStore.queryUser(uid, true, unlocked)) return kRcNotFound;
            uidOut = uid;
            canonOut = h;
            unlockedOut = unlocked;
            return kRcSuccess;
        }
        if ((caps & kCapKeys) != 0 && callerUid >= kMinUserUid && uid == callerUid) {
            bool unlocked = false;
            if (!gStore.queryUser(uid, false, unlocked)) return kRcError;
            uidOut = uid;
            canonOut = h;
            unlockedOut = unlocked;
            return kRcSuccess;
        }
        return kRcNotFound;
    }
    return kRcError;
}

// ---- Software EC & Kyber/ML-KEM Reference Keys (selector 43) ----

struct RefKeyMeta {
    int64_t keyType;
    int64_t bagClass;
    bool hasRko;
    int64_t rko;
    uint8_t kid[kRefKeyUuidBytes];
    uint8_t pub[kMaxRefKeyPubBytes];
    size_t pubLen;
    DerSlice edTlv;
};

int32_t validateRefKeyClass(int64_t bc)
{
    const uint32_t cls = static_cast<uint32_t>(bc) & kRefKeyClassMask;
    if (cls == 0) return kRcBadArgument;
    if (cls == kRefKeyClassWku) return kRcNotPermitted;
    return kRcSuccess;
}

bool refKeyCurve(int64_t kt, ccec_const_cp_t &cp, size_t &primeSize)
{
    if (kt == kRefKeyTypeEc256 || kt == kRefKeyTypeEc256Compact) {
        cp = gCc.ccec_cp_256();
        primeSize = 32;
        return cp != nullptr;
    }
    if (kt == kRefKeyTypeEc384 || kt == kRefKeyTypeEc384Compact) {
        cp = gCc.ccec_cp_384();
        primeSize = 48;
        return cp != nullptr;
    }
    return false;
}

bool refKeyKem(int64_t kt, const struct cckem_info *&info, size_t &pubLen, size_t &privLen,
               size_t &encLen, size_t &sharedLen)
{
    if (kt == kRefKeyTypeKyber768) info = gCc.cckem_kyber768();
    else if (kt == kRefKeyTypeKyber1024) info = gCc.cckem_kyber1024();
    else if (kt == kRefKeyTypeMlKem768) info = gCc.cckem_mlkem768();
    else if (kt == kRefKeyTypeMlKem1024) info = gCc.cckem_mlkem1024();
    else return false;
    if (!info) return false;
    pubLen = gCc.cckem_pubkey_nbytes_info(info);
    privLen = gCc.cckem_privkey_nbytes_info(info);
    encLen = gCc.cckem_encapsulated_key_nbytes_info(info);
    sharedLen = gCc.cckem_shared_key_nbytes_info(info);
    return pubLen > 0 && privLen > 0 && encLen > 0 && sharedLen > 0 &&
           pubLen <= kMaxRefKeyPubBytes && pubLen + privLen <= kMaxRefKeyFullBytes &&
           encLen <= kMaxRefKeyDerBytes && sharedLen <= 64;
}

bool refKeyBaseKey(uint32_t scopeUid, int64_t bagClass, uint8_t key[32])
{
    uint8_t bag[32];
    const bool ok = (scopeUid == 0)
                        ? deviceKey(bag)
                        : userClassKey(scopeUid, static_cast<uint32_t>(bagClass & 0x1f), bag);
    if (ok) {
        static const uint8_t kDom[] = "TB520FU-AKS-RK-v1";
        const ByteSpan chunk{bag, sizeof(bag)};
        hmacSha256(kDom, sizeof(kDom) - 1, &chunk, 1, key);
    }
    wipe(bag, sizeof(bag));
    return ok;
}

void refKeyStreamXor(const uint8_t encKey[32], const uint8_t nonce[kRefKeyNonceBytes],
                     const uint8_t *in, uint8_t *out, size_t n)
{
    uint8_t block[32], ctr[4];
    for (size_t at = 0; at < n; at += 32) {
        putLe32(ctr, static_cast<uint32_t>(at / 32));
        const ByteSpan chunks[3] = {{encKey, 32}, {nonce, kRefKeyNonceBytes}, {ctr, 4}};
        sha256Chunks(chunks, 3, block);
        for (size_t i = 0; i < 32 && at + i < n; ++i) out[at + i] = static_cast<uint8_t>(in[at + i] ^ block[i]);
    }
    wipe(block, sizeof(block));
}

void refKeyDeriveKeys(const uint8_t baseKey[32], uint32_t scopeUid, int64_t bagClass,
                      const uint8_t nonce[kRefKeyNonceBytes], uint8_t encKey[32], uint8_t macKey[32])
{
    uint8_t scopeLe[4], bcLe[8];
    putLe32(scopeLe, scopeUid);
    putLe64(bcLe, static_cast<uint64_t>(bagClass));
    static const uint8_t kEncDom[] = "AKS-RK-ENC-v1";
    static const uint8_t kMacDom[] = "AKS-RK-MAC-v1";
    const ByteSpan encChunks[4] = {{kEncDom, sizeof(kEncDom) - 1}, {scopeLe, 4}, {bcLe, 8}, {nonce, kRefKeyNonceBytes}};
    const ByteSpan macChunks[4] = {{kMacDom, sizeof(kMacDom) - 1}, {scopeLe, 4}, {bcLe, 8}, {nonce, kRefKeyNonceBytes}};
    hmacSha256(baseKey, 32, encChunks, 4, encKey);
    hmacSha256(baseKey, 32, macChunks, 4, macKey);
}

void refKeyMac(const uint8_t macKey[32], uint32_t scopeUid, const RefKeyMeta &m,
               const uint8_t *ct, size_t ctLen, uint8_t tagOut[kRefKeyMacBytes])
{
    uint8_t hdr[29], pubLenLe[4], edLenLe[4];
    memcpy(hdr, "RK1", 4);
    putLe32(hdr + 4, scopeUid);
    putLe64(hdr + 8, static_cast<uint64_t>(m.bagClass));
    putLe32(hdr + 16, static_cast<uint32_t>(m.keyType));
    hdr[20] = m.hasRko ? 1 : 0;
    putLe64(hdr + 21, static_cast<uint64_t>(m.rko));
    putLe32(pubLenLe, static_cast<uint32_t>(m.pubLen));
    putLe32(edLenLe, static_cast<uint32_t>(m.edTlv.len));
    const ByteSpan chunks[7] = {
        {hdr, sizeof(hdr)}, {m.kid, kRefKeyUuidBytes}, {pubLenLe, 4}, {m.pub, m.pubLen},
        {edLenLe, 4}, {m.edTlv.data, m.edTlv.len}, {ct, ctLen},
    };
    hmacSha256(macKey, 32, chunks, 7, tagOut);
}

bool refKeyWrap(uint32_t scopeUid, const RefKeyMeta &m, const uint8_t *rawFull, size_t fullLen,
                uint8_t *pdOut, size_t &pdLenOut)
{
    uint8_t baseKey[32], encKey[32], macKey[32];
    if (!refKeyBaseKey(scopeUid, m.bagClass, baseKey)) return false;
    randomBytes(pdOut, kRefKeyNonceBytes);
    refKeyDeriveKeys(baseKey, scopeUid, m.bagClass, pdOut, encKey, macKey);
    refKeyStreamXor(encKey, pdOut, rawFull, pdOut + kRefKeyNonceBytes, fullLen);
    refKeyMac(macKey, scopeUid, m, pdOut + kRefKeyNonceBytes, fullLen, pdOut + kRefKeyNonceBytes + fullLen);
    pdLenOut = kRefKeyNonceBytes + fullLen + kRefKeyMacBytes;
    wipe(baseKey, sizeof(baseKey));
    wipe(encKey, sizeof(encKey));
    wipe(macKey, sizeof(macKey));
    return true;
}

int32_t refKeyEncodeBlob(const RefKeyMeta &m, const uint8_t *pd, size_t pdLen, ScopedBuf &outBuf, size_t &outLen)
{
    ScopedBuf innerWork;
    int32_t rc = innerWork.alloc(2 * kMaxRefKeyDerBytes);
    if (rc != kRcSuccess) return rc;
    uint8_t *inner = innerWork.data;
    uint8_t *innerScratch = innerWork.data + kMaxRefKeyDerBytes;
    DerDictField rkFields[7];
    size_t nRk = 0;
    rkFields[nRk++] = {"bc", 0x02, m.bagClass, nullptr, 0};
    rkFields[nRk++] = {"kid", 0x04, 0, m.kid, kRefKeyUuidBytes};
    rkFields[nRk++] = {"kt", 0x02, m.keyType, nullptr, 0};
    rkFields[nRk++] = {"kv", 0x02, kRefKeyVersion, nullptr, 0};
    rkFields[nRk++] = {"pd", 0x04, 0, pd, pdLen};
    rkFields[nRk++] = {"pub", 0x04, 0, m.pub, m.pubLen};
    if (m.hasRko) rkFields[nRk++] = {"rko", 0x02, m.rko, nullptr, 0};
    const size_t innerLen = encodeSortedDerDict(rkFields, nRk, inner, kMaxRefKeyDerBytes,
                                                innerScratch, kMaxRefKeyDerBytes);
    if (!innerLen) return kRcError;
    const size_t need = innerLen + m.edTlv.len + 64;
    ScopedBuf scratch;
    rc = outBuf.alloc(need);
    if (rc == kRcSuccess) rc = scratch.alloc(need);
    if (rc != kRcSuccess) return rc;
    DerDictField top[2];
    size_t nTop = 0;
    top[nTop++] = {"rk", 0, 0, inner, innerLen};
    if (m.edTlv.len) top[nTop++] = {"ed", 0, 0, m.edTlv.data, m.edTlv.len};
    outLen = encodeSortedDerDict(top, nTop, outBuf.data, outBuf.len, scratch.data, scratch.len);
    return outLen ? kRcSuccess : kRcError;
}

int32_t refKeyParseAndUnwrap(uint32_t scopeUid, const DerSlice &rkOuterTlv, RefKeyMeta &m,
                             uint8_t rawFull[kMaxRefKeyFullBytes], size_t &fullLenOut)
{
    DerSlice rkDict{};
    DerDictItem e{};
    size_t at = 0;
    while (derDictNext(rkOuterTlv, at, e)) {
        if (derKeyIs(e.key.data, e.key.len, "rk") && !rkDict.data && e.tag == 0x31) rkDict = e.tlv;
        else if (derKeyIs(e.key.data, e.key.len, "ed") && !m.edTlv.data && e.tlv.len <= kMaxRefKeyEdBytes) m.edTlv = e.tlv;
        else return kRcBadArgument;
    }
    if (at != rkOuterTlv.len || !rkDict.data) return kRcBadArgument;

    int64_t kv = 0;
    DerSlice kid{}, pub{}, pd{};
    const struct { const char *key; DerSlice *octets; int64_t *integer; } fields[7] = {
        {"bc", nullptr, &m.bagClass}, {"kid", &kid, nullptr}, {"kt", nullptr, &m.keyType},
        {"kv", nullptr, &kv}, {"pd", &pd, nullptr}, {"pub", &pub, nullptr}, {"rko", nullptr, &m.rko},
    };
    uint32_t seen = 0;
    at = 0;
    while (derDictNext(rkDict, at, e)) {
        uint32_t i = 0;
        while (i < 7 && !derKeyIs(e.key.data, e.key.len, fields[i].key)) ++i;
        if (i == 7 || (seen & (1u << i))) return kRcError;
        seen |= 1u << i;
        if (fields[i].octets) {
            if (e.tag != 0x04) return kRcError;
            *fields[i].octets = e.body;
        } else if (e.tag != 0x02 || !decodeDerInt64(e.body.data, e.body.len, *fields[i].integer)) {
            return kRcError;
        }
    }
    if (at != rkDict.len || (seen & 0x3fu) != 0x3fu || kv != kRefKeyVersion) return kRcError;
    m.hasRko = (seen & 0x40u) != 0;

    ccec_const_cp_t cp = nullptr;
    size_t primeSize = 0, kemPubLen = 0, kemPrivLen = 0, kemEncLen = 0, kemSharedLen = 0;
    const struct cckem_info *kem = nullptr;
    const bool isEc = refKeyCurve(m.keyType, cp, primeSize);
    const bool isKem = refKeyKem(m.keyType, kem, kemPubLen, kemPrivLen, kemEncLen, kemSharedLen);
    if ((!isEc && !isKem) || (m.hasRko && (m.rko & kRefKeyOptAnonAttest))) return kRcUnsupportedMode;
    if (validateRefKeyClass(m.bagClass) != kRcSuccess) return kRcError;

    const size_t pubLen = isEc ? 1 + 2 * primeSize : kemPubLen;
    const size_t fullLen = isEc ? pubLen + primeSize : kemPrivLen + kemPubLen;
    if (kid.len != kRefKeyUuidBytes || pub.len != pubLen ||
        pd.len != kRefKeyNonceBytes + fullLen + kRefKeyMacBytes) {
        return kRcError;
    }
    memcpy(m.kid, kid.data, kRefKeyUuidBytes);
    memcpy(m.pub, pub.data, pubLen);
    m.pubLen = pubLen;

    uint8_t baseKey[32], encKey[32], macKey[32], expectedTag[kRefKeyMacBytes];
    if (!refKeyBaseKey(scopeUid, m.bagClass, baseKey)) return kRcError;
    refKeyDeriveKeys(baseKey, scopeUid, m.bagClass, pd.data, encKey, macKey);
    refKeyMac(macKey, scopeUid, m, pd.data + kRefKeyNonceBytes, fullLen, expectedTag);
    const bool macOk = ctEqual(expectedTag, pd.data + kRefKeyNonceBytes + fullLen, kRefKeyMacBytes);
    if (macOk) refKeyStreamXor(encKey, pd.data, pd.data + kRefKeyNonceBytes, rawFull, fullLen);
    wipe(baseKey, sizeof(baseKey));
    wipe(encKey, sizeof(encKey));
    wipe(macKey, sizeof(macKey));
    wipe(expectedTag, sizeof(expectedTag));
    if (!macOk || memcmp(rawFull, m.pub, pubLen) != 0) {
        wipe(rawFull, kMaxRefKeyFullBytes);
        return kRcError;
    }
    fullLenOut = fullLen;
    return kRcSuccess;
}

bool reqInt(const ScopedBuf &inDer, const char *k, bool &present, int64_t &out)
{
    uint8_t t = 0;
    DerSlice body{}, tlv{};
    if (!derDictLookup(inDer.data, inDer.len, k, present, t, body, tlv)) return false;
    return !present || (t == 0x02 && decodeDerInt64(body.data, body.len, out));
}

bool reqOct(const ScopedBuf &inDer, const char *k, DerSlice &out)
{
    bool present = false;
    uint8_t t = 0;
    DerSlice tlv{};
    return derDictLookup(inDer.data, inDer.len, k, present, t, out, tlv) && present && t == 0x04;
}

__attribute__((noinline)) int32_t refKeyCreateKem(IOExternalMethodArguments *args, uint32_t scopeUid,
                                                  RefKeyMeta &meta, const struct cckem_info *info,
                                                  size_t pubLen, size_t privLen)
{
    int rngErr = 0;
    struct ccrng_state *rng = gCc.ccrng(&rngErr);
    if (!rng || rngErr != 0) return kRcError;
    ScopedBuf ctxBuf, pubBuf, privBuf, rawBuf, pdBuf;
    if (ctxBuf.alloc(gCc.cckem_sizeof_full_ctx(info)) != kRcSuccess ||
        pubBuf.alloc(pubLen) != kRcSuccess || privBuf.alloc(privLen) != kRcSuccess ||
        rawBuf.alloc(privLen + pubLen) != kRcSuccess ||
        pdBuf.alloc(kRefKeyNonceBytes + privLen + pubLen + kRefKeyMacBytes) != kRcSuccess) {
        return kRcNoMemory;
    }
    memset(ctxBuf.data, 0, ctxBuf.len);
    cckem_full_ctx_t ctx = reinterpret_cast<cckem_full_ctx_t>(ctxBuf.data);
    gCc.cckem_full_ctx_init(ctx, info);
    size_t gotPub = pubLen, gotPriv = privLen, pdLen = 0, outLen = 0;
    randomBytes(meta.kid, kRefKeyUuidBytes);
    int32_t rc = kRcError;
    if (gCc.cckem_generate_key(ctx, rng) == 0 &&
        gCc.cckem_export_pubkey(gCc.cckem_public_ctx(ctx), &gotPub, pubBuf.data) == 0 &&
        gCc.cckem_export_privkey(ctx, &gotPriv, privBuf.data) == 0 &&
        gotPub == pubLen && gotPriv == privLen) {
        memcpy(meta.pub, pubBuf.data, pubLen);
        meta.pubLen = pubLen;
        memcpy(rawBuf.data, pubBuf.data, pubLen);
        memcpy(rawBuf.data + pubLen, privBuf.data, privLen);
        if (refKeyWrap(scopeUid, meta, rawBuf.data, rawBuf.len, pdBuf.data, pdLen)) {
            ScopedBuf outBuf;
            rc = refKeyEncodeBlob(meta, pdBuf.data, pdLen, outBuf, outLen);
            if (rc == kRcSuccess) rc = writeOutput(args, outBuf.data, outLen);
        }
    }
    return rc;
}

__attribute__((noinline)) int32_t refKeyCreateEc(IOExternalMethodArguments *args, uint32_t scopeUid,
                                                 RefKeyMeta &meta, ccec_const_cp_t cp, size_t primeSize)
{
    int rngErr = 0;
    struct ccrng_state *rng = gCc.ccrng(&rngErr);
    if (!rng || rngErr != 0) return kRcError;
    ScopedBuf ctxBuf;
    if (ctxBuf.alloc(kCcecCtxBytes) != kRcSuccess) return kRcNoMemory;
    memset(ctxBuf.data, 0, ctxBuf.len);
    uint8_t rawFull[kMaxEcFullBytes]{};
    uint8_t pd[kRefKeyNonceBytes + kMaxEcFullBytes + kRefKeyMacBytes]{};
    size_t pdLen = 0, outLen = 0;
    ScopedBuf outBuf;
    const size_t pubLen = 1 + 2 * primeSize;
    const size_t fullLen = pubLen + primeSize;
    meta.pubLen = pubLen;
    randomBytes(meta.kid, kRefKeyUuidBytes);
    int32_t rc = kRcError;
    if (gCc.ccec_compact_generate_key(cp, rng, ctxBuf.data) == 0) {
        gCc.ccec_x963_export(1, rawFull, ctxBuf.data);
        if (rawFull[0] == 0x04) {
            memcpy(meta.pub, rawFull, pubLen);
            if (refKeyWrap(scopeUid, meta, rawFull, fullLen, pd, pdLen)) {
                rc = refKeyEncodeBlob(meta, pd, pdLen, outBuf, outLen);
                if (rc == kRcSuccess) rc = writeOutput(args, outBuf.data, outLen);
            }
        }
    }
    wipe(rawFull, sizeof(rawFull));
    wipe(pd, sizeof(pd));
    return rc;
}

__attribute__((noinline)) int32_t refKeyCreate(IOExternalMethodArguments *args, uint32_t scopeUid,
                                               const ScopedBuf &inDer, bool &deferToSymmetric)
{
    ScopedBuf metaBuf;
    if (metaBuf.alloc(sizeof(RefKeyMeta)) != kRcSuccess) return kRcNoMemory;
    memset(metaBuf.data, 0, sizeof(RefKeyMeta));
    RefKeyMeta &meta = *reinterpret_cast<RefKeyMeta *>(metaBuf.data);
    bool hasKt = false, hasBc = false, hasEd = false, hasAd = false;
    uint8_t edTag = 0;
    DerSlice edBody{};
    if (!reqInt(inDer, "kt", hasKt, meta.keyType) || !hasKt ||
        !reqInt(inDer, "bc", hasBc, meta.bagClass) || !hasBc ||
        !reqInt(inDer, "rko", meta.hasRko, meta.rko) ||
        !derDictLookup(inDer.data, inDer.len, "ed", hasEd, edTag, edBody, meta.edTlv)) {
        return kRcBadArgument;
    }
    if (!hasEd) {
        if (!derDictLookup(inDer.data, inDer.len, "ad", hasAd, edTag, edBody, meta.edTlv)) {
            return kRcBadArgument;
        }
        hasEd = hasAd;
    }
    if (meta.keyType == 0) {
        deferToSymmetric = true;
        return kRcSuccess;
    }
    if (hasEd) {
        if ((edTag != 0x04 && edTag != 0x31) || meta.edTlv.len > kMaxRefKeyEdBytes) {
            return kRcBadArgument;
        }
        const DerSlice &aclCheck = (edTag == 0x31) ? meta.edTlv : edBody;
        if (!refKeyUseIsUnconstrained(aclCheck)) return kRcUnsupportedMode;
    }
    if (!ensureCoreCrypto()) return kRcUnsupported;

    ccec_const_cp_t cp = nullptr;
    size_t primeSize = 0, kemPubLen = 0, kemPrivLen = 0, kemEncLen = 0, kemSharedLen = 0;
    const struct cckem_info *kem = nullptr;
    const bool isEc = refKeyCurve(meta.keyType, cp, primeSize);
    const bool isKem = refKeyKem(meta.keyType, kem, kemPubLen, kemPrivLen, kemEncLen, kemSharedLen);
    if ((!isEc && !isKem) || (meta.hasRko && (meta.rko & kRefKeyOptAnonAttest))) return kRcUnsupportedMode;
    const int32_t bcRc = validateRefKeyClass(meta.bagClass);
    if (bcRc != kRcSuccess) return bcRc;
    if (isKem) return refKeyCreateKem(args, scopeUid, meta, kem, kemPubLen, kemPrivLen);
    return refKeyCreateEc(args, scopeUid, meta, cp, primeSize);
}

__attribute__((noinline)) int32_t refKeySetClass(IOExternalMethodArguments *args, uint32_t scopeUid,
                                                 const ScopedBuf &inDer, RefKeyMeta &meta,
                                                 const uint8_t *rawFull, size_t fullLen)
{
    bool hasNewBc = false;
    int64_t newBc = 0;
    if (!reqInt(inDer, "bc", hasNewBc, newBc) || !hasNewBc) return kRcBadArgument;
    const int32_t bcRc = validateRefKeyClass(newBc);
    if (bcRc != kRcSuccess) return bcRc;
    meta.bagClass = newBc;
    ScopedBuf pdBuf, outBuf;
    if (pdBuf.alloc(kRefKeyNonceBytes + fullLen + kRefKeyMacBytes) != kRcSuccess) return kRcNoMemory;
    size_t pdLen = 0, outLen = 0;
    int32_t rc = refKeyWrap(scopeUid, meta, rawFull, fullLen, pdBuf.data, pdLen)
                     ? refKeyEncodeBlob(meta, pdBuf.data, pdLen, outBuf, outLen)
                     : kRcError;
    if (rc == kRcSuccess) rc = writeOutput(args, outBuf.data, outLen);
    return rc;
}

__attribute__((noinline)) int32_t refKeySign(IOExternalMethodArguments *args, const ScopedBuf &inDer,
                                             int64_t keyType, const uint8_t *rawFull, size_t fullLen)
{
    DerSlice digest{};
    if (!reqOct(inDer, "d", digest) || !digest.len || digest.len > kMaxRefKeyDigestBytes) return kRcBadArgument;
    ccec_const_cp_t cp = nullptr;
    size_t primeSize = 0;
    int rngErr = 0;
    struct ccrng_state *rng = gCc.ccrng(&rngErr);
    ScopedBuf ctxBuf;
    if (ctxBuf.alloc(kCcecCtxBytes) != kRcSuccess) return kRcNoMemory;
    memset(ctxBuf.data, 0, ctxBuf.len);
    uint8_t sig[kMaxEcSigBytes]{}, outDer[kMaxEcSigBytes + 8]{};
    size_t sigLen = sizeof(sig);
    int32_t rc = kRcError;
    if (refKeyCurve(keyType, cp, primeSize) && rng && rngErr == 0 &&
        gCc.ccec_x963_import_priv(cp, fullLen, rawFull, ctxBuf.data) == 0 &&
        gCc.ccec_sign(ctxBuf.data, digest.len, digest.data, &sigLen, sig, rng) == 0 &&
        sigLen && sigLen <= sizeof(sig)) {
        const size_t n = encodeDerOctetString(sig, sigLen, outDer, sizeof(outDer));
        rc = n ? writeOutput(args, outDer, n) : kRcError;
    }
    wipe(sig, sizeof(sig));
    wipe(outDer, sizeof(outDer));
    return rc;
}

__attribute__((noinline)) int32_t refKeyDecapsulate(IOExternalMethodArguments *args, const ScopedBuf &inDer,
                                                    int64_t keyType, const uint8_t *rawFull, size_t fullLen)
{
    const struct cckem_info *kem = nullptr;
    size_t kemPubLen = 0, kemPrivLen = 0, kemEncLen = 0, kemSharedLen = 0;
    if (!refKeyKem(keyType, kem, kemPubLen, kemPrivLen, kemEncLen, kemSharedLen)) return kRcError;
    DerSlice encapsulated{};
    if (!reqOct(inDer, "d", encapsulated)) return kRcBadArgument;
    if (encapsulated.len != kemEncLen || fullLen != kemPubLen + kemPrivLen) return kRcBadArgument;
    ScopedBuf ctxBuf;
    if (ctxBuf.alloc(gCc.cckem_sizeof_full_ctx(kem)) != kRcSuccess) return kRcNoMemory;
    memset(ctxBuf.data, 0, ctxBuf.len);
    cckem_full_ctx_t ctx = reinterpret_cast<cckem_full_ctx_t>(ctxBuf.data);
    gCc.cckem_full_ctx_init(ctx, kem);
    uint8_t secret[64]{};
    int32_t rc = kRcError;
    if (gCc.cckem_import_privkey(kem, kemPrivLen, rawFull + kemPubLen, ctx) == 0 &&
        gCc.cckem_decapsulate(ctx, encapsulated.len, encapsulated.data, kemSharedLen, secret) == 0) {
        rc = writeOutput(args, secret, kemSharedLen);
    }
    wipe(secret, sizeof(secret));
    return rc;
}

__attribute__((noinline)) int32_t refKeyEncapsulate(IOExternalMethodArguments *args, const ScopedBuf &inDer,
                                                    int64_t keyType)
{
    const struct cckem_info *kem = nullptr;
    size_t kemPubLen = 0, kemPrivLen = 0, kemEncLen = 0, kemSharedLen = 0;
    if (!refKeyKem(keyType, kem, kemPubLen, kemPrivLen, kemEncLen, kemSharedLen)) return kRcError;
    DerSlice peerPub{};
    if (!reqOct(inDer, "pub", peerPub) || peerPub.len != kemPubLen) return kRcBadArgument;
    int rngErr = 0;
    struct ccrng_state *rng = gCc.ccrng(&rngErr);
    if (!rng || rngErr != 0) return kRcError;
    const size_t outCap = kemEncLen + kemSharedLen + 128;
    ScopedBuf ctxBuf, ekBuf, outBuf, scratchBuf;
    if (ctxBuf.alloc(gCc.cckem_sizeof_pub_ctx(kem)) != kRcSuccess ||
        ekBuf.alloc(kemEncLen) != kRcSuccess || outBuf.alloc(outCap) != kRcSuccess ||
        scratchBuf.alloc(outCap) != kRcSuccess) {
        return kRcNoMemory;
    }
    memset(ctxBuf.data, 0, ctxBuf.len);
    cckem_pub_ctx_t pctx = reinterpret_cast<cckem_pub_ctx_t>(ctxBuf.data);
    gCc.cckem_pub_ctx_init(pctx, kem);
    uint8_t secret[64]{};
    int32_t rc = kRcError;
    if (gCc.cckem_import_pubkey(kem, peerPub.len, peerPub.data, pctx) == 0 &&
        gCc.cckem_encapsulate(pctx, kemEncLen, ekBuf.data, kemSharedLen, secret, rng) == 0) {
        const DerDictField fields[2] = {
            {"d", 0x04, 0, ekBuf.data, kemEncLen},
            {"ock", 0x04, 0, secret, kemSharedLen},
        };
        const size_t outLen = encodeSortedDerDict(fields, 2, outBuf.data, outBuf.len, scratchBuf.data, scratchBuf.len);
        rc = outLen ? writeOutput(args, outBuf.data, outLen) : kRcError;
    }
    wipe(secret, sizeof(secret));
    return rc;
}

__attribute__((noinline)) int32_t refKeyComputeKey(IOExternalMethodArguments *args, const ScopedBuf &inDer,
                                                   int64_t keyType, const uint8_t *rawFull, size_t fullLen)
{
    DerSlice peerPub{};
    if (!reqOct(inDer, "pub", peerPub)) return kRcBadArgument;
    ccec_const_cp_t cp = nullptr;
    size_t primeSize = 0;
    if (!refKeyCurve(keyType, cp, primeSize)) return kRcError;
    if (peerPub.len != primeSize && peerPub.len != 1 + 2 * primeSize && peerPub.len != 1 + primeSize) {
        return kRcBadArgument;
    }
    int rngErr = 0;
    struct ccrng_state *rng = gCc.ccrng(&rngErr);
    if (!rng || rngErr != 0) return kRcError;
    ScopedBuf ctxBuf;
    int32_t rc = ctxBuf.alloc(2 * kCcecCtxBytes);
    if (rc != kRcSuccess) return rc;
    memset(ctxBuf.data, 0, ctxBuf.len);
    uint8_t *fullCtx = ctxBuf.data;
    uint8_t *peerCtx = ctxBuf.data + kCcecCtxBytes;
    uint8_t secret[64]{}, outDer[72]{};
    size_t secLen = primeSize;
    const int imp = (peerPub.len == primeSize)
                        ? gCc.ccec_compact_import_pub(cp, peerPub.len, peerPub.data, peerCtx)
                        : gCc.ccec_x963_import_pub(cp, peerPub.len, peerPub.data, peerCtx);
    if (gCc.ccec_x963_import_priv(cp, fullLen, rawFull, fullCtx) != 0 || imp != 0 ||
        gCc.ccecdh_compute_shared_secret(fullCtx, peerCtx, &secLen, secret, rng) != 0 || secLen != primeSize) {
        rc = kRcError;
    } else {
        const size_t n = encodeDerOctetString(secret, secLen, outDer, sizeof(outDer));
        rc = n ? writeOutput(args, outDer, n) : kRcError;
    }
    wipe(secret, sizeof(secret));
    wipe(outDer, sizeof(outDer));
    return rc;
}

int32_t resolveRefKeyScope(uint64_t rawHandle, uint32_t caps, uint32_t callerUid, uint32_t &scopeUidOut)
{
    int32_t h = 0;
    if (!normHandle(rawHandle, h)) return kRcError;
    if (h == 0 || h == kDeviceHandle) {
        scopeUidOut = 0;
        return kRcSuccess;
    }
    if (h == kSystemKeychainHandle) {
        if ((caps & kCapKeys) == 0) return kRcNotPermitted;
        scopeUidOut = 0;
        return kRcSuccess;
    }
    if (h == kSessionHandle) {
        if (callerUid < kMinUserUid) {
            scopeUidOut = 0;
            return kRcSuccess;
        }
        bool unlocked = false;
        if (!gStore.queryUser(callerUid, false, unlocked) || !unlocked) return kRcError;
        scopeUidOut = callerUid;
        return kRcSuccess;
    }
    if (h < -3) {
        const int64_t neg = -static_cast<int64_t>(h);
        if (neg < kMinUserUid || neg > 0x7fffffffLL) return kRcNotFound;
        const uint32_t uid = static_cast<uint32_t>(neg);
        if (callerUid >= kMinUserUid && uid != callerUid) return kRcNotPermitted;
        bool unlocked = false;
        if (!gStore.queryUser(uid, false, unlocked) || !unlocked) return kRcError;
        scopeUidOut = uid;
        return kRcSuccess;
    }
    return kRcError;
}

bool handleRefKey(IOExternalMethodArguments *args, uint32_t caps, uint32_t callerUid, int32_t &rcOut)
{
    if ((caps & kCapRefKey) == 0) {
        __atomic_fetch_add(&tb520fu_aks_refkey_err, 1u, __ATOMIC_RELAXED);
        rcOut = kRcNotPermitted;
        return true;
    }
    if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0) {
        rcOut = kRcBadArgument;
        return true;
    }
    uint32_t scopeUid = 0;
    int32_t rc = resolveRefKeyScope(args->scalarInput[0], caps, callerUid, scopeUid);
    if (rc != kRcSuccess) {
        rcOut = rc;
        return true;
    }
    ScopedBuf inDer;
    rc = readInputAlloc(args, kMaxRefKeyDerBytes, inDer);
    if (rc != kRcSuccess) {
        rcOut = rc;
        return true;
    }

    bool found = false;
    uint8_t opTag = 0;
    DerSlice opBody{}, opTlv{};
    if (!derDictLookup(inDer.data, inDer.len, "o", found, opTag, opBody, opTlv) || !found || opTag != 0x0c) {
        rcOut = kRcBadArgument;
        return true;
    }
    if (derKeyIs(opBody.data, opBody.len, "oc")) {
        bool deferSym = false;
        rc = refKeyCreate(args, scopeUid, inDer, deferSym);
        if (deferSym) return false; // Let upstream NativeKeyStoreRefKey handle kt == 0 symmetric keys.
        if (rc == kRcSuccess) __atomic_fetch_add(&tb520fu_aks_refkey_ok, 1u, __ATOMIC_RELAXED);
        else __atomic_fetch_add(&tb520fu_aks_refkey_err, 1u, __ATOMIC_RELAXED);
        rcOut = rc;
        return true;
    }

    const bool isSign = derKeyIs(opBody.data, opBody.len, "osgn");
    const bool isEcdh = derKeyIs(opBody.data, opBody.len, "ock");
    const bool isDecap = derKeyIs(opBody.data, opBody.len, "okd");
    const bool isEncap = derKeyIs(opBody.data, opBody.len, "oke");
    const bool isDel = derKeyIs(opBody.data, opBody.len, "odel");
    const bool isVal = derKeyIs(opBody.data, opBody.len, "ovk");
    const bool isSetClass = derKeyIs(opBody.data, opBody.len, "oskc");
    if (!isSign && !isEcdh && !isDecap && !isEncap && !isDel && !isVal && !isSetClass) {
        // Symmetric encrypt/decrypt ops (oe/od) fall through to upstream NativeKeyStoreRefKey;
        // hardware attestation ops (oa/osa/osc/oga/oska/oskc2/oskgp/osko/osks) are rejected.
        if (derKeyIs(opBody.data, opBody.len, "oe") || derKeyIs(opBody.data, opBody.len, "od") ||
            derKeyIs(opBody.data, opBody.len, "ow")) {
            return false;
        }
        __atomic_fetch_add(&tb520fu_aks_refkey_err, 1u, __ATOMIC_RELAXED);
        rcOut = kRcUnsupportedMode;
        return true;
    }

    bool hasRk = false;
    uint8_t rkTag = 0;
    DerSlice rkBody{}, rkTlv{};
    if (!derDictLookup(inDer.data, inDer.len, "rk", hasRk, rkTag, rkBody, rkTlv) || !hasRk || rkTag != 0x31) {
        rcOut = kRcBadArgument;
        return true;
    }
    if (!ensureCoreCrypto()) {
        rcOut = kRcUnsupported;
        return true;
    }

    ScopedBuf metaBuf, rawBuf;
    if (metaBuf.alloc(sizeof(RefKeyMeta)) != kRcSuccess ||
        rawBuf.alloc(kMaxRefKeyFullBytes) != kRcSuccess) {
        rcOut = kRcNoMemory;
        return true;
    }
    memset(metaBuf.data, 0, sizeof(RefKeyMeta));
    memset(rawBuf.data, 0, kMaxRefKeyFullBytes);
    RefKeyMeta &meta = *reinterpret_cast<RefKeyMeta *>(metaBuf.data);
    size_t fullLen = 0;
    rc = refKeyParseAndUnwrap(scopeUid, rkTlv, meta, rawBuf.data, fullLen);
    if (rc == kRcSuccess) {
        if (isDel || isVal) rc = writeOutput(args, nullptr, 0);
        else if (isSetClass) rc = refKeySetClass(args, scopeUid, inDer, meta, rawBuf.data, fullLen);
        else if (isSign) rc = refKeySign(args, inDer, meta.keyType, rawBuf.data, fullLen);
        else if (isDecap) rc = refKeyDecapsulate(args, inDer, meta.keyType, rawBuf.data, fullLen);
        else if (isEncap) rc = refKeyEncapsulate(args, inDer, meta.keyType);
        else rc = refKeyComputeKey(args, inDer, meta.keyType, rawBuf.data, fullLen);
    }
    if (rc == kRcSuccess) __atomic_fetch_add(&tb520fu_aks_refkey_ok, 1u, __ATOMIC_RELAXED);
    else __atomic_fetch_add(&tb520fu_aks_refkey_err, 1u, __ATOMIC_RELAXED);
    rcOut = rc;
    return true;
}

#endif // !TB520FU_AKS_HOST_TEST

} // namespace tb520fu_aks

#ifndef TB520FU_AKS_HOST_TEST
extern "C" void tb520fu_aks_ext_init(void)
{
    tb520fu_aks::gStore.init();
    (void)tb520fu_aks::ensureCoreCrypto();
}

extern "C" void tb520fu_aks_client_init(void *taskPtr, void *security, uint32_t *capsOut, uint32_t *uidOut)
{
    using namespace tb520fu_aks;
    task_t task = static_cast<task_t>(taskPtr);
    const bool isAdmin =
        IOUserClient::clientHasPrivilege(security, kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
    uint32_t caps = 0;
    if (task) {
        if (IOTaskHasEntitlement(task, "com.apple.keystore.access-keychain-keys")) {
            caps |= kCapState | kCapKeys | kCapRefKey;
        }
        if (IOTaskHasEntitlement(task, "com.apple.keystore.sik.access")) {
            caps |= kCapRefKey;
        }
        if (isAdmin &&
            IOTaskHasEntitlement(task, "com.apple.keystore.domain.select") &&
            IOTaskHasEntitlement(task, "com.apple.keystore.config.set.user_uuid")) {
            caps |= kCapState | kCapBags;
        }
        if (isAdmin && IOTaskHasEntitlement(task, "com.apple.BluetoothServices")) {
            caps |= kCapState;
        }
        if (IOTaskHasEntitlement(task, "com.apple.keystore.info")) {
            caps |= kCapInfo;
        }
        if (IOTaskHasEntitlement(task, "com.apple.keystore.device.uuid")) {
            caps |= kCapBagUuid;
        }
    }
    if (capsOut) *capsOut = caps;
    if (uidOut) *uidOut = static_cast<uint32_t>(kauth_getuid());
}

extern "C" bool tb520fu_aks_external_method(uint32_t selector, struct IOExternalMethodArguments *args,
                                            uint32_t caps, uint32_t uid, int32_t *rcOut)
{
    using namespace tb520fu_aks;
    if (!args || !rcOut) return false;

    switch (selector) {
    case kSelNotify0:
        args->scalarOutputCount = 0;
        *rcOut = kRcSuccess;
        return true;
    case kSelNotifyArm:
        __atomic_store_n(&gNotifyArmed, 1u, __ATOMIC_RELEASE);
        args->scalarOutputCount = 0;
        *rcOut = kRcSuccess;
        return true;
    case kSelNotifyQuery:
        if (!args->scalarOutput || args->scalarOutputCount < 1) {
            *rcOut = kRcBadArgument;
        } else {
            args->scalarOutput[0] = __atomic_load_n(&gNotifyArmed, __ATOMIC_ACQUIRE);
            args->scalarOutputCount = 1;
            *rcOut = kRcSuccess;
        }
        return true;
    case kSelSeSupportInRmIsSet:
        if (args->scalarInputCount != 0 || !args->scalarOutput || args->scalarOutputCount < 1) {
            *rcOut = kRcBadArgument;
        } else {
            args->scalarOutput[0] = 0;
            args->scalarOutputCount = 1;
            *rcOut = kRcSuccess;
        }
        return true;
    case kSelSystemCapability:
        if (args->scalarInputCount != 0 || args->structureInputSize != 0 || args->structureInputDescriptor) {
            *rcOut = kRcBadArgument;
        } else {
            args->scalarOutputCount = 0;
            args->structureOutputSize = 0;
            args->structureOutputDescriptorSize = 0;
            *rcOut = kRcSuccess;
        }
        return true;

    case kSelCreateBag: {
        if ((caps & kCapBags) == 0) { *rcOut = kRcNotPermitted; return true; }
        if (args->scalarInputCount > 7 || !args->scalarOutput || args->scalarOutputCount != 1) {
            *rcOut = kRcBadArgument;
            return true;
        }
        int32_t handle = 0;
        const int32_t rc = gStore.createBag(handle);
        if (rc == kRcSuccess) {
            args->scalarOutput[0] = static_cast<uint64_t>(static_cast<int64_t>(handle));
            __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
        }
        *rcOut = rc;
        return true;
    }
    case kSelSaveBag: {
        if ((caps & kCapBags) == 0) { *rcOut = kRcNotPermitted; return true; }
        if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0) {
            *rcOut = kRcBadArgument;
            return true;
        }
        uint8_t blob[kUserBlobBytes];
        int32_t rc = gStore.saveBag(args->scalarInput[0], blob);
        if (rc == kRcSuccess) {
            rc = writeOutput(args, blob, sizeof(blob));
            __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
        }
        wipe(blob, sizeof(blob));
        *rcOut = rc;
        return true;
    }
    case kSelUnloadBag: {
        if ((caps & kCapBags) == 0) {
            if (args->scalarInputCount == 1 && args->scalarInput && isSystemBag(args->scalarInput[0])) {
                return false; // Let upstream no-op handle system bag.
            }
            *rcOut = kRcNotPermitted;
            return true;
        }
        if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0) {
            *rcOut = kRcBadArgument;
            return true;
        }
        *rcOut = gStore.unloadBag(args->scalarInput[0]);
        if (*rcOut == kRcSuccess) __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
        return true;
    }
    case kSelSetSystem: {
        if ((caps & kCapBags) == 0) return false;
        if (args->scalarInputCount < 2 || args->scalarInputCount > 5 || !args->scalarInput || args->scalarOutputCount != 0) {
            *rcOut = kRcBadArgument;
            return true;
        }
        *rcOut = gStore.setSystem(args->scalarInput[0], args->scalarInput[1], uid);
        if (*rcOut == kRcSuccess) __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
        return true;
    }
    case kSelLoadBag: {
        if ((caps & kCapBags) == 0) { *rcOut = kRcNotPermitted; return true; }
        if (args->scalarInputCount != 0 || !args->scalarOutput || args->scalarOutputCount != 1) {
            *rcOut = kRcBadArgument;
            return true;
        }
        uint8_t blob[kUserBlobBytes];
        size_t n = 0;
        int32_t rc = readInput(args, blob, sizeof(blob), n);
        if (rc == kRcSuccess) {
            int32_t handle = 0;
            rc = gStore.loadBag(blob, n, handle);
            if (rc == kRcSuccess) {
                args->scalarOutput[0] = static_cast<uint64_t>(static_cast<int64_t>(handle));
                __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
            }
        }
        wipe(blob, sizeof(blob));
        *rcOut = rc;
        return true;
    }
    case kSelUnlockBag: {
        if ((caps & kCapBags) == 0) return false;
        if (args->scalarInputCount < 1 || args->scalarInputCount > 5 || !args->scalarInput || args->scalarOutputCount != 0) {
            *rcOut = kRcBadArgument;
            return true;
        }
        *rcOut = gStore.setUnlocked(args->scalarInput[0], true);
        if (*rcOut == kRcSuccess) __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
        return true;
    }
    case kSelLockBag: {
        if ((caps & kCapBags) == 0) return false;
        if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0) {
            *rcOut = kRcBadArgument;
            return true;
        }
        *rcOut = gStore.setUnlocked(args->scalarInput[0], false);
        if (*rcOut == kRcSuccess) __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
        return true;
    }
    case kSelGetSystem: {
        if (args->scalarInputCount == 0) return false; // Upstream handles 0-arg system handle 0.
        if (args->scalarInputCount != 1 || !args->scalarInput || !args->scalarOutput || args->scalarOutputCount < 1) {
            *rcOut = kRcBadArgument;
            return true;
        }
        int32_t req = 0;
        if (!normHandle(args->scalarInput[0], req)) { *rcOut = kRcError; return true; }
        if (req == 0 || (req == kDeviceHandle && uid == 0)) {
            args->scalarOutput[0] = kSystemHandle;
            args->scalarOutputCount = 1;
            *rcOut = kRcSuccess;
            return true;
        }
        uint32_t targetUid = 0;
        if (req == kDeviceHandle && uid >= kMinUserUid) targetUid = uid;
        else if (req >= static_cast<int32_t>(kMinUserUid)) targetUid = static_cast<uint32_t>(req);
        else { *rcOut = kRcError; return true; }

        bool unlocked = false;
        bool ok = false;
        if ((caps & kCapBags) != 0) ok = gStore.queryUser(targetUid, true, unlocked);
        else if ((caps & kCapKeys) != 0 && uid >= kMinUserUid && targetUid == uid) ok = gStore.queryUser(targetUid, false, unlocked);
        if (!ok) { *rcOut = kRcNotFound; return true; }
        args->scalarOutput[0] = static_cast<uint64_t>(static_cast<int64_t>(-static_cast<int32_t>(targetUid)));
        args->scalarOutputCount = 1;
        *rcOut = kRcSuccess;
        return true;
    }
    case kSelLockState: {
        if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 1 || !args->scalarOutput) {
            return false;
        }
        if (isSystemBag(args->scalarInput[0])) return false;
        int32_t h = 0;
        if (normHandle(args->scalarInput[0], h) && h == kSystemKeychainHandle) return false;
        uint32_t targetUid = 0;
        int32_t canon = 0;
        bool unlocked = false;
        if (resolveUser(args->scalarInput[0], false, caps, uid, targetUid, canon, unlocked) != kRcSuccess) {
            return false;
        }
        args->scalarOutput[0] = unlocked ? kUnlockedSinceBoot : kLockedState;
        *rcOut = kRcSuccess;
        return true;
    }
    case kSelDeviceState:
    case kSelExtendedDeviceState:
    case kSelInternalState: {
        if (selector == kSelInternalState) {
            if ((caps & kCapInfo) == 0 && (caps & kCapState) == 0) { *rcOut = kRcNotPermitted; return true; }
            if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0) {
                *rcOut = kRcBadArgument;
                return true;
            }
            int64_t ss = kStateFlags, sls = native_aks_lock_state(), bh = 0;
            int32_t h = 0;
            if (!isSystemBag(args->scalarInput[0]) &&
                !(normHandle(args->scalarInput[0], h) && h == kSystemKeychainHandle)) {
                uint32_t targetUid = 0;
                int32_t canon = 0;
                bool unlocked = false;
                const int32_t rc = resolveUser(args->scalarInput[0], false, caps, uid, targetUid, canon, unlocked);
                if (rc != kRcSuccess) { *rcOut = rc; return true; }
                sls = unlocked ? kUnlockedState : kLockedState;
                bh = canon;
            }
            uint8_t der[192];
            const size_t n = encodeDeviceState(der, sizeof(der), ss, sls, bh);
            *rcOut = n ? writeOutput(args, der, n) : kRcNoSpace;
            return true;
        }
        // For selectors 17/35, only intercept per-user handles when caller has kCapBags/kCapKeys;
        // unauthorized -uid handles (LocalAuthentication/loginwindow) fall through to kIOReturnNotFound.
        if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0) return false;
        if (isSystemBag(args->scalarInput[0])) return false;
        int32_t h = 0;
        if (normHandle(args->scalarInput[0], h) && h == kSystemKeychainHandle) return false;
        uint32_t targetUid = 0;
        int32_t canon = 0;
        bool unlocked = false;
        const int32_t rc = resolveUser(args->scalarInput[0], false, caps, uid, targetUid, canon, unlocked);
        if (rc != kRcSuccess) {
            *rcOut = rc;
            return true;
        }
        uint8_t der[192];
        const size_t n = encodeDeviceState(der, sizeof(der), kStateFlags,
                                           unlocked ? kUnlockedState : kLockedState, canon);
        *rcOut = n ? writeOutput(args, der, n) : kRcNoSpace;
        return true;
    }
    case kSelWrapKey: {
        if (args->scalarInputCount != 2 || !args->scalarInput || !args->scalarOutput || args->scalarOutputCount != 1) {
            return false;
        }
        if (isSystemBag(args->scalarInput[0])) return false; // Upstream system bag format.
        int32_t h = 0;
        if (normHandle(args->scalarInput[0], h) && h == kSystemKeychainHandle) return false;
        uint32_t targetUid = 0;
        int32_t canon = 0;
        bool unlocked = false;
        if (resolveUser(args->scalarInput[0], true, caps, uid, targetUid, canon, unlocked) != kRcSuccess || !unlocked) {
            *rcOut = kRcError;
            return true;
        }
        uint8_t plain[kMaxKeyBytes], key[32], blob[kTagBytes + kMaxKeyBytes];
        size_t n = 0;
        int32_t rc = readInput(args, plain, sizeof(plain), n);
        if (rc == kRcSuccess && userClassKey(targetUid, static_cast<uint32_t>(args->scalarInput[1]), key)) {
            wrapTag(key, plain, n, blob);
            wrapStream(key, blob, plain, blob + kTagBytes, n);
            rc = writeOutput(args, blob, kTagBytes + n);
            if (rc == kRcSuccess) {
                args->scalarOutput[0] = args->scalarInput[1];
                __atomic_fetch_add(&tb520fu_aks_userbag_ops, 1u, __ATOMIC_RELAXED);
            }
        } else if (rc == kRcSuccess) {
            rc = kRcError;
        }
        wipe(plain, sizeof(plain));
        wipe(key, sizeof(key));
        wipe(blob, sizeof(blob));
        *rcOut = rc;
        return true;
    }
    case kSelUnwrapKey: {
        if (args->scalarInputCount != 2 || !args->scalarInput || args->scalarOutputCount != 0) return false;
        if (isSystemBag(args->scalarInput[0])) return false;
        int32_t h = 0;
        if (normHandle(args->scalarInput[0], h) && h == kSystemKeychainHandle) return false;
        uint32_t targetUid = 0;
        int32_t canon = 0;
        bool unlocked = false;
        if (resolveUser(args->scalarInput[0], true, caps, uid, targetUid, canon, unlocked) != kRcSuccess || !unlocked) {
            *rcOut = kRcError;
            return true;
        }
        uint8_t blob[kTagBytes + kMaxKeyBytes], plain[kMaxKeyBytes], key[32], tag[kTagBytes];
        size_t n = 0;
        int32_t rc = readInput(args, blob, sizeof(blob), n);
        if (rc == kRcSuccess) {
            if (n <= kTagBytes) {
                rc = kRcBadArgument;
            } else {
                const size_t ptLen = n - kTagBytes;
                bool matched = false;
                if (userClassKey(targetUid, static_cast<uint32_t>(args->scalarInput[1]), key)) {
                    wrapStream(key, blob, blob + kTagBytes, plain, ptLen);
                    wrapTag(key, plain, ptLen, tag);
                    matched = ctEqual(tag, blob, kTagBytes);
                }
                // Legacy fallback: items written in keychain-2.db before per-UID user bags used deviceKey().
                if (!matched && deviceKey(key)) {
                    wrapStream(key, blob, blob + kTagBytes, plain, ptLen);
                    wrapTag(key, plain, ptLen, tag);
                    matched = ctEqual(tag, blob, kTagBytes);
                }
                rc = matched ? writeOutput(args, plain, ptLen) : kRcError;
            }
        }
        wipe(blob, sizeof(blob));
        wipe(plain, sizeof(plain));
        wipe(key, sizeof(key));
        wipe(tag, sizeof(tag));
        *rcOut = rc;
        return true;
    }
    case kSelBagUuid: {
        if (args->scalarInputCount != 1 || !args->scalarInput) return false;
        if (isSystemBag(args->scalarInput[0])) return false;
        int32_t h = 0;
        if (normHandle(args->scalarInput[0], h) && h == kSystemKeychainHandle) return false;
        uint32_t targetUid = 0;
        int32_t canon = 0;
        bool unlocked = false;
        if (resolveUser(args->scalarInput[0], false, caps, uid, targetUid, canon, unlocked) != kRcSuccess) {
            return false;
        }
        uint8_t uuid[16];
        if (!userBagUuid(targetUid, uuid)) { *rcOut = kRcError; return true; }
        args->scalarOutputCount = 0;
        *rcOut = writeOutput(args, uuid, sizeof(uuid));
        wipe(uuid, sizeof(uuid));
        return true;
    }
    case kSelRefKey:
        return handleRefKey(args, caps, uid, *rcOut);
    default:
        return false;
    }
}
#endif // !TB520FU_AKS_HOST_TEST
