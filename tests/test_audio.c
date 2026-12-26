// SPDX-License-Identifier: BSD-2-Clause-Patent
// Supply the local vendor/firmware/aw882xx_acf.bin. No device I/O.
#include "../package/Tb520fuAudio/Tb520fuAw88461.h"
#include "../package/Tb520fuAudio/Tb520fuAudioAbi.h"
#include <assert.h>
#include <stdio.h>

static int write_reg(void *p, uint16_t reg, uint16_t value)
{
    assert(reg < 256);
    ((uint16_t *)p)[reg] = value;
    return 0;
}

static int read_reg(void *p, uint16_t reg, uint16_t *value)
{
    assert(reg < 256);
    *value = ((uint16_t *)p)[reg];
    return 0;
}

int main(int argc, char **argv)
{
    uint8_t bytes[5216];
    Tb520fuAcf acf;
    assert(argc == 2);
    FILE *fp = fopen(argv[1], "rb");
    assert(fp && fread(bytes, 1, sizeof bytes, fp) == sizeof bytes && fgetc(fp) == EOF);
    fclose(fp);
    assert(tb520fu_acf_open(&acf, bytes, sizeof bytes - 1, NULL, 0));
    assert(!tb520fu_acf_open(&acf, bytes, sizeof bytes, NULL, 0));
    for (unsigned i = 0; i < 6; ++i) {
        const Tb520fuAcfRecord *r = tb520fu_acf_find(&acf, i, 0);
        assert(r && r->pairs == 75);
        uint16_t regs[256] = {0x2308};
        Tb520fuAmpBus bus = {write_reg, read_reg, regs};
        Tb520fuAmp amp;
        regs[0] = 0x1234;
        assert(tb520fu_amp_probe(&amp, &bus, 0x34, i, r->identity));
        assert(tb520fu_amp_load(&amp, &acf, r, 8) && !amp.writes);
        regs[0] = 0x2308;
        assert(!tb520fu_amp_probe(&amp, &bus, 0x34, i, r->identity));
        assert(!tb520fu_amp_load(&amp, &acf, r, 8));
        assert(regs[7] == 0x5000 + 0x111 * i && regs[4] == 0xf240);
        assert(tb520fu_amp_enable(&amp));
        regs[1] = 0x213;
        assert(tb520fu_amp_enable(&amp) && regs[4] == 0xf240);
        regs[1] = 0x211;
        assert(!tb520fu_amp_enable(&amp) && regs[4] == 0x7240);
        assert(!tb520fu_amp_mute(&amp, 1) && regs[4] == 0x7340);
        assert(!amp.output_enabled);
        assert(!tb520fu_amp_enable(&amp) && regs[4] == 0x7240);
    }
    int16_t samples[] = {-32768, 32767, 0};
    tb520fu_audio_apply_gain(samples, 3, -24);
    assert(samples[0] == -2067 && samples[1] == 2067 && !samples[2]);
    return 0;
}
