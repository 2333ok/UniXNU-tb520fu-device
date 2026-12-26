/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Tb520fuAw88461.h"

#include <stdbool.h>

static int amp_write(Tb520fuAmp *amp, uint16_t address, uint16_t value)
{
    if (!amp->bus.write) return -1;
    const int rc = amp->bus.write(amp->bus.context, address, value);
    if (rc) amp->write_errors++;
    else amp->writes++;
    return rc;
}

static int amp_read(Tb520fuAmp *amp, uint16_t address, uint16_t *value)
{
    if (!amp->bus.read || !value) return -1;
    const int rc = amp->bus.read(amp->bus.context, address, value);
    if (rc) amp->read_errors++;
    else amp->reads++;
    return rc;
}

int tb520fu_amp_probe(Tb520fuAmp *amp, const Tb520fuAmpBus *bus, uint8_t address, uint8_t channel,
                      uint32_t identity)
{
    if (!amp || !bus || !bus->read) return -1;
    for (unsigned i = 0; i < sizeof *amp; ++i) ((uint8_t *)amp)[i] = 0;
    amp->bus = *bus;
    amp->address = address;
    amp->channel = channel;
    amp->identity = identity;
    for (uint16_t reg = 0; reg < TB520FU_AMP_PROBE_REGISTERS; ++reg)
        if (amp_read(amp, reg, &amp->probe[reg])) return -1;
    amp->present = amp->probe[0] == 0x2308;
    if (amp->present) return 0;
    return -1;
}

int tb520fu_amp_load(Tb520fuAmp *amp, const Tb520fuAcf *acf, const Tb520fuAcfRecord *record,
                     uint32_t verify_every)
{
    if (!amp || !acf || !record || !record->pairs) return -1;
    if (!amp->present || !amp->bus.write || amp->channel != record->channel) return -1;
    for (uint32_t i = 0; i < record->pairs; ++i) {
        uint16_t address = 0, value = 0;
        if (tb520fu_acf_pair(acf, record, i, &address, &value)) return -1;
        amp->pairs++;
        if (amp_write(amp, address, value)) {
            amp->pair_errors++;
            return -1;
        }
        if (verify_every && amp->bus.read && (i % verify_every) == 0) {
            uint16_t back = 0;
            amp->readback++;
            if (amp_read(amp, address, &back) || back != value) amp->readback_bad++;
        }
    }
    return amp->pair_errors ? -1 : 0;
}

int tb520fu_amp_enable(Tb520fuAmp *amp)
{
    /* 0x2308 SYSST: expect BSTS, CLKS and PLLS, with no clock or protection faults. */
    const uint16_t ready = (1u << 9) | (1u << 4) | 1u;
    const uint16_t fault = (1u << 14) | (1u << 11) | (1u << 5) | (1u << 3) | (1u << 1);
    uint16_t control;
    if (!amp || !amp->present || !amp->pairs || amp->pair_errors) return -1;
    if (amp_read(amp, TB520FU_AMP_REG_STATUS, &amp->status_word) ||
        (amp->status_word & (ready | fault)) != ready ||
        amp_read(amp, TB520FU_AMP_REG_CONTROL, &control)) return -1;
    const uint16_t active = control & (uint16_t)~(TB520FU_AMP_CONTROL_ULS_HMUTE | TB520FU_AMP_CONTROL_HMUTE);
    if (active != control && (amp_write(amp, TB520FU_AMP_REG_CONTROL, active) ||
        amp_read(amp, TB520FU_AMP_REG_CONTROL, &control) || control != active)) return -1;
    amp->output_enabled = 1;
    return 0;
}

int tb520fu_amp_mute(Tb520fuAmp *amp, int mute)
{
    if (!amp || !amp->present || !amp->bus.write) return -1;
    uint16_t control;
    if (amp_read(amp, TB520FU_AMP_REG_CONTROL, &control)) return -1;
    const uint16_t word = (control & (uint16_t)~TB520FU_AMP_CONTROL_HMUTE) |
                          (mute ? TB520FU_AMP_CONTROL_HMUTE : 0u);
    if (word != control && amp_write(amp, TB520FU_AMP_REG_CONTROL, word)) return -1;
    if (amp_read(amp, TB520FU_AMP_REG_CONTROL, &control) || control != word) return -1;
    if (mute) amp->output_enabled = 0;
    return 0;
}
