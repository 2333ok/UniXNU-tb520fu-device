// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-C synthetic hardware identity derivation and CHRP NVRAM variable writer
// for TB520FU macOS 27.3 Apple Account / App Store / APNs bring-up.
// CHRP NVRAM layout and 0xFF escaping adapted from onepluspad-2pro-macos@747d59d6.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TB520FU_SERIAL_LEN 10u
#define TB520FU_MLB_LEN    17u
#define TB520FU_ROM_LEN    6u
#define TB520FU_UDID_LEN   25u /* "%08X-%016llX" */

#define TB520FU_NVRAM_MLB_KEY "4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:MLB"
#define TB520FU_NVRAM_ROM_KEY "4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:ROM"

static inline uint32_t tb520fu_id_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void tb520fu_id_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline bool tb520fu_id_is_zero(const uint8_t *p, size_t n)
{
    uint8_t a = 0;
    for (size_t i = 0; i < n; ++i) a |= p[i];
    return a == 0;
}

static inline uint8_t tb520fu_chrp_cksum(const uint8_t h[16])
{
    uint32_t s = h[0];
    for (size_t i = 2u; i < 16u; ++i) s += h[i];
    while (s > 255u) s = (s & 255u) + (s >> 8);
    return (uint8_t)s;
}

static inline uint32_t tb520fu_chrp_adler32(const uint8_t *d, size_t n)
{
    uint32_t s1 = 1u, s2 = 0u;
    for (size_t i = 0; i < n; ++i) {
        s1 = (s1 + d[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

/*
 * Map a 32-byte digest into Crockford-style uppercase ASCII alphanumeric
 * tokens (0-9, A-Z excluding I/L/O/U) so synthetic serials and MLBs stay
 * deterministic per ECID and never collide with reserved characters.
 */
static inline void tb520fu_id_format_token(const uint8_t digest[32], char *out, size_t len)
{
    static const char kAlphabet[32] = {
        '0','1','2','3','4','5','6','7','8','9',
        'A','B','C','D','E','F','G','H','J','K',
        'M','N','P','Q','R','S','T','V','W','X',
        'Y','Z',
    };
    for (size_t i = 0; i < len && i < 32u; ++i) {
        out[i] = kAlphabet[digest[i] & 31u];
    }
    out[len] = '\0';
}

static inline void tb520fu_id_format_udid(uint32_t chip_id, uint64_t ecid, char out[TB520FU_UDID_LEN + 1u])
{
    static const char kHex[16] = {
        '0','1','2','3','4','5','6','7','8','9','A','B','C','D','E','F'
    };
    for (unsigned i = 0; i < 8u; ++i) {
        out[i] = kHex[(chip_id >> (28u - 4u * i)) & 0xfu];
    }
    out[8] = '-';
    for (unsigned i = 0; i < 16u; ++i) {
        out[9u + i] = kHex[(ecid >> (60u - 4u * i)) & 0xfu];
    }
    out[25] = '\0';
}

/*
 * Parse a CHRP NVRAM image (/chosen/nvram-proxy-data), replace an existing
 * variable or insert a new one in the "common" partition using XNU
 * iokit/Kernel/IONVRAM.cpp 0xFF byte escaping, and update the Adler-32 over
 * nv[20..sz). On parse failure or insufficient space, leaves nv untouched
 * and returns false.
 */
static inline bool tb520fu_chrp_nvram_set_var(uint8_t *nv, size_t sz,
                                              const char *name,
                                              const uint8_t *val, size_t vlen)
{
    if (!nv || !name || !name[0] || (!val && vlen) || sz < 64u || sz > 65536u) {
        return false;
    }
    size_t nlen = 0;
    while (name[nlen]) {
        if (name[nlen] == '=' || nlen >= sz) return false;
        ++nlen;
    }
    if (nv[0] != 0x70u || nv[1] != tb520fu_chrp_cksum(nv) || nv[2] != 2u || nv[3] != 0u ||
        memcmp(nv + 4, "nvram\0\0\0\0\0\0\0", 12) != 0 ||
        tb520fu_chrp_adler32(nv + 20u, sz - 20u) != tb520fu_id_le32(nv + 16u)) {
        return false;
    }

    size_t data_start = 0, data_end = 0;
    for (size_t off = 32u; off < sz; ) {
        if (sz - off < 16u) return false;
        const uint8_t *hdr = nv + off;
        if ((hdr[0] != 0x70u && hdr[0] != 0x7fu) || hdr[1] != tb520fu_chrp_cksum(hdr)) {
            return false;
        }
        size_t plen = ((size_t)hdr[2] | ((size_t)hdr[3] << 8)) * 16u;
        if (plen < 16u || plen > sz - off) return false;
        if (memcmp(hdr + 4, "common\0\0\0\0\0\0", 12) == 0) {
            if (hdr[0] != 0x70u || data_start != 0u || plen <= 16u) return false;
            data_start = off + 16u;
            data_end = off + plen;
        }
        off += plen;
    }
    if (data_start == 0u) return false;

    size_t cur = data_start, match_start = 0, match_end = 0;
    bool found = false;
    while (cur < data_end && nv[cur] != 0u) {
        size_t nul = cur, eq = 0;
        while (nul < data_end && nv[nul] != 0u) {
            if (eq == 0u && nv[nul] == '=') eq = nul;
            ++nul;
        }
        if (nul >= data_end || eq <= cur) return false;
        if (eq - cur == nlen && memcmp(nv + cur, name, nlen) == 0) {
            if (found) return false;
            found = true;
            match_start = cur;
            match_end = nul + 1u;
        }
        cur = nul + 1u;
    }
    if (!tb520fu_id_is_zero(nv + cur, data_end - cur)) return false;

    const size_t used_end = cur;
    const size_t bank_cap = data_end - data_start;
    size_t esc_len = 0;
    for (size_t i = 0; i < vlen; ++i) {
        const size_t step = (val[i] == 0x00u || val[i] == 0xffu) ? 2u : 1u;
        if (step > bank_cap - esc_len) return false;
        esc_len += step;
    }
    if (nlen + 2u > bank_cap - esc_len) return false;
    const size_t new_entry = nlen + 1u + esc_len + 1u;
    const size_t old_entry = found ? (match_end - match_start) : 0u;
    const size_t used_before = used_end - data_start;
    if (new_entry > bank_cap - (used_before - old_entry)) return false;
    const size_t new_used = used_before - old_entry + new_entry;
    if (new_used >= bank_cap) return false;

    const size_t write_at = found ? match_start : used_end;
    if (found && new_entry != old_entry) {
        memmove(nv + match_start + new_entry, nv + match_end, used_end - match_end);
    }
    memcpy(nv + write_at, name, nlen);
    size_t p = write_at + nlen;
    nv[p++] = '=';
    for (size_t i = 0; i < vlen; ++i) {
        const uint8_t b = val[i];
        if (b == 0x00u || b == 0xffu) {
            nv[p++] = 0xffu;
            nv[p++] = b ? 0x81u : 0x01u;
        } else {
            nv[p++] = b;
        }
    }
    nv[p++] = 0u;
    memset(nv + data_start + new_used, 0, data_end - (data_start + new_used));
    tb520fu_id_put_le32(nv + 16u, tb520fu_chrp_adler32(nv + 20u, sz - 20u));
    return true;
}

#ifdef __cplusplus
extern "C" {
#endif
void tb520fu_identity_init(void);
bool tb520fu_identity_seed_chrp(uint8_t *buf, size_t size);
void tb520fu_identity_seed_nvram_object(void *iodtnvram_obj);
#ifdef __cplusplus
}
#endif
