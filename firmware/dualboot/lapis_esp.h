// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only the fresh-install lapis 4 KiB LUN0 profile in scripts/dualboot.py.
#pragma once
#include <stdint.h>

enum { BLOCK = 4096, LAST = 60884991, SLOT = 16, TABLE = 4 * BLOCK };
typedef int (*ReadSector)(uint32_t lba, void *dest);
typedef struct {
    uint8_t entries[TABLE], buf[BLOCK];
    uint32_t first, count;
} LapisEsp;

static int same(const uint8_t *p, const void *q, unsigned n) {
    const uint8_t *b = q;
    while (n--) if (*p++ != *b++) return 0;
    return 1;
}

static uint32_t le(const uint8_t *p) {
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t crc(const uint8_t *p, unsigned n) {
    uint32_t v = UINT32_MAX;
    while (n--) {
        v ^= *p++;
        for (int i = 0; i < 8; i++) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0);
    }
    return ~v;
}

static int label(const uint8_t *e, const char *s) {
    for (int j = 56; j < 128; j += 2) {
        if (e[j] != *s || e[j+1]) return 0;
        if (*s) s++;
    }
    return !*s;
}

static int header(uint8_t *p, uint32_t lba, uint32_t checksum) {
    uint32_t saved = le(p+16);
    for (int j = 16; j < 20; j++) p[j] = 0;
    return same(p, "EFI PART", 8) && le(p+8) == 65536 && le(p+12) == 92 &&
        crc(p, 92) == saved && !le(p+20) && le(p+24) == lba && !le(p+28) &&
        le(p+32) == LAST+1-lba && !le(p+36) && le(p+40) == 6 && !le(p+44) &&
        le(p+48) == LAST-5 && !le(p+52) && le(p+72) == (lba == 1 ? 2 : LAST-4) &&
        !le(p+76) && le(p+80) == 128 && le(p+84) == 128 && le(p+88) == checksum;
}

static inline int discover(LapisEsp *d, ReadSector read) {
    static const uint8_t zero[128];
    static const uint8_t esp[] = {0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,
                                  0xba,0x4b,0,0xa0,0xc9,0x3e,0xc9,0x3b};
    static const char *const names[] = {
        "proinfo","lenovolock","lenovocust","lenovoraw","ssd","persist","misc",
        "keystore","frp","super","vbmeta_system_a","vbmeta_system_b","metadata",
        "rawdump","pstoredump","userdata","macos_esp","macos","macos_data"
    };
    uint8_t *p = d->buf, disk[16];
    d->first = d->count = 0;
    if (!read(0,p) || p[450] != 0xee || le(p+454) != 1 || le(p+458) != LAST ||
        !same(p+462,zero,48) || p[510] != 85 || p[511] != 170) return 0;
    for (unsigned i = 0; i < 4; i++) {
        uint8_t *e = d->entries + i*BLOCK;
        if (!read(2+i,e) || !read(LAST-4+i,p) || !same(p,e,BLOCK)) return 0;
    }
    uint32_t sum = crc(d->entries,TABLE);
    if (!read(1,p) || !header(p,1,sum) || same(p+56,zero,16)) return 0;
    for (int i = 0; i < 16; i++) disk[i] = p[56+i];
    if (!read(LAST,p) || !header(p,LAST,sum) || !same(p+56,disk,16)) return 0;

    uint32_t next = 6, first = 0, count = 0;
    for (unsigned i = 0; i < 128; i++) {
        uint8_t *e = d->entries + i*128;
        if (i >= sizeof(names)/sizeof(*names)) {
            if (!same(e,zero,128)) return 0;
            continue;
        }
        uint32_t a = le(e+32), b = le(e+40);
        if (i == SLOT) next = (next+2047u) & ~2047u;
        if (!label(e,names[i]) || le(e+36) || le(e+44) || a != next || b < a ||
            b > LAST-5 || (i == 15 && a != 5972392) || same(e,zero,16) ||
            same(e+16,zero,16) || same(e,esp,16) != (i == SLOT)) return 0;
        for (unsigned j = 0; j < i; j++)
            if (same(e+16,d->entries+j*128+16,16)) return 0;
        next = b+1;
        if (i == SLOT) {
            first = a;
            count = next-a;
        }
    }
    if (next != LAST-4 || count < 262144 || count % 2048 || !read(first,p)) return 0;
    // FAT32 sanity before exposing a slice to the firmware FAT driver.
    uint32_t reserved = p[14] + (p[15]<<8), fat = le(p+36);
    if (p[510] != 85 || p[511] != 170 || p[11] || p[12] != 16 || p[13] != 1 ||
        !reserved || p[16] != 2 || le(p+17) || p[22] || p[23] ||
        le(p+32) != count || !fat || fat > (count-reserved)/2) return 0;
    uint32_t clusters = count-reserved-2*fat;
    if (clusters < 65525 || fat < (clusters+1025)/1024 ||
        le(p+44) < 2 || le(p+44) >= clusters+2) return 0;
    d->first = first;
    d->count = count;
    return 1;
}

static inline int fits(const LapisEsp *d, uint64_t start, uint64_t blocks) {
    return start < d->count && blocks <= d->count-start;
}

#ifndef LAPIS_EXCLUSIVE_WARM
// QcomPkg.dec gEfiUfsLU0Guid, also present in the lapis stock UFSDxe.
// Only a *standalone* hardware vendor node, never a prefix of an HD/USB path.
static const uint8_t qcom_lu0[] = {
    1,4,20,0,0xc1,0x45,0x08,0x86,0x09,0xbe,0x55,0x43,
    0x8b,0xc1,0x30,0xd6,0x4f,0xf8,0xe6,0x3a,127,255,4,0
};
static int lun0(const uint8_t *p, unsigned limit) {
    if (limit >= sizeof(qcom_lu0) && same(p,qcom_lu0,4) &&
        same(p+4,qcom_lu0+4,16) && same(p+20,qcom_lu0+20,4)) return 1;
    while (limit >= 4) {
        unsigned len = p[2] + (p[3]<<8);
        if (len < 4 || len > limit) return 0;
        if (p[0] == 3 && p[1] == 0x19)
            return len == 6 && limit >= 10 && !p[5] &&
                   same(p+6,"\x7f\xff\x04\x00",4);
        if (p[0] != 1 && p[0] != 2) return 0;
        limit -= len;
        p += len;
    }
    return 0;
}
#endif
