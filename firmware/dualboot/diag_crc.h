// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
static uint32_t crc(const uint8_t *p, unsigned n) {
    uint32_t v = UINT32_MAX;
    while (n--) {
        v ^= *p++;
        for (int i = 0; i < 8; i++) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0);
    }
    return ~v;
}
