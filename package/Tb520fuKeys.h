// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../firmware/overlay/Platforms/Lenovo/tb520fuPkg/Drivers/Tb520fuKeyInputDxe/Tb520fuSpmiKeys.h"

namespace tb520fu_keys {
// Keyboard application with Consumer media keys, adapted from UniXNU-tb710fu
// 4c507c1 Tb710fuHid.c and Tb710fuInputProbe.cpp. One keyboard report plus
// three Consumer bits. Using one interface keeps the key state independent of touch.
constexpr uint8_t descriptor[] = {
    0x05,1, 0x09,6, 0xa1,1,                 // Generic Desktop / Keyboard
    0x05,7, 0x19,0xe0, 0x29,0xe7,           // modifier bits
    0x15,0, 0x25,1, 0x75,1, 0x95,8, 0x81,2,
    0x75,8, 0x95,1, 0x81,1,                 // reserved
    0x19,0, 0x29,0x65, 0x25,0x65, 0x95,6, 0x81,0,
    0x05,0x0c, 0x09,1, 0xa1,2,              // Consumer Control
    0x09,0x30, 0x09,0xea, 0x09,0xe9,        // power, volume down, volume up
    0x25,1, 0x75,1, 0x95,3, 0x81,2,
    0x75,5, 0x95,1, 0x81,3, 0xc0, 0xc0
};

struct Report {
    uint8_t modifiers, reserved, keys[6], consumer;
};
static_assert(sizeof(Report) == 9);

struct State {
    sk_filter filter;
    uint8_t blocked;
    bool tracking, longPress;
    uint64_t pressedAt;
    unsigned lockPhase;

    // Ignore keys held through boot or a failed observer transaction until released.
    void reset()
    {
        *this = {};
        blocked = SK_KEY_POWER | SK_KEY_VOLDOWN | SK_KEY_VOLUP;
    }

    Report sample(uint8_t raw, uint64_t ms)
    {
        if (raw == filter.last) blocked &= raw;
        sk_step(&filter, raw, 0, 0); // macOS repeats held volume usages
        uint8_t down = filter.stable & ~blocked;
        Report r{};
        r.consumer = down & (SK_KEY_VOLDOWN | SK_KEY_VOLUP);
        if (down & SK_KEY_POWER) {
            if (!tracking) {
                tracking = true;
                pressedAt = ms;
            }
            if (ms - pressedAt >= 1500) longPress = true;
            if (longPress) r.consumer |= SK_KEY_POWER;
        } else if (tracking) {
            if (!longPress && !lockPhase) lockPhase = 1;
            tracking = longPress = false;
        }
        // Modifier down, Ctrl+Cmd+Q, Q up, then modifiers up.
        if (lockPhase) r.modifiers = 0x09;
        if (lockPhase == 2) r.keys[0] = 0x14;
        return r;
    }

    void accepted()
    {
        if (lockPhase) lockPhase = (lockPhase + 1) % 4;
    }
};
} // namespace tb520fu_keys
