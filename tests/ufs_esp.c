// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../firmware/dualboot/lapis_esp.h"

static uint8_t blocks[12][BLOCK];
static uint8_t *primary = blocks[1], *backup = blocks[10], *fat = blocks[11];
static uint32_t start, size;
static unsigned calls, fail;
static LapisEsp d;

static int fetch(uint32_t lba, void *dst) {
    assert(lba < 6 || lba == start || (lba >= LAST-4 && lba <= LAST));
    if (++calls == fail) return 0;
    unsigned n = lba < 6 ? lba : lba == start ? 11 : 10-(LAST-lba);
    memcpy(dst,blocks[n],BLOCK);
    return 1;
}

static void put(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++, v >>= 8) p[i] = v;
}

static void seal(uint8_t *p) {
    put(p+16,0);
    put(p+16,crc(p,92));
}

static void mirror(void) {
    uint8_t *t = (uint8_t *)blocks + 2*BLOCK;
    memcpy(t+TABLE,t,TABLE);
    put(primary+88,crc(t,TABLE));
    put(backup+88,le(primary+88));
    seal(primary);
    seal(backup);
}

static void check(int valid) {
    calls = 0;
    assert(discover(&d,fetch) == valid);
    assert(d.first == (valid ? start : 0) && d.count == (valid ? size : 0));
    if (valid) assert(calls == 12);
}

static void layout(void) {
    uint8_t *esp = blocks[2]+128*SLOT;
    start = le(esp+32);
    size = le(esp+40)-start+1;
    fat[12] = 16;
    fat[13] = 1;
    fat[14] = 32;
    fat[16] = 2;
    put(fat+32,size);
    put(fat+36,size/1024);
    put(fat+44,2);
    fat[510] = 85;
    fat[511] = 170;
    check(1);
    assert(fits(&d,0,size) && fits(&d,size-1,1));
    assert(!fits(&d,size,1) && !fits(&d,size-1,2) && !fits(&d,UINT64_MAX,2));
    assert(!fits(&d,1,UINT64_MAX));
    for (fail = 1; fail <= 12; fail++) check(0);
    fail = 0;
    for (unsigned i = 0; i < 12; i++) {
        int off = i == 0 ? 450 : i == 11 ? 510 : 16;
        blocks[i][off] ^= 1;
        check(0);
        blocks[i][off] ^= 1;
    }
    backup[56] ^= 1;
    seal(backup);
    check(0);
    backup[56] ^= 1;
    seal(backup);
    // Both tables agree and have correct CRCs, but their semantics are wrong.
    int offsets[] = {0,32,36,40,44,56,57,78,128+32,256+40,384};
    for (unsigned i = 0; i < sizeof(offsets)/sizeof(*offsets); i++) {
        esp[offsets[i]] ^= 1;
        mirror();
        check(0);
        esp[offsets[i]] ^= 1;
    }
    for (int off = 0; off <= 16; off += 16) {
        uint8_t saved[16];
        memcpy(saved,esp+128+off,16);
        memcpy(esp+128+off,esp+off,16);
        mirror();
        check(0);
        memcpy(esp+128+off,saved,16);
    }
    mirror();
    int bad[] = {12,13,16,17,32,39,44};
    for (unsigned i = 0; i < sizeof(bad)/sizeof(*bad); i++) {
        fat[bad[i]] ^= 2;
        check(0);
        fat[bad[i]] ^= 2;
    }
    check(1);
    printf("LUN0 ESP %u + %u host PASS\n",start,size);
}

int main(void) {
    assert(crc((const uint8_t *)"123456789",9) == 0xcbf43926);
    uint8_t vendor[sizeof(qcom_lu0)];
    memcpy(vendor,qcom_lu0,sizeof(vendor));
    assert(lun0(vendor,sizeof(vendor)));
    for (unsigned i = 0; i < sizeof(vendor); i++) {
        assert(!lun0(vendor,i));
        vendor[i] ^= 1;
        assert(!lun0(vendor,sizeof(vendor)));
        vendor[i] ^= 1;
    }
    uint8_t p[] = {1,1,6,0,0,0,3,25,6,0,0,0,127,255,4,0};
    assert(lun0(p,sizeof(p)));
    for (unsigned i = 0; i < sizeof(p); i++) assert(!lun0(p,i));
    for (unsigned i = 0; i < sizeof(p); i++) {
        if (i == 1 || i == 4 || i == 5 || i == 10) continue;
        p[i] ^= 4;
        assert(!lun0(p,sizeof(p)));
        p[i] ^= 4;
    }
    for (int i = 0; i < 3; i++) {
        assert(fread(blocks,BLOCK,11,stdin) == 11);
        if (!i) check(0); // stock GPT
        else layout();
    }
    assert(getchar() == EOF);
}
