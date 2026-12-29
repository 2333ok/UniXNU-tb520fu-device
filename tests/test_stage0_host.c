// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../firmware/dualboot/stage0_meta.h"

int main(void) {
    struct lapis_stage0_in in = {
        .can_run = 1,
        .have_android = 1,
        .have_uefi = 1,
        .boot_mode = STAGE0_MODE_NORMAL,
        .keys = 0,
        .flags = 0,
    };

    // Normal boot, no keys -> Android.
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);

    // Volume Up only -> UEFI.
    in.keys = LAPIS_KEY_VOL_UP;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);

    // Volume Up + Power -> UEFI (user may still be holding power on wake).
    in.keys = LAPIS_KEY_VOL_UP | LAPIS_KEY_POWER;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);

    // Volume Down only -> UEFI (either single volume key after ABL splash enters UEFI).
    in.keys = LAPIS_KEY_VOL_DOWN;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);
    // Both Volume keys together -> Android.
    in.keys = LAPIS_KEY_VOL_UP | LAPIS_KEY_VOL_DOWN;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);

    // Charger / recovery / invalid FDT always stays on Android even with VolUp or force_uefi.
    in.keys = LAPIS_KEY_VOL_UP;
    in.flags = LAPIS_STAGE0_FLAG_FORCE_UEFI;
    in.boot_mode = STAGE0_MODE_CHARGER;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);
    in.boot_mode = STAGE0_MODE_RECOVERY;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);
    in.boot_mode = STAGE0_MODE_INVALID;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);

    // Force-UEFI test flag works on normal boot with no key held.
    in.boot_mode = STAGE0_MODE_NORMAL;
    in.keys = 0;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);

    // Unsafe exception level or MMU on -> Android.
    in.can_run = 0;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);

    // Standalone (no Android) -> UEFI; no UEFI -> Android.
    in.can_run = 1;
    in.flags = 0;
    in.have_android = 0;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);
    in.have_android = 1;
    in.have_uefi = 0;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);

    // lapis_normal_args checks (no .rodata).
    const stage0_u8 ok1[] = "console=ttyMSM0 androidboot.mode=normal quiet";
    const stage0_u8 ok2[] = "console=ttyMSM0 quiet";
    const stage0_u8 bad1[] = "androidboot.mode=ffbm-01";
    const stage0_u8 bad2[] = "androidboot.mode=normal androidboot.mode=normal";
    assert(lapis_normal_args(ok1, sizeof(ok1) - 1) == 1);
    assert(lapis_normal_args(ok2, sizeof(ok2) - 1) == 1);
    assert(lapis_normal_args(bad1, sizeof(bad1) - 1) == 0);
    assert(lapis_normal_args(bad2, sizeof(bad2) - 1) == 0);

    puts("TB520FU Stage 0 decision and FDT mode checks PASS");
    return 0;
}
