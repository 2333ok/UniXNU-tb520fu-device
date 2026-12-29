// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pre-MMU decision only. The caller must supply a bounded FDT, a confirmed
// normal boot reason from ABL and a debounced key sample. No PMIC access.
#include "stage0_fdt.h"

enum { ANDROID = 0, MENU = 1, STOP = 2 };
enum { VOLUME_UP = 1, VOLUME_DOWN = 2 };

unsigned lapis_select(const unsigned char *fdt, unsigned available,
                      unsigned normal_boot, unsigned keys, unsigned android_ready,
                      unsigned uefi_ready)
{
    static const char charge[] = "androidboot.mode=charger androidboot.mode=charging";
    static const char recovery[] = "androidboot.mode=recovery androidboot.force_normal_boot=0";
    if (android_ready != 1)
        return STOP;
    if (uefi_ready != 1 || normal_boot != 1 || keys != VOLUME_UP)
        return ANDROID;
    unsigned mode = stage0_fdt_bootmode(fdt, available, charge, sizeof(charge),
                                       recovery, sizeof(recovery));
    return mode == STAGE0_MODE_NORMAL ? MENU : ANDROID;
}
