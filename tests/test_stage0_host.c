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
        .sdam_ready = 1,
        .oneshot_android = 0,
        .boot_mode = STAGE0_MODE_NORMAL,
        .keys = 0,
        .flags = 0,
    };

    // Key-trigger mode (flags=0): normal boot, no keys -> Android.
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

    // Default-menu mode (FLAG_DEFAULT_MENU):
    in.flags = LAPIS_STAGE0_FLAG_DEFAULT_MENU;
    in.keys = 0;
    in.sdam_ready = 1;
    in.oneshot_android = 0;
    // Normal boot with SDAM2 ready -> UEFI graphical boot menu.
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);
    // One-shot Android token consumed from SDAM2 -> Android (no loop).
    in.oneshot_android = 1;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);
    // Fail-safe: if SDAM2 is unavailable, do NOT default to UEFI (prevents reboot loop).
    in.oneshot_android = 0;
    in.sdam_ready = 0;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_ANDROID);
    in.keys = LAPIS_KEY_VOL_DOWN;
    assert(lapis_stage0_decide(&in) == LAPIS_STAGE0_DEST_UEFI);

    // Charger / recovery / invalid FDT always stays on Android even with default_menu or force_uefi.
    in.sdam_ready = 1;
    in.oneshot_android = 0;
    in.keys = LAPIS_KEY_VOL_UP;
    in.flags = LAPIS_STAGE0_FLAG_FORCE_UEFI | LAPIS_STAGE0_FLAG_DEFAULT_MENU;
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

    // Android 14 bootconfig parsing checks (trailer magic + checksum + modes).
    // Note: TB520FU sets androidboot.force_normal_boot = "0" even on normal Android boots!
    {
        const char *bc_rec = "androidboot.hardware = \"qcom\"\nandroidboot.mode = \"recovery\"\n";
        const char *bc_chg = "androidboot.mode = \"charger\"\n";
        const char *bc_nor = "androidboot.force_normal_boot = \"0\"\nandroidboot.mode = \"normal\"\n";
        const char *cases[3] = { bc_rec, bc_chg, bc_nor };
        const unsigned expect[3] = { STAGE0_MODE_RECOVERY, STAGE0_MODE_CHARGER, STAGE0_MODE_NORMAL };
        for (int c = 0; c < 3; ++c) {
            unsigned sz = (unsigned)strlen(cases[c]);
            stage0_u8 buf[256];
            memset(buf, 0xAA, sizeof(buf));
            memcpy(buf + 32, cases[c], sz);
            unsigned sum = 0;
            for (unsigned i = 0; i < sz; ++i) sum += (stage0_u8)cases[c][i];
            unsigned off = 32 + sz;
            buf[off + 0] = (stage0_u8)(sz & 0xff);
            buf[off + 1] = (stage0_u8)((sz >> 8) & 0xff);
            buf[off + 2] = (stage0_u8)((sz >> 16) & 0xff);
            buf[off + 3] = (stage0_u8)((sz >> 24) & 0xff);
            buf[off + 4] = (stage0_u8)(sum & 0xff);
            buf[off + 5] = (stage0_u8)((sum >> 8) & 0xff);
            buf[off + 6] = (stage0_u8)((sum >> 16) & 0xff);
            buf[off + 7] = (stage0_u8)((sum >> 24) & 0xff);
            memcpy(buf + off + 8, "#BOOTCONFIG\n", 12);
            assert(stage0_initrd_bootconfig_mode(buf, off + 20) == expect[c]);
            // Corrupt checksum -> falls back to NORMAL.
            buf[off + 4] ^= 1u;
            assert(stage0_initrd_bootconfig_mode(buf, off + 20) == STAGE0_MODE_NORMAL);
        }
    }

    puts("TB520FU Stage 0 decision and FDT mode checks PASS");
    return 0;
}
