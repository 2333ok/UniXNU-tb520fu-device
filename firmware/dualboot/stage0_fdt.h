/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Origin: lenzhang/UniXNU-xiaomipad8pro 626df2c13c9c7af5fab29d2bdb9c8386e18b1e47,
 * firmware/selector/selector_fdt.h. Adapted to classify space-separated charger
 * and recovery bootargs token lists configured from board.toml, using byte loads
 * only so it runs safely before the MMU is enabled.
 */
#ifndef BOOT_STAGE0_FDT_H
#define BOOT_STAGE0_FDT_H

/* From yzddmr6/onepluspad-2pro-macos c5dee36f, boot/stage0/stage0_fdt.h.
 * Lapis: isolate from board MMIO and require explicit, unambiguous mode evidence. */
typedef unsigned char stage0_u8;
enum { STAGE0_MODE_NORMAL, STAGE0_MODE_CHARGER, STAGE0_MODE_RECOVERY, STAGE0_MODE_INVALID };

#define STAGE0_FDT_MAX (64u << 20)

static inline unsigned stage0_fdt_u32(const stage0_u8 *p)
{
	return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) |
	       ((unsigned)p[2] << 8) | (unsigned)p[3];
}

static inline unsigned stage0_fdt_strlen(const stage0_u8 *p, unsigned max_bytes)
{
	unsigned i = 0u;

	while (i < max_bytes && p[i])
		++i;
	return i;
}

static inline int stage0_fdt_has_token(
	const stage0_u8 *bootargs,
	unsigned bootargs_len,
	const char *token,
	unsigned token_len)
{
	unsigned i = 0u, end, j;

	if (!token_len)
		return 0;
	while (i < bootargs_len) {
		while (i < bootargs_len && (bootargs[i] == ' ' || bootargs[i] == '\t'))
			++i;
		end = i;
		while (end < bootargs_len && bootargs[end] != ' ' && bootargs[end] != '\t')
			++end;
		if (end - i == token_len) {
			for (j = 0u; j < token_len && bootargs[i + j] == (stage0_u8)token[j]; ++j)
				;
			if (j == token_len)
				return 1;
		}
		i = end;
	}
	return 0;
}

static inline int stage0_fdt_matches_any(
	const stage0_u8 *bootargs,
	unsigned bootargs_len,
	const char *pattern_list,
	unsigned pattern_cap)
{
	unsigned limit = stage0_fdt_strlen((const stage0_u8 *)pattern_list, pattern_cap);
	unsigned i = 0u, end;

	if (limit == pattern_cap)
		return 0;
	while (i < limit) {
		while (i < limit && (pattern_list[i] == ' ' || pattern_list[i] == '\t'))
			++i;
		end = i;
		while (end < limit && pattern_list[end] != ' ' && pattern_list[end] != '\t')
			++end;
		if (end > i && stage0_fdt_has_token(bootargs, bootargs_len, pattern_list + i, end - i))
			return 1;
		i = end;
	}
	return 0;
}

/* Unknown or repeated mode declarations must stay on the Android path.
 * Uses explicit byte checks (no .rodata initializers) so Stage 0 stays pure .text. */
static inline int lapis_is_mode_prefix(const stage0_u8 *p, unsigned len)
{
	return len >= 17u &&
	       p[0] == 'a' && p[1] == 'n' && p[2] == 'd' && p[3] == 'r' &&
	       p[4] == 'o' && p[5] == 'i' && p[6] == 'd' && p[7] == 'b' &&
	       p[8] == 'o' && p[9] == 'o' && p[10] == 't' && p[11] == '.' &&
	       p[12] == 'm' && p[13] == 'o' && p[14] == 'd' && p[15] == 'e' &&
	       p[16] == '=';
}

static inline int lapis_is_mode_normal(const stage0_u8 *p, unsigned len)
{
	return len == 23u && lapis_is_mode_prefix(p, len) &&
	       p[17] == 'n' && p[18] == 'o' && p[19] == 'r' &&
	       p[20] == 'm' && p[21] == 'a' && p[22] == 'l';
}

static inline int lapis_normal_args(const stage0_u8 *p, unsigned n)
{
	unsigned seen = 0, i = 0;
	while (i < n) {
		unsigned start = i;
		while (i < n && p[i] != ' ' && p[i] != '\t') {
			if (p[i] < 32 || p[i] > 126)
				return 0;
			++i;
		}
		if (lapis_is_mode_prefix(p + start, i - start)) {
			if (seen++ || !lapis_is_mode_normal(p + start, i - start))
				return 0;
		}
		++i;
	}
	return 1;
}

static inline unsigned stage0_fdt_le32(const stage0_u8 *p)
{
	return (unsigned)p[0] | ((unsigned)p[1] << 8) |
	       ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static inline unsigned long long stage0_fdt_u64(const stage0_u8 *p)
{
	return ((unsigned long long)stage0_fdt_u32(p) << 32) |
	       (unsigned long long)stage0_fdt_u32(p + 4u);
}

/*
 * Inspect an Android 14 Linux bootconfig buffer (plain ASCII `key = "val"` lines)
 * and classify charger / recovery modes without emitting any .rodata.
 */
static inline unsigned stage0_bootconfig_mode(const stage0_u8 *bc, unsigned len)
{
	unsigned i = 0u;

	while (i < len) {
		unsigned ks, ke, vs, ve;

		while (i < len && (bc[i] == ' ' || bc[i] == '\t' || bc[i] == '\r' || bc[i] == '\n'))
			++i;
		if (i >= len)
			break;
		if (bc[i] == '#') {
			while (i < len && bc[i] != '\n')
				++i;
			continue;
		}
		ks = i;
		while (i < len && bc[i] != '=' && bc[i] != '\n' && bc[i] != '\r')
			++i;
		ke = i;
		while (ke > ks && (bc[ke - 1u] == ' ' || bc[ke - 1u] == '\t'))
			--ke;
		if (i >= len || bc[i] != '=') {
			while (i < len && bc[i] != '\n')
				++i;
			continue;
		}
		++i;
		while (i < len && (bc[i] == ' ' || bc[i] == '\t'))
			++i;
		vs = i;
		while (i < len && bc[i] != '\n' && bc[i] != '\r' && bc[i] != ';')
			++i;
		ve = i;
		while (ve > vs && (bc[ve - 1u] == ' ' || bc[ve - 1u] == '\t'))
			--ve;
		if (ve - vs >= 2u && ((bc[vs] == '"' && bc[ve - 1u] == '"') ||
		                      (bc[vs] == '\'' && bc[ve - 1u] == '\''))) {
			++vs;
			--ve;
		}
		/* androidboot.mode */
		if (ke - ks == 16u &&
		    bc[ks] == 'a' && bc[ks + 1u] == 'n' && bc[ks + 2u] == 'd' && bc[ks + 3u] == 'r' &&
		    bc[ks + 4u] == 'o' && bc[ks + 5u] == 'i' && bc[ks + 6u] == 'd' && bc[ks + 7u] == 'b' &&
		    bc[ks + 8u] == 'o' && bc[ks + 9u] == 'o' && bc[ks + 10u] == 't' && bc[ks + 11u] == '.' &&
		    bc[ks + 12u] == 'm' && bc[ks + 13u] == 'o' && bc[ks + 14u] == 'd' && bc[ks + 15u] == 'e') {
			/* recovery */
			if (ve - vs == 8u && bc[vs] == 'r' && bc[vs + 1u] == 'e' && bc[vs + 2u] == 'c' &&
			    bc[vs + 3u] == 'o' && bc[vs + 4u] == 'v' && bc[vs + 5u] == 'e' &&
			    bc[vs + 6u] == 'r' && bc[vs + 7u] == 'y')
				return STAGE0_MODE_RECOVERY;
			/* charger / charging */
			if (ve - vs == 7u && bc[vs] == 'c' && bc[vs + 1u] == 'h' && bc[vs + 2u] == 'a' &&
			    bc[vs + 3u] == 'r' && bc[vs + 4u] == 'g' && bc[vs + 5u] == 'e' && bc[vs + 6u] == 'r')
				return STAGE0_MODE_CHARGER;
			if (ve - vs == 8u && bc[vs] == 'c' && bc[vs + 1u] == 'h' && bc[vs + 2u] == 'a' &&
			    bc[vs + 3u] == 'r' && bc[vs + 4u] == 'g' && bc[vs + 5u] == 'i' &&
			    bc[vs + 6u] == 'n' && bc[vs + 7u] == 'g')
				return STAGE0_MODE_CHARGER;
		}
	}
	return STAGE0_MODE_NORMAL;
}

/*
 * Check Linux bootconfig trailer at end of initrd (`[u32 size][u32 csum]["#BOOTCONFIG\n"]`).
 */
static inline unsigned stage0_initrd_bootconfig_mode(const stage0_u8 *initrd, unsigned long long span)
{
	const stage0_u8 *tr, *bc;
	unsigned sz, csum, sum = 0u, i;

	if (!initrd || span < 20ULL)
		return STAGE0_MODE_NORMAL;
	tr = initrd + (span - 20ULL);
	if (tr[8] != '#' || tr[9] != 'B' || tr[10] != 'O' || tr[11] != 'O' ||
	    tr[12] != 'T' || tr[13] != 'C' || tr[14] != 'O' || tr[15] != 'N' ||
	    tr[16] != 'F' || tr[17] != 'I' || tr[18] != 'G' || tr[19] != '\n')
		return STAGE0_MODE_NORMAL;
	sz = stage0_fdt_le32(tr);
	csum = stage0_fdt_le32(tr + 4u);
	if (!sz || sz > 65536u || (unsigned long long)sz > span - 20ULL)
		return STAGE0_MODE_NORMAL;
	bc = tr - sz;
	for (i = 0u; i < sz; ++i)
		sum += bc[i];
	if (sum != csum)
		return STAGE0_MODE_NORMAL;
	return stage0_bootconfig_mode(bc, sz);
}

/*
 * Read /chosen/linux,initrd-start and linux,initrd-end from `fdt` if present.
 */
static inline int stage0_fdt_initrd_bounds(
	const stage0_u8 *fdt,
	unsigned available,
	unsigned long long *start_out,
	unsigned long long *end_out)
{
	unsigned total, pos, end, strings, strings_size, structure_size, depth = 0u;
	int chosen = 0, got_s = 0, got_e = 0;

	if (start_out)
		*start_out = 0ULL;
	if (end_out)
		*end_out = 0ULL;
	if (!fdt || available < 40u || stage0_fdt_u32(fdt) != 0xd00dfeedu)
		return 0;
	total = stage0_fdt_u32(fdt + 4u);
	pos = stage0_fdt_u32(fdt + 8u);
	strings = stage0_fdt_u32(fdt + 12u);
	if (total < 40u || total > available || total > STAGE0_FDT_MAX)
		return 0;
	strings_size = stage0_fdt_u32(fdt + 32u);
	structure_size = stage0_fdt_u32(fdt + 36u);
	if (pos < 40u || (pos % 4u) || (structure_size % 4u) || strings < pos ||
	    strings > total || structure_size > strings - pos || strings_size > total - strings)
		return 0;
	end = pos + structure_size;
	while (pos < end) {
		unsigned token = stage0_fdt_u32(fdt + pos);

		pos += 4u;
		if (token == 1u) {
			unsigned n = stage0_fdt_strlen(fdt + pos, end - pos);
			if (n == end - pos)
				return 0;
			++depth;
			if (depth == 2u) {
				chosen = (n == 6u && fdt[pos] == 'c' && fdt[pos + 1u] == 'h' &&
					  fdt[pos + 2u] == 'o' && fdt[pos + 3u] == 's' &&
					  fdt[pos + 4u] == 'e' && fdt[pos + 5u] == 'n');
			}
			pos += (n + 4u) & ~3u;
		} else if (token == 2u) {
			if (!depth)
				return 0;
			if (depth == 2u)
				chosen = 0;
			--depth;
		} else if (token == 3u) {
			unsigned n, name;
			if (!depth || end - pos < 8u)
				return 0;
			n = stage0_fdt_u32(fdt + pos);
			name = stage0_fdt_u32(fdt + pos + 4u);
			pos += 8u;
			if (n > end - pos || name >= strings_size)
				return 0;
			if (chosen && depth == 2u && (n == 4u || n == 8u)) {
				const stage0_u8 *s = fdt + strings + name;
				unsigned long long val = (n == 8u) ? stage0_fdt_u64(fdt + pos) : (unsigned long long)stage0_fdt_u32(fdt + pos);

				/* linux,initrd-start (18 chars + NUL) */
				if (strings_size - name >= 19u &&
				    s[0] == 'l' && s[1] == 'i' && s[2] == 'n' && s[3] == 'u' && s[4] == 'x' &&
				    s[5] == ',' && s[6] == 'i' && s[7] == 'n' && s[8] == 'i' && s[9] == 't' &&
				    s[10] == 'r' && s[11] == 'd' && s[12] == '-' && s[13] == 's' && s[14] == 't' &&
				    s[15] == 'a' && s[16] == 'r' && s[17] == 't' && !s[18]) {
					if (start_out)
						*start_out = val;
					got_s = 1;
				}
				/* linux,initrd-end (16 chars + NUL) */
				if (strings_size - name >= 17u &&
				    s[0] == 'l' && s[1] == 'i' && s[2] == 'n' && s[3] == 'u' && s[4] == 'x' &&
				    s[5] == ',' && s[6] == 'i' && s[7] == 'n' && s[8] == 'i' && s[9] == 't' &&
				    s[10] == 'r' && s[11] == 'd' && s[12] == '-' && s[13] == 'e' && s[14] == 'n' &&
				    s[15] == 'd' && !s[16]) {
					if (end_out)
						*end_out = val;
					got_e = 1;
				}
			}
			pos += (n + 3u) & ~3u;
		} else if (token == 9u) {
			return got_s && got_e;
		} else if (token != 4u) {
			return 0;
		}
	}
	return 0;
}

/*
 * Inspect /chosen/bootargs in `fdt` and return STAGE0_MODE_NORMAL,
 * STAGE0_MODE_CHARGER, STAGE0_MODE_RECOVERY, or STAGE0_MODE_INVALID when the
 * FDT header, structure or /chosen/bootargs property is malformed.
 */
static inline unsigned stage0_fdt_bootmode(
	const stage0_u8 *fdt,
	unsigned available,
	const char *charger_args,
	unsigned charger_cap,
	const char *recovery_args,
	unsigned recovery_cap)
{
	unsigned total, pos, end, strings, strings_size, structure_size, depth = 0u;
	int root = 0, chosen = 0, seen_chosen = 0, seen_bootargs = 0;
	unsigned mode = STAGE0_MODE_NORMAL;

	if (!fdt || available < 40u || stage0_fdt_u32(fdt) != 0xd00dfeedu)
		return STAGE0_MODE_INVALID;
	total = stage0_fdt_u32(fdt + 4u);
	pos = stage0_fdt_u32(fdt + 8u);
	strings = stage0_fdt_u32(fdt + 12u);
	if (total < 40u || total > available || total > STAGE0_FDT_MAX ||
	    stage0_fdt_u32(fdt + 20u) < 17u || stage0_fdt_u32(fdt + 24u) > 17u)
		return STAGE0_MODE_INVALID;
	strings_size = stage0_fdt_u32(fdt + 32u);
	structure_size = stage0_fdt_u32(fdt + 36u);
	if (pos < 40u || (pos % 4u) || (structure_size % 4u) || strings < pos ||
	    strings > total || structure_size > strings - pos || strings_size > total - strings)
		return STAGE0_MODE_INVALID;

	end = pos + structure_size;
	while (pos < end) {
		unsigned token = stage0_fdt_u32(fdt + pos);

		pos += 4u;
		if (token == 1u) { /* FDT_BEGIN_NODE */
			unsigned n = stage0_fdt_strlen(fdt + pos, end - pos);

			if (n == end - pos || (!depth && (root || n)))
				return STAGE0_MODE_INVALID;
			root = 1;
			++depth;
			if (depth == 2u) {
				chosen = (n == 6u && fdt[pos] == 'c' && fdt[pos + 1u] == 'h' &&
					  fdt[pos + 2u] == 'o' && fdt[pos + 3u] == 's' &&
					  fdt[pos + 4u] == 'e' && fdt[pos + 5u] == 'n');
				if (chosen && seen_chosen)
					return STAGE0_MODE_INVALID;
				seen_chosen |= chosen;
			}
			pos += (n + 4u) & ~3u;
		} else if (token == 2u) { /* FDT_END_NODE */
			if (!depth)
				return STAGE0_MODE_INVALID;
			if (depth == 2u)
				chosen = 0;
			--depth;
		} else if (token == 3u) { /* FDT_PROP */
			unsigned n, name;

			if (!depth || end - pos < 8u)
				return STAGE0_MODE_INVALID;
			n = stage0_fdt_u32(fdt + pos);
			name = stage0_fdt_u32(fdt + pos + 4u);
			pos += 8u;
			if (n > end - pos || name >= strings_size)
				return STAGE0_MODE_INVALID;
			if (chosen && depth == 2u && strings_size - name >= 9u) {
				const stage0_u8 *s = fdt + strings + name;

				if (s[0] == 'b' && s[1] == 'o' && s[2] == 'o' && s[3] == 't' &&
				    s[4] == 'a' && s[5] == 'r' && s[6] == 'g' && s[7] == 's' && !s[8]) {
					if (seen_bootargs || !n || stage0_fdt_strlen(fdt + pos, n) != n - 1u)
						return STAGE0_MODE_INVALID;
					seen_bootargs = 1;
					if (n <= 1u || n > 16384u)
						return STAGE0_MODE_INVALID;
					if (stage0_fdt_matches_any(fdt + pos, n - 1u, recovery_args, recovery_cap))
						mode = STAGE0_MODE_RECOVERY;
					else if (stage0_fdt_matches_any(fdt + pos, n - 1u, charger_args, charger_cap))
						mode = STAGE0_MODE_CHARGER;
					else if (!lapis_normal_args(fdt + pos, n - 1u))
						return STAGE0_MODE_INVALID;
				}
			}
			pos += (n + 3u) & ~3u;
		} else if (token == 9u) { /* FDT_END */
			return (root && !depth && seen_bootargs) ? mode : STAGE0_MODE_INVALID;
		} else if (token != 4u) { /* FDT_NOP */
			return STAGE0_MODE_INVALID;
		}
	}
	return STAGE0_MODE_INVALID;
}

#endif /* BOOT_STAGE0_FDT_H */
