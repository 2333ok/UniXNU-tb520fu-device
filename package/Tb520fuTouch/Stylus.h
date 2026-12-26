// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// Pen schema and frame handling adapted from onepluspad-2pro-macos@c5dee36f
// StylusHid.h (original: UniXNU-xiaomipad8pro@751a0a12). NT36532 packet
// offsets and pressure range from UniXNU-tb710fu@4c507c1 Tb710fuNvt.c.
#pragma once
#include <stdint.h>
#include <string.h>

namespace lapis_pen {
constexpr unsigned offset = 65, packetSize = 14, frameSize = offset + packetSize;
constexpr unsigned width = 29440, height = 18400, maxPressure = 4095;
constexpr uint8_t tip = 1, barrel = 2, eraser = 4, inRange = 16;
constexpr uint8_t descriptor[] = {
    0x05,0x0d, 0x09,2, 0xa1,1, 0x85,1, 0x09,0x20, 0xa1,2, // Pen / logical Stylus
    0x09,0x42, 0x09,0x44, 0x09,0x45, 0x09,0x3c, 0x09,0x32,
    0x15,0, 0x25,1, 0x75,1, 0x95,5, 0x81,2, 0x95,3, 0x81,3,
    0x05,1, 0x09,0x30, 0x26,0xff,0x72, 0x75,16, 0x95,1, 0x81,2,
    0x09,0x31, 0x26,0xdf,0x47, 0x81,2,
    0x05,0x0d, 0x09,0x30, 0x26,0xff,0x0f, 0x81,2, // tip pressure
    0x09,0x3d, 0x09,0x3e, 0x15,0xc4, 0x25,60, 0x65,0x14,
    0x75,8, 0x95,2, 0x81,2, 0xc0,0xc0
};

// HID words are little-endian on arm64e. Controller words are big-endian.
struct Report {
    uint8_t id, flags;
    uint16_t x, y, pressure;
    int8_t tiltX, tiltY;
};
static_assert(sizeof(Report) == 10);

// UniXNU-tb710fu Tb710fuHid.c absolute pointer. The native stylus moves
// the cursor on hover, but its Tip Switch alone does not click on 26C5035r.
constexpr uint8_t pointerDescriptor[] = {
    0x05,1, 0x09,2, 0xa1,1, 0x09,1, 0xa1,0,
    0x05,9, 0x09,1, 0x15,0, 0x25,1, 0x75,1, 0x95,1, 0x81,2,
    0x75,7, 0x95,1, 0x81,3,
    0x05,1, 0x09,0x30, 0x09,0x31, 0x15,0, 0x26,0xff,0x7f,
    0x75,16, 0x95,2, 0x81,2, 0xc0,0xc0
};

struct Pointer {
    uint8_t bytes[5];

    bool prepare(const Report &r, Pointer &out) const
    {
        if (!(r.flags & tip)) {
            if (!bytes[0]) return false;
            out = *this;
            out.bytes[0] = 0; // lift at the last contact, not a later hover
            return true;
        }
        unsigned x = r.x * 32767u / (width - 1);
        unsigned y = r.y * 32767u / (height - 1);
        out = {{1, uint8_t(x), uint8_t(x >> 8), uint8_t(y), uint8_t(y >> 8)}};
        return memcmp(bytes, out.bytes, sizeof(bytes)) != 0;
    }
};

struct State {
    Report sent{1,0,0,0,0,0,0};
    unsigned missed = 0;

    // A release keeps the last position. Ignore isolated ID and damaged
    // packets during a stroke, but never leave the tip down indefinitely.
    Report next(const uint8_t *p)
    {
        Report up{1,0,sent.x,sent.y,0,0,0};
        if (p && p[0] == 0xff) return up;
        uint8_t sum = 0;
        if (p) for (unsigned i = 0; i < packetSize; ++i) sum += p[i];
        auto be = [](const uint8_t *v) -> unsigned { return v[0] * 256u + v[1]; };
        if (!p || p[0] != 1 || sum || be(p + 1) > height || be(p + 3) > width)
            return sent.flags && ++missed < 5 ? sent : up;
        missed = 0;
        unsigned pressure = be(p + 5);
        if (!pressure && !be(p + 9)) return up;
        auto tilt = [](int v) -> int8_t { return v < -60 ? -60 : v > 60 ? 60 : v; };
        unsigned x = be(p + 3), y = be(p + 1);
        Report r = up;
        r.flags = inRange | (pressure ? tip : 0) | (p[11] & 1 ? barrel : 0) | (p[11] & 2 ? eraser : 0);
        r.x = x < width ? x : width - 1;
        r.y = y < height ? height - 1 - y : 0;
        r.pressure = pressure < maxPressure ? pressure : maxPressure;
        r.tiltX = tilt(int8_t(p[8]));
        r.tiltY = tilt(-int8_t(p[7]));
        return r;
    }
};
} // namespace lapis_pen
