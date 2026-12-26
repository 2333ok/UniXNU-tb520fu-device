// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuTouch/TouchProtocol.h"
#include <assert.h>
#include <string.h>

static void point(uint8_t *slot, unsigned id, unsigned x, unsigned y)
{
    slot[0] = (id << 3) | 1;
    slot[1] = x >> 8;
    slot[2] = x;
    slot[3] = y >> 8;
    slot[4] = y;
}

int main(void)
{
    struct touch_state old = {0}, next;
    uint8_t raw[60] = {0}, report[62], retry[62];
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == 0);
    // From top left to bottom right, raw X decreases and raw Y increases.
    point(raw, 10, 0, 29439);
    point(raw + 6, 1, 18399, 0);
    point(raw + 12, 1, 100, 200); // duplicate
    point(raw + 18, 2, 18400, 0); // outside panel
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == 62);
    assert(next.down == 2 && report[61] == 2);
    const uint8_t corners[] = {3, 3,1,0,0,0,0, 3,10,255,127,255,127};
    assert(!memcmp(report, corners, sizeof(corners)));
    old = next;
    memset(raw, 0, sizeof(raw));
    point(raw, 1, 9000, 14000);
    raw[0] = (1 << 3) | 2;
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == 62);
    assert(next.down == 1 && report[61] == 2 && report[7] == 2 && report[8] == 10);
    assert(!memcmp(report + 9, corners + 9, 4));
    // Simulate rejected submission. Previous state must still produce the lift.
    assert(touch_prepare(raw, sizeof(raw), &old, &next, retry) == 62);
    assert(!memcmp(retry, report, sizeof(report)));
    old = next;
    memset(raw, 0, sizeof(raw));
    point(raw, 1, 18399, 29439); // top right
    point(raw + 6, 2, 0, 0);    // bottom left
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == 62);
    assert(next.by_id[0].x == 32767 && next.by_id[0].y == 0);
    assert(next.by_id[1].x == 0 && next.by_id[1].y == 32767);
    old = next;
    for (unsigned i = 0; i < 10; ++i) point(raw + 6*i, i+1, i*500, i*1000);
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == 62);
    assert(next.down == 10 && report[61] == 10);
    old = next;
    memset(raw, 0, sizeof(raw));
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == 62);
    assert(!next.down && report[61] == 10);
    for (unsigned i = 0; i < 10; ++i) assert(report[1 + 6*i] == 2);
    old = next;
    assert(!touch_prepare(raw, sizeof(raw), &old, &next, report));
    assert(touch_prepare(raw, 59, &old, &next, report) == TB520FU_NVT_ERR_PARAM);
    memset(raw, 0x77, sizeof(raw));
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == TB520FU_NVT_ERR_FRAME);
    memset(raw, 0xfd, sizeof(raw));
    assert(touch_prepare(raw, sizeof(raw), &old, &next, report) == TB520FU_NVT_ERR_FRAME);
}
