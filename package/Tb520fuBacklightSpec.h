/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * Dual KTZ8866 backlight specification for Lenovo TB520FU (lapis).
 * Every bus address, slave address, GPIO, register write, and HBM value comes
 * directly from live HA2437CC ZUI_18.5.10.037_ST_260929 device tree:
 *   - ktz8866-0@11 on QUP1_SE6 (0x00a98000): backlight + LCD bias (enp/enn)
 *   - ktz8866-1@11 on QUP1_SE7 (0x00a9c000): backlight only
 *
 * IMPORTANT: GPIO 72 (enp) and GPIO 73 (enn) are LCD bias power enables on
 * ktz8866-0. Audio/peripheral drivers MUST NOT modify them.
 * This header intentionally contains zero SY7758 code and zero audio coupling.
 */
#ifndef TB520FU_BACKLIGHT_SPEC_H
#define TB520FU_BACKLIGHT_SPEC_H

#include <stdint.h>

enum {
    TB520FU_KTZ8866_I2C_ADDR     = 0x11u,
    TB520FU_KTZ8866_BUS0_BASE    = 0x00A98000u, /* QUP1_SE6 */
    TB520FU_KTZ8866_BUS1_BASE    = 0x00A9C000u, /* QUP1_SE7 */

    TB520FU_KTZ8866_GPIO_HWEN    = 82u,         /* 0x52, shared */
    TB520FU_KTZ8866_GPIO_ENP     = 72u,         /* 0x48, LCD bias + */
    TB520FU_KTZ8866_GPIO_ENN     = 73u,         /* 0x49, LCD bias - */

    TB520FU_KTZ8866_REG_LSB      = 0x04u,       /* bits [2:0] */
    TB520FU_KTZ8866_REG_MSB      = 0x05u,       /* bits [10:3] */
    TB520FU_KTZ8866_REG_BL_EN    = 0x08u,       /* 0x7f on, 0x00 off */
    TB520FU_KTZ8866_REG_CURRENT  = 0x15u,       /* normal 0x9d; HBM 0x9d/0xcd/0xed */

    TB520FU_KTZ8866_BL_EN_ON     = 0x7Fu,
    TB520FU_KTZ8866_BL_EN_OFF    = 0x00u,
    TB520FU_KTZ8866_DAC_MAX      = 2047u,
};

typedef struct {
    uint8_t reg;
    uint8_t val;
} Tb520fuKtzRegWrite;

/* Exact live.dts init-cmds sequence for ktz8866-0@11 (after hwen=1, 150 us). */
static const Tb520fuKtzRegWrite kTb520fuKtz0InitSeq[] = {
    {0x0Cu, 0x2Eu},
    {0x0Du, 0x24u},
    {0x0Eu, 0x24u},
    {0x09u, 0x9Fu},
    {0x03u, 0xC5u},
    {0x02u, 0xFBu},
    {0x14u, 0x88u},
    {0x11u, 0x37u},
    {0x15u, 0x9Du},
    {0x08u, 0x7Fu},
};

/* Exact live.dts init-cmds sequence for ktz8866-1@11. */
static const Tb520fuKtzRegWrite kTb520fuKtz1InitSeq[] = {
    {0x03u, 0xC5u},
    {0x02u, 0xFBu},
    {0x14u, 0x88u},
    {0x11u, 0x37u},
    {0x15u, 0x9Du},
    {0x08u, 0x7Fu},
};

static const uint8_t kTb520fuKtzHbmLevels[3] = {0x9Du, 0xCDu, 0xEDu};

/* Encode 11-bit KTZ8866 brightness (clamped to [0, 2047]). */
static inline void tb520fu_ktz8866_encode_level(uint32_t level, uint8_t *out_lsb, uint8_t *out_msb)
{
    if (level > TB520FU_KTZ8866_DAC_MAX)
        level = TB520FU_KTZ8866_DAC_MAX;
    *out_lsb = (uint8_t)(level & 0x07u);
    *out_msb = (uint8_t)((level >> 3) & 0xFFu);
}

static inline uint32_t tb520fu_ktz8866_decode_level(uint8_t lsb, uint8_t msb)
{
    return ((uint32_t)msb << 3) | (uint32_t)(lsb & 0x07u);
}

#endif /* TB520FU_BACKLIGHT_SPEC_H */
