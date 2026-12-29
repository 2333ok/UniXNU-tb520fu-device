/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * TB520FU (lapis, SM8650) Stage 0 pre-OS boot router.
 *
 * Adapted from yzddmr6/onepluspad-2pro-macos boot/stage0/stage0.c (derived from
 * Project-SunUEFI Entry.S & UniXNU-xiaomipad8pro selector.c) with TB520FU's
 * verified read-only SPMI v7 observer channel (no SPMI writes, no SDAM touches).
 *
 * Compiled as a single freestanding translation unit in .text with zero
 * relocations, strict alignment, and general registers only.
 */
#include "stage0_meta.h"

__asm__(
	".section .text,\"ax\",%progbits\n"
	"_start:\n"
	"	mov	x19, x0\n"		/* FDT physical address */
	"	mov	x20, x1\n"
	"	mov	x21, x2\n"
	"	mov	x22, x3\n"
	"	mov	x23, sp\n"
	"	mrs	x24, daif\n"
	"	msr	daifset, #15\n"
	"	adr	x25, _start\n"
	"	adr	x26, lapis_stage0_meta\n"
	"	ldr	x9, [x26, #16]\n"	/* stage0_offset */
	"	sub	x25, x25, x9\n"		/* arm64 Image base */
	"	adr	x9, lapis_stage0_stack_end\n"
	"	mov	sp, x9\n"
	"	mov	x0, x19\n"
	"	mov	x1, x26\n"
	"	bl	lapis_stage0_main\n"	/* 0 = Android, 1 = BootShim/UEFI */
	"	cbz	w0, .Landroid\n"
	".Luefi:\n"
	"	ldr	x9, [x26, #32]\n"	/* uefi_offset */
	"	add	x9, x25, x9\n"
	"	b	.Ljump\n"
	".Landroid:\n"
	"	ldr	w8, [x26, #24]\n"	/* orig_code1: b primary_entry */
	"	cbz	w8, .Luefi\n"
	"	sbfx	x8, x8, #0, #26\n"
	"	add	x9, x25, #4\n"
	"	add	x9, x9, x8, lsl #2\n"
	".Ljump:\n"
	"	mov	sp, x23\n"
	"	mov	x0, x19\n"
	"	mov	x1, x20\n"
	"	mov	x2, x21\n"
	"	mov	x3, x22\n"
	"	msr	daif, x24\n"
	"	dsb	sy\n"
	"	isb\n"
	"	br	x9\n"
	"	.balign 16\n"
	"lapis_stage0_meta:\n"
	"	.ascii	\"LAPIS-STAGE0-V1\\0\"\n"
	"	.zero	256\n"			/* 16 + 256 = 272 bytes */
	"	.balign 16\n"
	"lapis_stage0_stack:\n"
	"	.zero	8192\n"
	"lapis_stage0_stack_end:\n"
	".previous\n");

static inline stage0_u32 rd32(stage0_u64 addr)
{
	return *(volatile stage0_u32 *)addr;
}

static inline void wr32(stage0_u64 addr, stage0_u32 val)
{
	*(volatile stage0_u32 *)addr = val;
}

static inline void mb(void)
{
	__asm__ volatile("dsb sy" ::: "memory");
}

static stage0_u64 read_ticks(void)
{
	stage0_u64 t;

	__asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(t));
	return t;
}

static void wait_us(stage0_u32 us)
{
	stage0_u64 freq, span, start;

	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
	if (!freq)
		return;
	span = (freq / 1000000ULL) * (stage0_u64)us + 1ULL;
	start = read_ticks();
	while ((read_ticks() - start) < span)
		;
}

/* Read-only Qualcomm SPMI PMIC Arbiter v7 observer channel (EE 0). */
#define PMIC_ARB_VERSION        0x0000UL
#define PMIC_ARB_FEATURES       0x0004UL
#define PMIC_ARB_MAX_PERIPHS_V7 1024u
#define PMIC_ARB_TIMEOUT_US     1000u
#define PMIC_ARB_CMD            0x00UL
#define PMIC_ARB_STATUS         0x08UL
#define PMIC_ARB_RDATA0         0x18UL
#define PMIC_ARB_STATUS_DONE    0x01u
#define PMIC_ARB_STATUS_ERRORS  0x0Eu
#define SPMI_CMD_EXT_READL      1u
#define PMIC_INT_RT_STS         0x10u

static int spmi_ready(const struct lapis_stage0_meta *m)
{
	stage0_u32 ver, count;

	if (!m->spmi_core || !m->spmi_cnfg || !m->spmi_obsv)
		return 0;
	ver = rd32(m->spmi_core + PMIC_ARB_VERSION);
	count = rd32(m->spmi_core + PMIC_ARB_FEATURES) & 0x7FFu;
	return (ver >> 28) == 7u && count > 0u && count <= PMIC_ARB_MAX_PERIPHS_V7;
}

static int spmi_find(const struct lapis_stage0_meta *m, stage0_u16 ppid)
{
	int apid = -1;
	stage0_u32 best_owner = 0xFFu;
	stage0_u32 count, i;

	if (!ppid)
		return -1;
	count = rd32(m->spmi_core + PMIC_ARB_FEATURES) & 0x7FFu;
	for (i = 0u; i < count; ++i) {
		stage0_u32 entry = rd32(m->spmi_core + 0x2000UL + 4UL * i);
		stage0_u32 owner;

		if (!entry || ((entry >> 8) & 0xFFFu) != ppid)
			continue;
		owner = rd32(m->spmi_cnfg + 4UL * i) & 0x7u;
		if (apid < 0 || (owner == 0u && best_owner != 0u)) {
			apid = (int)i;
			best_owner = owner;
		}
	}
	return apid;
}

static int spmi_read8(const struct lapis_stage0_meta *m, int apid, stage0_u8 reg, stage0_u8 *val)
{
	stage0_u64 ch;
	stage0_u32 left = PMIC_ARB_TIMEOUT_US;

	if (apid < 0)
		return -1;
	ch = m->spmi_obsv + 0x20UL * (stage0_u32)apid;
	wr32(ch + PMIC_ARB_CMD, (SPMI_CMD_EXT_READL << 27) | ((stage0_u32)reg << 4));
	mb();
	for (;;) {
		stage0_u32 st = rd32(ch + PMIC_ARB_STATUS);

		if (st & PMIC_ARB_STATUS_DONE) {
			if (st & PMIC_ARB_STATUS_ERRORS)
				return -1;
			mb();
			*val = (stage0_u8)rd32(ch + PMIC_ARB_RDATA0);
			return 0;
		}
		if (!left--)
			return -2;
		wait_us(1u);
	}
}

static unsigned sample_keys(const struct lapis_stage0_meta *m, int pon_apid, int gpio_apid)
{
	stage0_u8 pon = 0u, gpio = 0xFFu;
	unsigned keys = 0u;

	if (pon_apid >= 0 && !spmi_read8(m, pon_apid, PMIC_INT_RT_STS, &pon)) {
		if (m->pon_power_bit && (pon & m->pon_power_bit))
			keys |= LAPIS_KEY_POWER;
		if (m->pon_vol_down_bit && (pon & m->pon_vol_down_bit))
			keys |= LAPIS_KEY_VOL_DOWN;
	}
	if (gpio_apid >= 0 && !spmi_read8(m, gpio_apid, PMIC_INT_RT_STS, &gpio)) {
		if (m->gpio_vol_up_bit && !(gpio & m->gpio_vol_up_bit))
			keys |= LAPIS_KEY_VOL_UP;
	}
	return keys;
}

static unsigned read_keys(const struct lapis_stage0_meta *m, int pon_apid, int gpio_apid)
{
	unsigned keys = sample_keys(m, pon_apid, gpio_apid);
	unsigned i;

	if (!(keys & LAPIS_KEY_VOL_MASK))
		return keys;
	for (i = 0u; i < 3u; ++i) {
		wait_us(5000u);
		keys &= sample_keys(m, pon_apid, gpio_apid);
		if (!(keys & LAPIS_KEY_VOL_MASK))
			break;
	}
	return keys;
}

static int check_el1_mmu_off(void)
{
	stage0_u64 el, sctlr;

	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	if (el != 4ULL)
		return 0;
	__asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
	return (sctlr & 1ULL) == 0ULL;
}

static __attribute__((used, noinline)) int lapis_stage0_main(
	const void *fdt,
	const struct lapis_stage0_meta *m)
{
	struct lapis_stage0_in in;

	in.can_run = check_el1_mmu_off();
	in.have_android = (m->have_android != 0u && m->orig_code1 != 0u);
	in.have_uefi = (m->uefi_offset != 0ULL && m->uefi_size != 0ULL);
	in.boot_mode = STAGE0_MODE_NORMAL;
	in.keys = 0u;
	in.flags = m->flags;

	if (in.can_run) {
		in.boot_mode = stage0_fdt_bootmode(
			(const stage0_u8 *)fdt, STAGE0_FDT_MAX,
			m->charger_args, LAPIS_STAGE0_BOOTARG_CAP,
			m->recovery_args, LAPIS_STAGE0_BOOTARG_CAP);
	}
	if (in.can_run && in.boot_mode == STAGE0_MODE_NORMAL &&
	    !(in.flags & LAPIS_STAGE0_FLAG_FORCE_UEFI) && spmi_ready(m)) {
		int pon = spmi_find(m, m->pon_ppid);
		int gpio = spmi_find(m, m->gpio_ppid);

		in.keys = read_keys(m, pon, gpio);
	}
	return lapis_stage0_decide(&in);
}
