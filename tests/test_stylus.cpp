// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include "../package/Tb520fuTouch/Stylus.h"
using namespace lapis_pen;

static void finish(uint8_t (&p)[packetSize])
{
    p[13] = 0;
    for (unsigned i = 0; i < 13; ++i) p[13] -= p[i];
}

int main()
{
    // Captured 6081/17 hover and contact samples, cdc-capture-smp2.log.
    uint8_t hover[] = {1,0x1d,0xff,0x3e,0x77,0,0,4,11,0,106,0x20,0xff,0x96};
    uint8_t down[] = {1,0x1e,0x45,0x40,0x73,3,0x9f,1,31,0,0,0x20,0xff,8};
    State pen;
    auto h = pen.next(hover);
    assert(h.id == 1 && h.flags == inRange && !h.pressure);
    assert(h.x == 15991 && h.y == 10720 && h.tiltX == 11 && h.tiltY == -4);
    pen.sent = h;
    auto d = pen.next(down);
    assert(d.flags == (inRange | tip) && d.pressure == 927);
    assert(d.x == 16499 && d.y == 10650 && d.tiltX == 31 && d.tiltY == -1);
    Pointer last{}, next{};
    assert(!last.prepare(h, next));
    assert(last.prepare(d, next) && next.bytes[0]);
    last = next;
    assert(!last.prepare(d, next));
    auto corner = d;
    corner.x = width - 1;
    corner.y = 0;
    assert(last.prepare(corner, next));
    assert(next.bytes[1] == 255 && next.bytes[2] == 127 && !next.bytes[3] && !next.bytes[4]);
    last = next;
    assert(last.prepare(h, next) && !next.bytes[0]);
    assert(!memcmp(last.bytes + 1, next.bytes + 1, 4));
    last = next;
    assert(!last.prepare(h, next));
    pen.sent = d;
    uint8_t control[packetSize] = {0xf0};
    assert(pen.next(control).flags == d.flags);
    down[13] ^= 1;
    assert(pen.next(down).pressure == 927);
    assert(pen.next(hover).flags == inRange);
    for (unsigned i = 0; i < 4; ++i) assert(pen.next(nullptr).flags == d.flags);
    auto r = pen.next(nullptr);
    assert(!r.flags && !r.pressure && r.x == d.x && r.y == d.y);
    control[0] = 0xff;
    assert(!pen.next(control).flags);
    uint8_t edge[packetSize] = {1,0x47,0xe0,0x73,0,0xff,0xff,0x80,0x7f,0,0,1};
    finish(edge);
    r = pen.next(edge);
    assert(!r.y && r.x == width - 1 && r.tiltX == 60 && r.tiltY == 60);
    assert(r.pressure == maxPressure && (r.flags & barrel));
    edge[1] = edge[2] = edge[3] = edge[4] = 0;
    finish(edge);
    r = pen.next(edge);
    assert(!r.x && r.y == height - 1);
    edge[5] = edge[6] = 0;
    finish(edge);
    assert(!pen.next(edge).flags);

    auto bitsOf = [](const auto &items) {
        unsigned bits = 0, count = 0, size = 0;
        for (unsigned i = 0; i < sizeof(items);) {
            unsigned tag = items[i++];
            unsigned len = tag & 3;
            assert(len <= 2 && i + len <= sizeof(items));
            if (tag == 0x75) size = items[i];
            if (tag == 0x95) count = items[i];
            if (tag == 0x81) bits += count * size;
            i += len;
        }
        return bits;
    };
    assert(bitsOf(descriptor) + 8 == sizeof(Report) * 8);
    assert(bitsOf(pointerDescriptor) == sizeof(Pointer) * 8);
}
