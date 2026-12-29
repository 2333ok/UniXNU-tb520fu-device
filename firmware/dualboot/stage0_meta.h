/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * TB520FU (lapis, SM8650) Stage 0 pre-OS boot router metadata and decision logic.
 * Pure read-only SPMI v7 observer channel + FDT /chosen/bootargs classification.
 * Shared between freestanding AArch64 stage0.c and host ASan/UBSan tests.
 */
#ifndef LAPIS_STAGE0_META_H
#define LAPIS_STAGE0_META_H

#include "stage0_fdt.h"

typedef unsigned short     stage0_u16;
typedef unsigned int       stage0_u32;
typedef unsigned long long stage0_u64;

#define LAPIS_STAGE0_MAGIC        "LAPIS-STAGE0-V1\0"
#define LAPIS_STAGE0_META_BYTES   272u
#define LAPIS_STAGE0_BOOTARG_CAP  64u
#define LAPIS_STAGE0_STACK_BYTES  8192u

/* Verified HA2437CC SPMI v7 & physical key constants (Tb520fuSpmiKeys.h). */
#define LAPIS_SPMI_CORE_DEFAULT   0x0C400000ULL
#define LAPIS_SPMI_CNFG_DEFAULT   0x0C42D000ULL
#define LAPIS_SPMI_OBSV_DEFAULT   0x0C440000ULL
#define LAPIS_PON_PPID_DEFAULT    0x013u
#define LAPIS_GPIO6_PPID_DEFAULT  0x18Du
#define LAPIS_PON_PWR_BIT         0x80u
#define LAPIS_PON_VOLDOWN_BIT     0x40u
#define LAPIS_GPIO6_VOLUP_BIT     0x01u  /* active low */

#define LAPIS_KEY_POWER           (1u << 0)
#define LAPIS_KEY_VOL_UP          (1u << 1)
#define LAPIS_KEY_VOL_DOWN        (1u << 2)
#define LAPIS_KEY_VOL_MASK        (LAPIS_KEY_VOL_UP | LAPIS_KEY_VOL_DOWN)

/* Test-only flag for unattended lossless verification of the Stage 0 -> UEFI path. */
#define LAPIS_STAGE0_FLAG_FORCE_UEFI  (1u << 0)

#define LAPIS_STAGE0_DEST_ANDROID 0
#define LAPIS_STAGE0_DEST_UEFI    1

struct lapis_stage0_meta {
	stage0_u8  magic[16];          /* +0   "LAPIS-STAGE0-V1\0" */
	stage0_u64 stage0_offset;      /* +16  byte offset of _start from arm64 Image base */
	stage0_u32 orig_code1;         /* +24  original Android kernel code1 (b primary_entry) */
	stage0_u32 have_android;       /* +28  1 if Android kernel precedes Stage 0 */
	stage0_u64 uefi_offset;        /* +32  byte offset of BootShim+UEFI from Image base */
	stage0_u64 uefi_size;          /* +40  byte length of BootShim+UEFI (+ optional UNXNFAT1) */
	stage0_u64 orig_image_size;    /* +48  original Android Image header image_size */
	stage0_u64 orig_kernel_size;   /* +56  original Android kernel byte length */
	stage0_u64 spmi_core;          /* +64  0x0C400000 */
	stage0_u64 spmi_cnfg;          /* +72  0x0C42D000 */
	stage0_u64 spmi_obsv;          /* +80  0x0C440000 */
	stage0_u32 flags;              /* +88  0 normal, bit 0 = force UEFI (test-only) */
	stage0_u16 pon_ppid;           /* +92  0x013 */
	stage0_u16 gpio_ppid;          /* +94  0x18D */
	stage0_u8  pon_power_bit;      /* +96  0x80 */
	stage0_u8  pon_vol_down_bit;   /* +97  0x40 */
	stage0_u8  gpio_vol_up_bit;    /* +98  0x01 (active low) */
	stage0_u8  reserved[45];       /* +99..+143 zero */
	char       charger_args[LAPIS_STAGE0_BOOTARG_CAP];  /* +144..+207 */
	char       recovery_args[LAPIS_STAGE0_BOOTARG_CAP]; /* +208..+271 */
};

typedef char lapis_s0_chk_size[(sizeof(struct lapis_stage0_meta) == LAPIS_STAGE0_META_BYTES) ? 1 : -1];
typedef char lapis_s0_chk_off16[(__builtin_offsetof(struct lapis_stage0_meta, stage0_offset) == 16u) ? 1 : -1];
typedef char lapis_s0_chk_off24[(__builtin_offsetof(struct lapis_stage0_meta, orig_code1) == 24u) ? 1 : -1];
typedef char lapis_s0_chk_off32[(__builtin_offsetof(struct lapis_stage0_meta, uefi_offset) == 32u) ? 1 : -1];

struct lapis_stage0_in {
	int      can_run;       /* EL1 && MMU off */
	int      have_android;  /* Android kernel available at orig_code1 */
	int      have_uefi;     /* BootShim+UEFI available at uefi_offset */
	unsigned boot_mode;     /* STAGE0_MODE_* from stage0_fdt_bootmode() */
	unsigned keys;          /* debounced LAPIS_KEY_* mask */
	stage0_u32 flags;       /* meta->flags */
};

static inline int lapis_stage0_decide(const struct lapis_stage0_in *in)
{
	if (!in || !in->have_uefi)
		return LAPIS_STAGE0_DEST_ANDROID;
	if (!in->have_android)
		return LAPIS_STAGE0_DEST_UEFI;
	if (!in->can_run)
		return LAPIS_STAGE0_DEST_ANDROID;
	if (in->boot_mode != STAGE0_MODE_NORMAL)
		return LAPIS_STAGE0_DEST_ANDROID;
	if ((in->flags & LAPIS_STAGE0_FLAG_FORCE_UEFI) != 0u)
		return LAPIS_STAGE0_DEST_UEFI;
	/* Enter UniXNU/UEFI when a single volume key (Vol+ or Vol-) is held once
	 * ABL passes its early fastboot/recovery checks; both together stays on Android. */
	unsigned vol = in->keys & LAPIS_KEY_VOL_MASK;
	if (vol == LAPIS_KEY_VOL_UP || vol == LAPIS_KEY_VOL_DOWN)
		return LAPIS_STAGE0_DEST_UEFI;
	return LAPIS_STAGE0_DEST_ANDROID;
}

#endif /* LAPIS_STAGE0_META_H */
