/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* TB710FU Lenovo-signed gen70900_zap.mbn layout and SHA-256 verification facts.
 *
 * Provenance:
 *   - Reserved carveout: TB710FU adt-input.dts (/reserved-memory/gpu_microcode_region@9b09a000)
 *   - ELF segments & SHA-256: TB710FU local stock gen70900_zap.mbn (12,088 B, Lenovo-signed)
 */
#pragma once
#include <stdint.h>

#define TB_ZAP_IMAGE_BYTES      UINT64_C(0x2f38)      /* 12,088 B */
#define TB_ZAP_PHYSICAL_BASE    UINT64_C(0x9b09a000)
#define TB_ZAP_PHYSICAL_BYTES   UINT64_C(0x2000)      /* 8 KiB */
#define TB_ZAP_ELF_HEADER_BYTES UINT64_C(0x94)
#define TB_ZAP_HASH_OFFSET      UINT64_C(0x2000)
#define TB_ZAP_HASH_BYTES       UINT64_C(0xf38)
#define TB_ZAP_METADATA_BYTES   UINT64_C(0xfcc)       /* 0x94 + 0xf38 */
#define TB_ZAP_LOAD_OFFSET      UINT64_C(0x1000)
#define TB_ZAP_LOAD_FILE_BYTES  UINT64_C(0x430)
#define TB_ZAP_LOAD_MEMORY_BYTES UINT64_C(0x430)
#define TB_ZAP_RELOCATED_BYTES  UINT64_C(0x1000)

/* HA2437CC TB520FU stock Lenovo-signed gen70900_zap.mbn (12,088 B, ELF segments verified identical). */
static const uint8_t tb710fu_a750_zap_sha256[32] = {
    0x98, 0x24, 0x35, 0x8c, 0x31, 0x91, 0x19, 0x7d,
    0x50, 0x7a, 0xfc, 0xee, 0x2e, 0x54, 0x6e, 0x40,
    0xfd, 0xe1, 0xe9, 0x0d, 0x9a, 0x57, 0x51, 0x63,
    0x81, 0x70, 0x56, 0xf8, 0x62, 0xea, 0x03, 0x58,
};
