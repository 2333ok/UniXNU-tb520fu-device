// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests (ASan/UBSan) for TB520FU Apple Account / App Store subsystems:
// - Tb520fuIdentity.h (synthetic serial/MLB/UDID + CHRP NVRAM MLB/ROM upsert)
// - Tb520fuKeyStoreExt.cpp (per-UID UserBagStore lifecycle, key wrapping, DER & ACL checks)
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../package/Tb520fuIdentity.h"

// Minimal host SHA-256 + HMAC-SHA256 for TB520FU_AKS_HOST_TEST.
namespace host_sha256 {
static inline uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
static const uint32_t K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u,
};
struct Ctx {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t len;
};
static void init(Ctx &c) {
    c.h[0]=0x6a09e667u; c.h[1]=0xbb67ae85u; c.h[2]=0x3c6ef372u; c.h[3]=0xa54ff53au;
    c.h[4]=0x510e527fu; c.h[5]=0x9b05688cu; c.h[6]=0x1f83d9abu; c.h[7]=0x5be0cd19u;
    c.bits = 0; c.len = 0;
}
static void compress(Ctx &c, const uint8_t b[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = ((uint32_t)b[4*i]<<24)|((uint32_t)b[4*i+1]<<16)|((uint32_t)b[4*i+2]<<8)|b[4*i+3];
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3);
        uint32_t s1 = rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=c.h[0],b0=c.h[1],cc=c.h[2],d=c.h[3],e=c.h[4],f=c.h[5],g=c.h[6],h=c.h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr(e,6)^rotr(e,11)^rotr(e,25);
        uint32_t ch = (e&f)^((~e)&g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr(a,2)^rotr(a,13)^rotr(a,22);
        uint32_t maj = (a&b0)^(a&cc)^(b0&cc);
        uint32_t t2 = S0 + maj;
        h=g; g=f; f=e; e=d+t1; d=cc; cc=b0; b0=a; a=t1+t2;
    }
    c.h[0]+=a; c.h[1]+=b0; c.h[2]+=cc; c.h[3]+=d; c.h[4]+=e; c.h[5]+=f; c.h[6]+=g; c.h[7]+=h;
}
static void update(Ctx &c, const uint8_t *p, size_t n) {
    c.bits += (uint64_t)n * 8u;
    while (n > 0) {
        size_t take = 64 - c.len;
        if (take > n) take = n;
        memcpy(c.buf + c.len, p, take);
        c.len += take; p += take; n -= take;
        if (c.len == 64) { compress(c, c.buf); c.len = 0; }
    }
}
static void finish(Ctx &c, uint8_t out[32]) {
    c.buf[c.len++] = 0x80u;
    if (c.len > 56) {
        memset(c.buf + c.len, 0, 64 - c.len);
        compress(c, c.buf);
        c.len = 0;
    }
    memset(c.buf + c.len, 0, 56 - c.len);
    for (int i = 0; i < 8; ++i) c.buf[56 + i] = (uint8_t)(c.bits >> (56 - 8*i));
    compress(c, c.buf);
    for (int i = 0; i < 8; ++i) {
        out[4*i]   = (uint8_t)(c.h[i] >> 24);
        out[4*i+1] = (uint8_t)(c.h[i] >> 16);
        out[4*i+2] = (uint8_t)(c.h[i] >> 8);
        out[4*i+3] = (uint8_t)(c.h[i]);
    }
}
} // namespace host_sha256

#define TB520FU_AKS_HOST_TEST 1
namespace tb520fu_aks {
struct ByteSpan;
static void sha256Chunks(const ByteSpan *chunks, size_t count, uint8_t out[32]);
static bool deviceKey(uint8_t key[32]);
}
#include "../package/Tb520fuKeyStoreExt.cpp"

namespace tb520fu_aks {
static void sha256Chunks(const ByteSpan *chunks, size_t count, uint8_t out[32]) {
    host_sha256::Ctx ctx;
    host_sha256::init(ctx);
    for (size_t i = 0; i < count; ++i) {
        if (chunks[i].data && chunks[i].len) host_sha256::update(ctx, chunks[i].data, chunks[i].len);
    }
    host_sha256::finish(ctx, out);
}
static bool deviceKey(uint8_t key[32]) {
    const uint8_t ecid[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t dom[] = "UniXNU AppleKeyStore v1";
    const ByteSpan chunks[2] = {{dom, sizeof(dom) - 1}, {ecid, sizeof(ecid)}};
    sha256Chunks(chunks, 2, key);
    return true;
}
} // namespace tb520fu_aks

static void make_empty_chrp(uint8_t nv[8192]) {
    memset(nv, 0, 8192);
    auto set_hdr = [](uint8_t *h, uint8_t sig, uint16_t blocks, const char *name) {
        memset(h, 0, 16);
        h[0] = sig;
        h[2] = (uint8_t)(blocks & 0xffu);
        h[3] = (uint8_t)(blocks >> 8);
        memcpy(h + 4, name, strlen(name));
        h[1] = tb520fu_chrp_cksum(h);
    };
    set_hdr(nv, 0x70u, 2u, "nvram");
    set_hdr(nv + 32, 0x70u, (16u + 2048u) / 16u, "common");
    size_t free_at = 32u + 16u + 2048u;
    set_hdr(nv + free_at, 0x70u, (uint16_t)((8192u - free_at) / 16u), "free");
    tb520fu_id_put_le32(nv + 16, tb520fu_chrp_adler32(nv + 20, 8192 - 20));
}

static void test_identity_and_chrp() {
    char udid[TB520FU_UDID_LEN + 1];
    tb520fu_id_format_udid(0x6050u, 1ULL, udid);
    assert(strcmp(udid, "00006050-0000000000000001") == 0);

    uint8_t d1[32], d2[32];
    const uint8_t ecid1[8] = {1,0,0,0,0,0,0,0};
    const uint8_t ecid2[8] = {2,0,0,0,0,0,0,0};
    const tb520fu_aks::ByteSpan c1[2] = {{(const uint8_t*)"TB520FU-IDENTITY-SERIAL-v1", 26}, {ecid1, 8}};
    const tb520fu_aks::ByteSpan c2[2] = {{(const uint8_t*)"TB520FU-IDENTITY-SERIAL-v1", 26}, {ecid2, 8}};
    tb520fu_aks::sha256Chunks(c1, 2, d1);
    tb520fu_aks::sha256Chunks(c2, 2, d2);
    char s1[11], s2[11], m1[18];
    tb520fu_id_format_token(d1, s1, TB520FU_SERIAL_LEN);
    tb520fu_id_format_token(d2, s2, TB520FU_SERIAL_LEN);
    tb520fu_id_format_token(d1, m1, TB520FU_MLB_LEN);
    assert(strlen(s1) == 10 && strlen(m1) == 17);
    assert(strcmp(s1, s2) != 0);

    // CHRP NVRAM upsert tests
    uint8_t nv[8192];
    make_empty_chrp(nv);
    assert(tb520fu_chrp_nvram_set_var(nv, sizeof(nv), "boot-args", (const uint8_t*)"serial=3", 8));
    assert(tb520fu_chrp_nvram_set_var(nv, sizeof(nv), TB520FU_NVRAM_MLB_KEY, (const uint8_t*)m1, 17));
    const uint8_t tricky_rom[6] = {0xa6, 0x00, 0x2a, 0xff, 0x29, 0x31};
    assert(tb520fu_chrp_nvram_set_var(nv, sizeof(nv), TB520FU_NVRAM_ROM_KEY, tricky_rom, 6));
    assert(tb520fu_chrp_adler32(nv + 20, sizeof(nv) - 20) == tb520fu_id_le32(nv + 16));

    // Verify 0x00 -> 0xFF 0x01 and 0xFF -> 0xFF 0x81 escaping inside common partition
    const uint8_t expected_rom_esc[] = {0xa6, 0xff, 0x01, 0x2a, 0xff, 0x81, 0x29, 0x31, 0x00};
    const char *common = (const char *)(nv + 48);
    assert(strncmp(common, "boot-args=serial=3", 18) == 0 && common[18] == '\0');
    const uint8_t *p = nv + 48 + 19;
    assert(memcmp(p, TB520FU_NVRAM_MLB_KEY "=", strlen(TB520FU_NVRAM_MLB_KEY) + 1) == 0);
    p += strlen(TB520FU_NVRAM_MLB_KEY) + 1;
    assert(memcmp(p, m1, 17) == 0 && p[17] == '\0');
    p += 18;
    assert(memcmp(p, TB520FU_NVRAM_ROM_KEY "=", strlen(TB520FU_NVRAM_ROM_KEY) + 1) == 0);
    p += strlen(TB520FU_NVRAM_ROM_KEY) + 1;
    assert(memcmp(p, expected_rom_esc, sizeof(expected_rom_esc)) == 0);

    // Replace existing variable (shorter then longer) and verify boot-args preserved
    assert(tb520fu_chrp_nvram_set_var(nv, sizeof(nv), TB520FU_NVRAM_MLB_KEY, (const uint8_t*)"SHORT", 5));
    assert(tb520fu_chrp_nvram_set_var(nv, sizeof(nv), TB520FU_NVRAM_MLB_KEY, (const uint8_t*)m1, 17));
    assert(strncmp((const char *)(nv + 48), "boot-args=serial=3", 18) == 0);

    // Corrupt image must fail without modifying buffer
    uint8_t snap[8192];
    nv[16] ^= 0x55;
    memcpy(snap, nv, sizeof(snap));
    assert(!tb520fu_chrp_nvram_set_var(nv, sizeof(nv), "x", (const uint8_t*)"1", 1));
    assert(memcmp(nv, snap, sizeof(snap)) == 0);

    printf("PASS: identity & CHRP NVRAM tests (serial=%s mlb=%s)\n", s1, m1);
}

static void test_userbag_and_der() {
    using namespace tb520fu_aks;
    UserBagStore store;
    assert(store.init());

    // applekeystored create -> set_system(501) -> save -> unload -> load -> set_system(501) -> unlock
    int32_t h = 0;
    assert(store.createBag(h) == kRcSuccess && h == kStagingHandle);
    assert(store.setSystem(static_cast<uint64_t>(h), 501, 0) == kRcSuccess);
    uint8_t blob[kUserBlobBytes];
    assert(store.saveBag(static_cast<uint64_t>(h), blob) == kRcSuccess);
    assert(store.unloadBag(static_cast<uint64_t>(h)) == kRcSuccess);

    bool unlocked = false;
    assert(store.queryUser(501, true, unlocked) && unlocked);

    int32_t h2 = 0;
    assert(store.loadBag(blob, sizeof(blob), h2) == kRcSuccess && h2 == kStagingHandle);
    assert(store.setSystem(static_cast<uint64_t>(h2), 501, 0) == kRcSuccess);
    assert(store.queryUser(501, true, unlocked) && !unlocked);
    assert(store.setUnlocked(static_cast<uint64_t>(h2), true) == kRcSuccess);
    assert(store.queryUser(501, true, unlocked) && unlocked);
    assert(store.unloadBag(static_cast<uint64_t>(h2)) == kRcSuccess);

    // Corrupt blob rejected
    blob[20] ^= 1;
    assert(store.loadBag(blob, sizeof(blob), h2) == kRcError);

    // Domain separation between UIDs & classes
    uint8_t k501c4[32], k501c8[32], k502c4[32];
    assert(userClassKey(501, 4, k501c4));
    assert(userClassKey(501, 8, k501c8));
    assert(userClassKey(502, 4, k502c4));
    assert(memcmp(k501c4, k501c8, 32) != 0);
    assert(memcmp(k501c4, k502c4, 32) != 0);

    // Wrap + unwrap round trip
    const uint8_t pt[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t wrapped[kTagBytes + 16], out[16], tag[kTagBytes];
    wrapTag(k501c4, pt, sizeof(pt), wrapped);
    wrapStream(k501c4, wrapped, pt, wrapped + kTagBytes, sizeof(pt));
    wrapStream(k501c4, wrapped, wrapped + kTagBytes, out, sizeof(pt));
    wrapTag(k501c4, out, sizeof(pt), tag);
    assert(ctEqual(tag, wrapped, kTagBytes));
    assert(memcmp(out, pt, sizeof(pt)) == 0);

    // Device state DER encoding & lookup
    uint8_t der[192];
    size_t dlen = encodeDeviceState(der, sizeof(der), 4, 0, -501);
    assert(dlen > 0);
    bool found = false;
    uint8_t vtag = 0;
    DerSlice vbody{}, vtlv{};
    int64_t val = 0;
    assert(derDictLookup(der, dlen, "bh", found, vtag, vbody, vtlv) && found && vtag == 0x02);
    assert(decodeDerInt64(vbody.data, vbody.len, val) && val == -501);
    assert(derDictLookup(der, dlen, "sls", found, vtag, vbody, vtlv) && found && vtag == 0x02);
    assert(decodeDerInt64(vbody.data, vbody.len, val) && val == 0);

    // ACL check: unconstrained passes, constrained fails
    // {"acl": {"osgn": true}}
    const uint8_t unconstrained_acl[] = {
        0x31, 0x14,
          0x30, 0x12,
            0x0c, 0x03, 'a','c','l',
            0x31, 0x0b,
              0x30, 0x09,
                0x0c, 0x04, 'o','s','g','n',
                0x01, 0x01, 0x01
    };
    assert(refKeyUseIsUnconstrained({unconstrained_acl, sizeof(unconstrained_acl)}));

    // {"acl": {"osgn": false}} must be rejected
    const uint8_t denied_acl[] = {
        0x31, 0x14,
          0x30, 0x12,
            0x0c, 0x03, 'a','c','l',
            0x31, 0x0b,
              0x30, 0x09,
                0x0c, 0x04, 'o','s','g','n',
                0x01, 0x01, 0x00
    };
    assert(!refKeyUseIsUnconstrained({denied_acl, sizeof(denied_acl)}));

    // Malformed DER length must also be rejected
    const uint8_t bad_der_acl[] = {0x31, 0x16, 0x30, 0x14, 0x0c, 0x03, 'a','c','l'};
    assert(!refKeyUseIsUnconstrained({bad_der_acl, sizeof(bad_der_acl)}));

    store.destroy();
    printf("PASS: UserBagStore, key wrapping, DER & ACL host tests\n");
}

int main() {
    test_identity_and_chrp();
    test_userbag_and_der();
    return 0;
}
