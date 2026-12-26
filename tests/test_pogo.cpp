// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include "../package/Tb520fuPogo/Protocol.h"
using namespace lapis_pogo;

int main()
{
    uint8_t data[128], out[128], frame[264];
    Decoder decoder{};
    for (unsigned seed = 0; seed < 128; ++seed) {
        for (unsigned i = 0; i < 128; ++i) data[i] = (i & 1 ? 0x7d : 0x7e) ^ kOwbKeyDict[(seed+i) & 63];
        assert(!encode(data, 128, seed, frame, 263));
        unsigned n = encode(data, 128, seed, frame, sizeof(frame));
        for (unsigned i = 0; i < n - 1; ++i) assert(!decoder.push(frame[i], out));
        assert(decoder.push(frame[n - 1], out) == 128);
        assert(!memcmp(data, out, 128));
        frame[5] ^= 1;
        for (unsigned i = 0; i < n; ++i) assert(!decoder.push(frame[i], out));
    }
    decoder.push(0x7e, out);
    decoder.push(0xff, out);
    for (int i = 0; i < 512; ++i) assert(!decoder.push(1, out));
    assert(!decoder.push(0x7e, out));

    Keyboard k{};
    uint8_t r[9];
    const uint8_t keys[] = {0x11,8,2,0,4,5,0,0,0,0};
    const uint8_t up[] = {0x11,7,0,0,0,0,0,0,0};
    const uint8_t media[] = {0x12,4,0xe9,0,0x92,3};
    k.update(keys, sizeof(keys));
    k.update(media, sizeof(media));
    k.update(media, sizeof(media));
    k.report(r);
    assert(k.disabled && r[0] == 2 && r[2] == 4 && r[3] == 5 && r[8] == 4);
    k.update(up, sizeof(up));
    k.report(r);
    assert(!r[0] && !r[2] && r[8] == 4);

    const uint8_t brightness[] = {0x12,4,0x70,0,0x6f,0};
    k.update(brightness, sizeof(brightness));
    k.report(r);
    assert(r[8] == 24);
    k.fn = true;
    k.report(r);
    assert(!r[8] && r[2] == 0x3e && r[3] == 0x3f);

    Pad pad{};
    uint8_t touch[] = {0x13,6,0,0x11,30,40,90,0,0x21,100,50,90,0};
    const uint8_t lift[] = {0x13,1,0};
    assert(!pad.update(touch, 0).x);
    touch[4] += 3;
    assert(pad.update(touch, 5000000).x == 2);
    touch[3] = 0x31;
    touch[4] += 30;
    assert(!pad.update(touch, 9000000).x);
    assert(pad.update(lift, 50000000).buttons == 1);
    pad = {};
    touch[1] = 11;
    pad.update(touch, 0);
    touch[6] += 28;
    touch[11] += 28;
    assert(pad.update(touch, 20000000).wheel == -1);
    assert(!pad.update(lift, 60000000).buttons);
    touch[2] = 1;
    assert(pad.update(touch, 80000000).buttons == 2);
    assert(!pad.update(lift, 100000000).buttons);
    pad = {};
    touch[2] = 0;
    pad.update(touch, 0);
    assert(pad.update(lift, 100000000).buttons == 2);
    pad = {};
    pad.update(touch, 0);
    touch[4] += 110;
    touch[9] += 110;
    pad.update(touch, 30000000);
    assert(!pad.update(lift, 60000000).buttons);
    pad = {};
    touch[1] = 6;
    touch[2] = 1;
    assert(pad.update(touch, 0).buttons == 1);
    touch[4] -= 30;
    Mouse drag = pad.update(touch, 30000000);
    assert(drag.x == -20 && drag.buttons == 1);
    assert(!pad.update(lift, 60000000).buttons);
}
