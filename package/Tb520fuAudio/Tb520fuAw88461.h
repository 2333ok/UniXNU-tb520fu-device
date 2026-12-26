/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Six AW88461 parts on QUP1 SE6 and SE7, addresses 0x34..0x36 on each.
 * Amplifiers.cpp binds each bus and address to one ACF channel in the
 * secondary TDM frame. The bus callbacks use 8-bit registers and 16-bit data.
 *
 * Register semantics used here, and where they come from:
 *  - the init sequence is the stock ACF profile, starting with interrupt mask 0x03 = 0xffff.
 *  - the 0x2308 register definitions put startup mute (ULS_HMUTE) and runtime mute (HMUTE)
 *    in SYSCTRL at 0x04. Release startup mute once the playback clock and boost are stable.
 *  - all four probe reads must succeed and register zero must identify 0x2308. */
#ifndef TB520FU_AW88461_H
#define TB520FU_AW88461_H

#include <stdint.h>

#include "Tb520fuAcf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TB520FU_AMP_COUNT 6u
#define TB520FU_AMP_PROBE_REGISTERS 4u
#define TB520FU_AMP_REG_STATUS 0x0001u
#define TB520FU_AMP_REG_CONTROL 0x0004u
#define TB520FU_AMP_CONTROL_HMUTE (1u << 8)
#define TB520FU_AMP_CONTROL_ULS_HMUTE (1u << 15)

typedef struct {
    /* 16-bit register address, 16-bit value: returns 0 on success. */
    int (*write)(void *context, uint16_t address, uint16_t value);
    int (*read)(void *context, uint16_t address, uint16_t *value);
    void *context;
} Tb520fuAmpBus;

typedef struct {
    uint8_t address;
    uint8_t channel;
    uint8_t present;
    uint8_t output_enabled;
    uint16_t status_word;
    uint16_t probe[TB520FU_AMP_PROBE_REGISTERS];
    uint32_t identity;         /* the ACF profile's identity word */
    uint32_t reads, read_errors;
    uint32_t writes, write_errors;
    uint32_t pairs, pair_errors;
    uint32_t readback, readback_bad;
    Tb520fuAmpBus bus;         /* copied by the probe; load/mute use it */
} Tb520fuAmp;

/* Reads the identity registers of one part. Returns 0 when the part answered (amp->present set),
 * -1 when it did not; the raw reads stay in amp->probe either way. */
int tb520fu_amp_probe(Tb520fuAmp *amp, const Tb520fuAmpBus *bus, uint8_t address, uint8_t channel,
                      uint32_t identity);

/* Replays the profile's register pairs in order. verify_every > 0 reads back every N-th written
 * pair and counts differences. Returns 0 when every write was accepted, -1 otherwise. */
int tb520fu_amp_load(Tb520fuAmp *amp, const Tb520fuAcf *acf, const Tb520fuAcfRecord *record,
                     uint32_t verify_every);

/* Clears the startup mute once SYSST reports a stable playback path. */
int tb520fu_amp_enable(Tb520fuAmp *amp);

/* Updates HMUTE without changing SYSCTRL's other fields. */
int tb520fu_amp_mute(Tb520fuAmp *amp, int mute);

#ifdef __cplusplus
}
#endif
#endif
