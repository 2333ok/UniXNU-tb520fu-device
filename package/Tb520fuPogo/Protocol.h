// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-tb710fu@4c507c1 Tb710fuPogo.h and Tb710fuInputProbe.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace lapis_pogo {
static const uint8_t kOwbKeyDict[64] = {
    0xB8, 0x02, 0xD9, 0x57, 0xC6, 0x48, 0xC2, 0x13, 0xD7, 0xA6, 0x30, 0xBF, 0x40, 0xD3, 0x07, 0xCE,
    0xC3, 0xAB, 0xFA, 0x51, 0x62, 0x18, 0xBD, 0x84, 0x7D, 0xCA, 0xE0, 0xCF, 0xF2, 0xAC, 0xBC, 0x12,
    0xF5, 0x14, 0xD0, 0x72, 0xDC, 0x1A, 0x50, 0x00, 0x00, 0x32, 0xD1, 0x7B, 0x33, 0xB6, 0x10, 0xDD,
    0x6A, 0x21, 0xEB, 0x7E, 0x52, 0x5B, 0x3D, 0x9F, 0x85, 0xCB, 0x1F, 0x66, 0x73, 0x96, 0xA1, 0x60,
};


// owb_ppp sums the escaped bytes, excluding delimiters and checksum.
inline size_t encode(const uint8_t *data, size_t length, uint8_t seed, uint8_t *dst, size_t cap)
{
    if (!length || length > 128 || cap < length * 2 + 8) return 0;
    size_t n = 0;
    uint8_t sum = 0;
    auto put = [&](uint8_t b) {
        if (b == 0x7e || b == 0x7d) {
            dst[n++] = 0x7d;
            sum += 0x7d;
            b ^= 0x20;
        }
        dst[n++] = b;
        sum += b;
    };
    dst[n++] = 0x7e;
    dst[n++] = 0x7e;
    dst[n++] = 0xff;
    seed &= 127;
    put(seed);
    for (size_t i = 0; i < length; ++i) put(data[i] ^ kOwbKeyDict[(seed + i) & 63]);
    put(sum);
    dst[n++] = 0x7e;
    return n;
}

struct Decoder {
    bool flag, receiving, escaped;
    unsigned used;
    uint8_t sum, before, raw[130];

    unsigned push(uint8_t b, uint8_t (&payload)[128])
    {
        if (b == 0x7e) {
            unsigned length = 0;
            if (receiving && !escaped && used >= 3 && before == raw[used - 1]) {
                length = used - 2;
                for (unsigned i = 0; i < length; ++i)
                    payload[i] = raw[i + 1] ^ kOwbKeyDict[(raw[0] + i) & 63];
            }
            flag = true;
            receiving = escaped = false;
            sum = used = 0;
            return length;
        }
        if (flag) {
            receiving = b == 0xff;
            flag = false;
        } else if (receiving) {
            if (used == sizeof(raw) || (escaped && b != 0x5d && b != 0x5e)) {
                receiving = false;
                return 0;
            }
            if (!escaped) before = sum;
            sum += b;
            if (escaped) {
                b ^= 0x20;
                escaped = false;
            } else if (b == 0x7d) {
                escaped = true;
                return 0;
            }
            raw[used++] = b;
        }
        return 0;
    }
};

struct Mouse { uint8_t buttons; int8_t x, y, wheel; };

struct Pad {
    int8_t trackId;
    bool touchHavePrev;
    int32_t touchPrevX;
    int32_t touchPrevY;
    int32_t accX;
    int32_t accY;
    bool scrollValid;
    int32_t scrollPrevY;
    int32_t accScrollY;
    uint8_t btnCommitted;
    bool physClickIsRight;
    uint8_t prevActiveCount;
    uint8_t tapMaxFingers;
    bool tapMoved;
    bool tapPhysClicked;
    int32_t tapStartX;
    int32_t tapStartY;
    uint64_t tapStartNs;
    uint8_t tapPendingBtn;
    uint64_t tapReleaseNs;

    Mouse update(const uint8_t *pay, uint64_t now)
    {
        const uint8_t rawButtons = pay[2] & 3;
        const unsigned fingers = (pay[1] - 1u) / 5;
        int8_t actId[4];
        int32_t actX[4], actY[4];
        unsigned activeCount = 0u;
        for (unsigned f = 0u; f < fingers; ++f) {
            const size_t off = 3u + 5u * f;
            if ((pay[off] & 0x01u) != 0u) {
                actId[activeCount] = (int8_t)((pay[off] >> 4) & 0x0Fu);
                actX[activeCount] = (int32_t)(pay[off + 1u] | (pay[off + 2u] << 8));
                actY[activeCount] = (int32_t)(pay[off + 3u] | (pay[off + 4u] << 8));
                ++activeCount;
            }
        }
        // Preserve single-frame releases even if no further packets follow.
        if (rawButtons != btnCommitted) {
            physClickIsRight = rawButtons == 1 && activeCount >= 2;
            btnCommitted = rawButtons;
        }
        uint8_t outButtons = btnCommitted;
        if (outButtons == 1u && physClickIsRight) outButtons = 2u;
        if (outButtons != 0u) {
            tapPendingBtn = 0u;
            tapReleaseNs = 0u;
        }
        auto abs32 = [](int32_t v) { return v < 0 ? -v : v; };
        if (activeCount > 0u && prevActiveCount == 0u) {
            tapStartNs = now;
            tapMaxFingers = (uint8_t)activeCount;
            tapStartX = actX[0];
            tapStartY = actY[0];
            tapMoved = false;
            tapPhysClicked = (rawButtons != 0u);
        } else if (activeCount > 0u) {
            if (activeCount > tapMaxFingers) tapMaxFingers = (uint8_t)activeCount;
            if (rawButtons != 0u) tapPhysClicked = true;
            if ((abs32(actX[0] - tapStartX) > 95 || abs32(actY[0] - tapStartY) > 95))
                tapMoved = true;
        } else if (activeCount == 0u && prevActiveCount > 0u) {
            const uint64_t ms = (now >= tapStartNs) ? ((now - tapStartNs) / 1000000ull) : 999ull;
            if (!tapMoved && !tapPhysClicked && outButtons == 0u && ms >= 12ull && ms <= 260ull) {
                if (tapMaxFingers == 1u || tapMaxFingers == 2u) {
                    tapPendingBtn = tapMaxFingers;
                    tapReleaseNs = now + 20000000ull;
                }
            }
        }
        prevActiveCount = (uint8_t)activeCount;

        int8_t dx = 0, dy = 0, wheel = 0;
        auto clamp8 = [](int32_t v) -> int8_t { return v > 127 ? 127 : (v < -127 ? -127 : (int8_t)v); };
        if (activeCount == 1u) {
            scrollValid = false;
            accScrollY = 0;
            if (touchHavePrev && trackId == actId[0]) {
                const int32_t rdx = actX[0] - touchPrevX;
                const int32_t rdy = actY[0] - touchPrevY;
                if (abs32(rdx) <= 450 && abs32(rdy) <= 450) {
                    const int32_t sx = accX + rdx * 2;
                    const int32_t sy = accY + rdy * 2;
                    const int32_t ox = sx / 3;
                    const int32_t oy = sy / 3;
                    accX = sx - ox * 3;
                    accY = sy - oy * 3;
                    dx = clamp8(ox);
                    dy = clamp8(oy);
                } else {
                    accX = accY = 0;
                }
            } else {
                accX = accY = 0;
            }
            trackId = actId[0];
            touchPrevX = actX[0];
            touchPrevY = actY[0];
            touchHavePrev = true;
        } else if (activeCount >= 2u) {
            touchHavePrev = false;
            accX = accY = 0;
            const int32_t midY = (actY[0] + actY[1]) / 2;
            if (scrollValid) {
                const int32_t dsy = midY - scrollPrevY;
                if (abs32(dsy) <= 450) {
                    accScrollY += dsy;
                    int32_t ticks = 0;
                    while (accScrollY >= 28) { --ticks; accScrollY -= 28; }
                    while (accScrollY <= -28) { ++ticks; accScrollY += 28; }
                    if (ticks != 0) { tapMoved = true; wheel = clamp8(ticks); }
                }
            } else {
                accScrollY = 0;
            }
            scrollPrevY = midY;
            scrollValid = true;
        } else {
            touchHavePrev = false;
            trackId = -1;
            accX = accY = 0;
            scrollValid = false;
            accScrollY = 0;
        }
        const uint8_t finalBtn = outButtons ? outButtons : tapPendingBtn;
        return {finalBtn, dx, dy, wheel};
    }
};

struct Keyboard {
    uint8_t modifiers, keys[6];
    uint16_t media[2];
    bool fn, disabled;

    void update(const uint8_t *p, unsigned n)
    {
        if (p[0] == 0x11) {
            modifiers = p[2];
            // Lapis supplies the reserved byte in the eight-byte boot report.
            memcpy(keys, p + (n == 10 ? 4 : 3), sizeof(keys));
            return;
        }
        const uint16_t a = p[2] | (p[3] << 8);
        const uint16_t b = n == 6 ? p[4] | (p[5] << 8) : 0;
        auto pressed = [&](unsigned u) {
            return (a == u || b == u) && media[0] != u && media[1] != u;
        };
        if (pressed(0x398)) fn = !fn;
        if (pressed(0x392)) disabled = !disabled;
        media[0] = a;
        media[1] = b;
    }

    void report(uint8_t (&rep)[9]) const
    {
        memset(rep, 0, sizeof(rep));
        rep[0] = modifiers;
        memcpy(rep + 2, keys, 6);
        if (fn) {
            for (unsigned i = 2; i < 8; ++i)
                if (rep[i] == 0x46) rep[i] = 0x40; // Print Screen becomes F7
        }
        auto add = [&](uint8_t key) {
            for (unsigned i = 2; i < 8; ++i)
                if (!rep[i]) { rep[i] = key; break; }
        };
        for (auto u : media) {
            if (fn) {
                constexpr unsigned row[] = {0xe2,0xea,0xe9,0x391,0x70,0x6f,0,0x394,0x395};
                for (unsigned i = 0; i < 9; ++i)
                    if (u && row[i] == u) add(0x3a + i);
            } else if (u == 0xe2) rep[8] |= 1;
            else if (u == 0xea) rep[8] |= 2;
            else if (u == 0xe9) rep[8] |= 4;
            else if (u == 0x70) rep[8] |= 8;
            else if (u == 0x6f) rep[8] |= 16;
            else if (u == 0x393) { rep[0] |= 8; add(0x2c); }
            else if (u == 0x38e) { rep[0] |= 9; add(0x14); }
        }
    }
};
} // namespace lapis_pogo
