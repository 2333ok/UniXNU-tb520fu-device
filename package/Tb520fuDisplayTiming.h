/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * Verified Tianma NT36532 dual-DSI timing and EDID 1.4 builder for Lenovo
 * TB520FU (lapis, HA2437CC, ZUI_18.5.10.037_ST_260929 live.dts timing@0).
 *
 * Single-DSI half width = 0x5c0 (1472); full dual-DSI width = 2944.
 * Height = 0x730 (1840).
 * Per-DSI porch: hfp=139, hpw=16, hbp=64 -> full hblank=438, htotal=3382.
 * Vertical porch: vfp=26, vpw=2, vbp=182 -> vblank=210, vtotal=2050.
 */
#ifndef TB520FU_DISPLAY_TIMING_H
#define TB520FU_DISPLAY_TIMING_H

#include <stdint.h>
#include <string.h>

enum {
    TB520FU_PANEL_HALF_WIDTH  = 1472u,
    TB520FU_PANEL_WIDTH       = 2944u,
    TB520FU_PANEL_HEIGHT      = 1840u,
    TB520FU_PANEL_HFP_HALF    = 139u,
    TB520FU_PANEL_HPW_HALF    = 16u,
    TB520FU_PANEL_HBP_HALF    = 64u,
    TB520FU_PANEL_HFP         = TB520FU_PANEL_HFP_HALF * 2u,
    TB520FU_PANEL_HPW         = TB520FU_PANEL_HPW_HALF * 2u,
    TB520FU_PANEL_HBP         = TB520FU_PANEL_HBP_HALF * 2u,
    TB520FU_PANEL_HBLANK      = TB520FU_PANEL_HFP + TB520FU_PANEL_HPW + TB520FU_PANEL_HBP,
    TB520FU_PANEL_HTOTAL      = TB520FU_PANEL_WIDTH + TB520FU_PANEL_HBLANK,
    TB520FU_PANEL_VFP         = 26u,
    TB520FU_PANEL_VPW         = 2u,
    TB520FU_PANEL_VBP         = 182u,
    TB520FU_PANEL_VBLANK      = TB520FU_PANEL_VFP + TB520FU_PANEL_VPW + TB520FU_PANEL_VBP,
    TB520FU_PANEL_VTOTAL      = TB520FU_PANEL_HEIGHT + TB520FU_PANEL_VBLANK,
    /* 12.7-inch 16:10 panel: ~273 x 171 mm. */
    TB520FU_PANEL_WIDTH_MM    = 273u,
    TB520FU_PANEL_HEIGHT_MM   = 171u,
    TB520FU_PANEL_WIDTH_CM    = 27u,
    TB520FU_PANEL_HEIGHT_CM   = 17u,
    TB520FU_PANEL_BL_MAX      = 2047u,
};

/* Pixel clock in 10 kHz units (EDID 1.4 base DTD encoding).
 * 60 Hz: 3382 * 2050 * 60 / 10000 = 41599 (415.99 MHz <= 655.35 MHz max). */
static inline uint32_t tb520fu_panel_pixel_clock_10khz(uint32_t hz)
{
    uint64_t total_px_hz = (uint64_t)TB520FU_PANEL_HTOTAL * (uint64_t)TB520FU_PANEL_VTOTAL * hz;
    return (uint32_t)((total_px_hz + 5000u) / 10000u);
}

static inline void tb520fu_build_edid_60hz(uint8_t out[128])
{
    memset(out, 0, 128);
    /* Header */
    out[0] = 0x00; out[1] = 0xFF; out[2] = 0xFF; out[3] = 0xFF;
    out[4] = 0xFF; out[5] = 0xFF; out[6] = 0xFF; out[7] = 0x00;
    /* Manufacturer "LEN" (0x30AE), product 0x0520 */
    out[8] = 0x30; out[9] = 0xAE;
    out[10] = 0x20; out[11] = 0x05;
    out[16] = 0x01; out[17] = 0x24; /* week 1, 2026 */
    out[18] = 0x01; out[19] = 0x04; /* EDID 1.4 */
    out[20] = 0xA5;                 /* digital, 8 bpc, DisplayPort */
    out[21] = (uint8_t)TB520FU_PANEL_WIDTH_CM;
    out[22] = (uint8_t)TB520FU_PANEL_HEIGHT_CM;
    out[23] = 120;                  /* gamma 2.2 */
    out[24] = 0x06;                 /* RGB 4:4:4, sRGB default, preferred timing */
    /* Standard sRGB chromaticity */
    out[25] = 0xEE; out[26] = 0x91; out[27] = 0xA3; out[28] = 0x54; out[29] = 0x4C;
    out[30] = 0x99; out[31] = 0x26; out[32] = 0x0F; out[33] = 0x50; out[34] = 0x54;
    for (unsigned i = 38; i < 54; i += 2) {
        out[i] = 0x01;
        out[i + 1] = 0x01;
    }

    /* Detailed Timing Descriptor 1: 2944x1840 @ 60 Hz */
    uint32_t clk = tb520fu_panel_pixel_clock_10khz(60u);
    out[54] = (uint8_t)(clk & 0xFFu);
    out[55] = (uint8_t)((clk >> 8) & 0xFFu);
    out[56] = (uint8_t)(TB520FU_PANEL_WIDTH & 0xFFu);
    out[57] = (uint8_t)(TB520FU_PANEL_HBLANK & 0xFFu);
    out[58] = (uint8_t)(((TB520FU_PANEL_WIDTH >> 4) & 0xF0u) | ((TB520FU_PANEL_HBLANK >> 8) & 0x0Fu));
    out[59] = (uint8_t)(TB520FU_PANEL_HEIGHT & 0xFFu);
    out[60] = (uint8_t)(TB520FU_PANEL_VBLANK & 0xFFu);
    out[61] = (uint8_t)(((TB520FU_PANEL_HEIGHT >> 4) & 0xF0u) | ((TB520FU_PANEL_VBLANK >> 8) & 0x0Fu));
    out[62] = (uint8_t)(TB520FU_PANEL_HFP & 0xFFu);
    out[63] = (uint8_t)(TB520FU_PANEL_HPW & 0xFFu);
    out[64] = (uint8_t)(((TB520FU_PANEL_VFP & 0x0Fu) << 4) | (TB520FU_PANEL_VPW & 0x0Fu));
    out[65] = (uint8_t)((((TB520FU_PANEL_HFP >> 8) & 0x03u) << 6) |
                        (((TB520FU_PANEL_HPW >> 8) & 0x03u) << 4) |
                        (((TB520FU_PANEL_VFP >> 4) & 0x03u) << 2) |
                        ((TB520FU_PANEL_VPW >> 4) & 0x03u));
    out[66] = (uint8_t)(TB520FU_PANEL_WIDTH_MM & 0xFFu);
    out[67] = (uint8_t)(TB520FU_PANEL_HEIGHT_MM & 0xFFu);
    out[68] = (uint8_t)(((TB520FU_PANEL_WIDTH_MM >> 4) & 0xF0u) | ((TB520FU_PANEL_HEIGHT_MM >> 8) & 0x0Fu));
    out[71] = 0x1E; /* digital separate, +vsync, +hsync */

    /* Monitor name descriptor */
    out[75] = 0xFC;
    static const char name[13] = "TB520FU\n     ";
    memcpy(out + 77, name, sizeof(name));

    /* Checksum */
    uint32_t sum = 0;
    for (unsigned i = 0; i < 127; ++i) sum += out[i];
    out[127] = (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);
}

#endif /* TB520FU_DISPLAY_TIMING_H */
