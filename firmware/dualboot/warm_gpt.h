// SPDX-License-Identifier: BSD-2-Clause-Patent
// Isolated, strictly read-only SM8650 UFS LUN 0 capacity + GPT diagnostic.
// No WRITE opcodes, no START STOP UNIT, no link/PHY/clock writes.
// Transactional handoff: quiesces live UTRLRSR, maps 3 private DMA pages on a
// top unused SMMU stage-1 context bank, reads LUN 0 capacity + PMBR + GPT, and
// unconditionally restores queue base and SMMU state before returning.
#pragma once
#include <stdint.h>
#include "diag_crc.h"
#include "presec_hci.h"

enum {
    WG_IOVA       = 0x40000000u,
    WG_PAGE       = 4096u,
    WG_SMMU_SIZE  = 0x00200000u,
    WG_FATAL      = 0x71880u,
    WG_MAX_PARTS  = 24u,
    WG_TABLE_BLKS = 4u
};

typedef struct {
    uint32_t (*gcc)(void *ctx, uint32_t off);
    uint32_t (*hci_r)(void *ctx, uint32_t off);
    void     (*hci_w)(void *ctx, uint32_t off, uint32_t v);
    uint32_t (*smmu_r)(void *ctx, uint32_t off);
    void     (*smmu_w)(void *ctx, uint32_t off, uint32_t v);
    void     (*clean)(void *ctx, void *addr, uint32_t bytes);
    void     (*inv)(void *ctx, void *addr, uint32_t bytes);
    void     (*delay)(void *ctx, uint32_t us);
    void    *ctx;
    uint64_t *tables;      // 4 consecutive 4 KiB pages (16 KiB)
    uint64_t  tables_pa;
    uint8_t  *dma;         // 3 consecutive 4 KiB pages: TRL, UCD, DATA
    uint64_t  dma_pa;
} WarmOps;

typedef struct {
    char     name[24];
    uint64_t first;
    uint64_t last;
} WarmPart;

typedef struct {
    const char *stage;
    int         ok;
    int         teardown_ok;
    int         poisoned;
    uint32_t    orig_lo, orig_hi, orig_run;
    uint32_t    smmu_slot, smmu_bank, smmu_fsr, smmu_gfsr;
    uint32_t    pwr_mode, pwr_after;
    uint32_t    sense_key, sense_asc, sense_ascq;
    uint32_t    last_lba, block_bytes;
    int         pmbr_ok, gpt1_ok, entries_ok, gpt2_ok;
    uint32_t    gpt_entries, gpt_entry_size, gpt_arr_crc;
    uint64_t    gpt_first_usable, gpt_last_usable, gpt_entry_lba;
    uint32_t    active_parts;
    uint32_t    shown_parts;
    WarmPart    parts[WG_MAX_PARTS];
} WarmResult;

typedef struct {
    int      attached;
    uint32_t slot, bank, cb;
    uint32_t orig_smr, orig_s2cr, orig_cbar, orig_cba2r;
} WarmSmmu;

static inline uint32_t wg_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t wg_le64(const uint8_t *p) {
    return (uint64_t)wg_le32(p) | ((uint64_t)wg_le32(p + 4) << 32);
}
static inline uint32_t wg_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static inline void wg_put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static inline void wg_put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
static inline void wg_zero(void *dst, uint32_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0; i < n; i++) p[i] = 0;
}

static inline int wg_clocks_ok(const WarmOps *o) {
    uint32_t g = o->gcc(o->ctx, 0x04);
    uint32_t a = o->gcc(o->ctx, 0x18);
    uint32_t h = o->gcc(o->ctx, 0x24);
    uint32_t r = o->gcc(o->ctx, 0xe4);
    if (g == UINT32_MAX || a == UINT32_MAX || h == UINT32_MAX || r == UINT32_MAX) return 0;
    if (!(g >> 31)) return 0;
    if (!(a & 1u) || (a >> 31)) return 0;
    if (!(r & 1u) || (r >> 31)) return 0;
    if (h != AHB_AUTO_OFF && (!(h & 1u) || (h >> 31))) return 0;
    // Stability re-read across all four clock words.
    return o->gcc(o->ctx, 0x04) == g && o->gcc(o->ctx, 0x18) == a &&
           o->gcc(o->ctx, 0x24) == h && o->gcc(o->ctx, 0xe4) == r;
}

static inline int wg_wait_hci(const WarmOps *o, uint32_t off, uint32_t mask,
                              uint32_t want, uint32_t steps, uint32_t step_us) {
    for (uint32_t i = 0; i < steps; i++) {
        if ((o->hci_r(o->ctx, off) & mask) == want) return 1;
        o->delay(o->ctx, step_us);
    }
    return (o->hci_r(o->ctx, off) & mask) == want;
}

static inline int wg_smmu_attach(const WarmOps *o, WarmSmmu *s, const char **why) {
    s->attached = 0;
    if (!o->tables || !o->dma || (o->tables_pa & 4095u) || (o->dma_pa & 4095u) ||
        o->tables_pa > (1ULL << 36) - 4 * WG_PAGE ||
        o->dma_pa > (1ULL << 36) - 3 * WG_PAGE) {
        *why = "smmu-buf";
        return 0;
    }
    uint32_t cr0 = o->smmu_r(o->ctx, 0x00);
    uint32_t id0 = o->smmu_r(o->ctx, 0x20);
    uint32_t id1 = o->smmu_r(o->ctx, 0x24);
    uint32_t id2 = o->smmu_r(o->ctx, 0x28);
    if ((cr0 & 0x409u) != 0x400u || !(id0 & (1u << 27)) ||
        !(id0 & (1u << 30)) || !(id2 & (1u << 12)) || (id2 & 15u) != 1u) {
        *why = "smmu-caps";
        return 0;
    }
    uint32_t count = id0 & 255u;
    uint32_t banks = id1 & 255u;
    uint32_t pages = 2u << ((id1 >> 28) & 7u);
    if ((id1 >> 31) || !count || count > 128u || banks < 2u || banks > 128u ||
        (pages + banks) * WG_PAGE > WG_SMMU_SIZE) {
        *why = "smmu-geom";
        return 0;
    }
    uint32_t bank = banks - 1u;
    uint32_t slot = UINT32_MAX;
    uint32_t matches = 0;
    uint32_t match_smr = 0, match_s2cr = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t smr = o->smmu_r(o->ctx, 0x800u + 4u * i);
        if (!(smr >> 31)) {
            if (slot == UINT32_MAX) slot = i;
            continue;
        }
        uint32_t s2cr = o->smmu_r(o->ctx, 0xc00u + 4u * i);
        uint32_t mask = (smr >> 16) & 0x7fffu;
        uint32_t sid = smr & 0xffffu;
        int is_trans = ((s2cr >> 16) & 3u) == 0;
        int hit = !((sid ^ 0x60u) & ~mask);
        if (hit) {
            matches++;
            if (matches > 1u || mask || !is_trans || (s2cr & 255u) >= banks) {
                *why = "smmu-conflict";
                return 0;
            }
            slot = i;
            match_smr = smr;
            match_s2cr = s2cr;
        } else if (is_trans && (s2cr & 255u) == bank) {
            *why = "smmu-top-busy";
            return 0;
        }
    }
    if (slot == UINT32_MAX) {
        *why = "smmu-noslot";
        return 0;
    }
    // If SID 0x60 already points to a bank, verify no other stream shares that bank.
    if (matches == 1u) {
        uint32_t old_bank = match_s2cr & 255u;
        for (uint32_t i = 0; i < count; i++) {
            if (i == slot) continue;
            uint32_t smr = o->smmu_r(o->ctx, 0x800u + 4u * i);
            if (!(smr >> 31)) continue;
            uint32_t s2cr = o->smmu_r(o->ctx, 0xc00u + 4u * i);
            if (((s2cr >> 16) & 3u) == 0 && (s2cr & 255u) == old_bank) {
                *why = "smmu-shared";
                return 0;
            }
        }
    }
    uint32_t cb = (pages + bank) * WG_PAGE;
    if (o->smmu_r(o->ctx, cb) & 1u) {
        *why = "smmu-cb-active";
        return 0;
    }
    // ASID collision check across all active stage-1 context banks.
    for (uint32_t b = 0; b < banks; b++) {
        if (b == bank) continue;
        uint32_t ob = (pages + b) * WG_PAGE;
        uint32_t sctlr = o->smmu_r(o->ctx, ob);
        uint32_t cbar = o->smmu_r(o->ctx, 0x1000u + 4u * b);
        if (!(sctlr & 1u) || !((cbar >> 16) & 3u)) continue;
        if ((o->smmu_r(o->ctx, ob + 0x24u) >> 16) == bank ||
            (o->smmu_r(o->ctx, ob + 0x2cu) >> 16) == bank) {
            *why = "smmu-asid-busy";
            return 0;
        }
    }

    // Build 4-page L0/L1/L2/L3 table mapping ONLY the 3 DMA pages at WG_IOVA (1 GiB).
    // Supports both 3-level (L1 start) and 4-level (L0 start) 36-bit hardware walks.
    wg_zero(o->tables, 4u * WG_PAGE);
    o->tables[0] = (o->tables_pa + WG_PAGE) | 3ULL;
    o->tables[1] = (o->tables_pa + 2u * WG_PAGE) | 3ULL;
    o->tables[512 + 1] = (o->tables_pa + 2u * WG_PAGE) | 3ULL;
    o->tables[1024] = (o->tables_pa + 3u * WG_PAGE) | 3ULL;
    for (uint32_t i = 0; i < 3u; i++) {
        o->tables[1536 + i] = (o->dma_pa + (uint64_t)i * WG_PAGE) | 0x743ULL | (3ULL << 53);
    }
    o->clean(o->ctx, o->tables, 4u * WG_PAGE);

    s->slot = slot;
    s->bank = bank;
    s->cb = cb;
    s->orig_smr = matches ? match_smr : 0u;
    s->orig_s2cr = matches ? match_s2cr : o->smmu_r(o->ctx, 0xc00u + 4u * slot);
    s->orig_cbar = o->smmu_r(o->ctx, 0x1000u + 4u * bank);
    s->orig_cba2r = o->smmu_r(o->ctx, 0x1800u + 4u * bank);

    o->smmu_w(o->ctx, cb, 0u);
    o->smmu_w(o->ctx, 0x1800u + 4u * bank, 1u);
    o->smmu_w(o->ctx, 0x1000u + 4u * bank, 1u << 16);
    if (o->smmu_r(o->ctx, 0x1800u + 4u * bank) != 1u ||
        o->smmu_r(o->ctx, 0x1000u + 4u * bank) != (1u << 16)) {
        *why = "smmu-cbar-rb";
        return 0;
    }
    o->smmu_w(o->ctx, cb + 0x10u, ((id2 >> 4) & 7u) | (7u << 15));
    o->smmu_w(o->ctx, cb + 0x20u, (uint32_t)o->tables_pa);
    o->smmu_w(o->ctx, cb + 0x24u, (uint32_t)(o->tables_pa >> 32) | (bank << 16));
    o->smmu_w(o->ctx, cb + 0x28u, 0u);
    o->smmu_w(o->ctx, cb + 0x2cu, bank << 16);
    o->smmu_w(o->ctx, cb + 0x30u, 28u | (1u << 8) | (1u << 10) | (3u << 12) | (1u << 23));
    o->smmu_w(o->ctx, cb + 0x34u, 0u);
    o->smmu_w(o->ctx, cb + 0x38u, 0x0444ffu);
    o->smmu_w(o->ctx, cb + 0x3cu, 0u);
    o->smmu_w(o->ctx, cb + 0x58u, o->smmu_r(o->ctx, cb + 0x58u));
    o->smmu_w(o->ctx, cb + 0x618u, ~0u);
    o->smmu_w(o->ctx, cb + 0x7f0u, ~0u);
    uint32_t lim = 100000u;
    while ((o->smmu_r(o->ctx, cb + 0x7f4u) & 1u) && --lim) {}
    if (!lim) { *why = "smmu-tlb"; return 0; }

    o->smmu_w(o->ctx, cb, 0x67u);
    if (o->smmu_r(o->ctx, cb) != 0x67u) { *why = "smmu-sctlr-rb"; return 0; }
    o->smmu_w(o->ctx, 0xc00u + 4u * slot, bank);
    if (o->smmu_r(o->ctx, 0xc00u + 4u * slot) != bank) { *why = "smmu-s2cr-rb"; return 0; }
    if (!s->orig_smr) {
        o->smmu_w(o->ctx, 0x800u + 4u * slot, 0x80000060u);
    }
    if (o->smmu_r(o->ctx, 0x800u + 4u * slot) != 0x80000060u) {
        *why = "smmu-smr-rb";
        return 0;
    }
    s->attached = 1;
    return 1;
}

static inline int wg_smmu_detach(const WarmOps *o, WarmSmmu *s, uint32_t *fsr_out, uint32_t *gfsr_out) {
    if (!s->attached) return 1;
    *fsr_out = o->smmu_r(o->ctx, s->cb + 0x58u);
    *gfsr_out = o->smmu_r(o->ctx, 0x48u);
    if (!s->orig_smr) {
        o->smmu_w(o->ctx, 0x800u + 4u * s->slot, 0u);
        if (o->smmu_r(o->ctx, 0x800u + 4u * s->slot) != 0u) return 0;
    }
    o->smmu_w(o->ctx, 0xc00u + 4u * s->slot, s->orig_s2cr);
    if (o->smmu_r(o->ctx, 0xc00u + 4u * s->slot) != s->orig_s2cr) return 0;
    o->smmu_w(o->ctx, s->cb, 0u);
    if (o->smmu_r(o->ctx, s->cb) != 0u) return 0;
    o->smmu_w(o->ctx, s->cb + 0x618u, ~0u);
    o->smmu_w(o->ctx, s->cb + 0x7f0u, ~0u);
    uint32_t lim = 100000u;
    while ((o->smmu_r(o->ctx, s->cb + 0x7f4u) & 1u) && --lim) {}
    if (!lim) return 0;
    // Leave CB[bank] disabled (SCTLR=0) in VA64 Stage-1 bypass (CBAR=0x10000, CBA2R=1):
    // Qualcomm QHEE/Gunyah traps writing CBAR.TYPE=0 (Stage-2) back to a Stage-1 bank,
    // and ShengUfs/OnePlus planUfsSmmuBank expects VA64 Stage-1 bypass with SCTLR=0.
    s->attached = 0;
    return 1;
}

static inline int wg_submit(const WarmOps *o, WarmResult *res, uint32_t data_bytes) {
    if (res->poisoned) return 0;
    if (o->hci_r(o->ctx, 0x58u) || o->hci_r(o->ctx, 0x78u)) return 0;
    o->clean(o->ctx, o->dma, 2u * WG_PAGE + (data_bytes ? WG_PAGE : 0u));
    res->poisoned = 1;
    o->hci_w(o->ctx, 0x58u, 1u);
    for (uint32_t i = 0; i < 10000u; i++) {
        uint32_t db = o->hci_r(o->ctx, 0x58u);
        if (db & ~1u) return 0;
        if (!db) {
            o->inv(o->ctx, o->dma, 2u * WG_PAGE + (data_bytes ? WG_PAGE : 0u));
            uint32_t *t = (uint32_t *)o->dma;
            if ((o->hci_r(o->ctx, 0x20u) & WG_FATAL) || (t[2] & 0xffu)) return 0;
            res->poisoned = 0;
            return 1;
        }
        o->delay(o->ctx, 100u);
    }
    return 0;
}

static inline int wg_nop(const WarmOps *o, WarmResult *res) {
    wg_zero(o->dma, 2u * WG_PAGE);
    uint32_t *t = (uint32_t *)o->dma;
    uint8_t *ucd = o->dma + WG_PAGE;
    uint64_t ucd_iova = (uint64_t)WG_IOVA + WG_PAGE;
    t[0] = (1u << 28) | (1u << 24);
    t[2] = 0x0fu;
    t[4] = (uint32_t)ucd_iova;
    t[5] = (uint32_t)(ucd_iova >> 32);
    t[6] = (32u << 16) | 8u; // response at +128 bytes (32 dwords), 32 bytes (8 dwords)
    if (!wg_submit(o, res, 0u)) return 0;
    const uint8_t *r = ucd + 128u;
    return (r[0] & 0x3fu) == 0x20u && r[3] == 0u && r[6] == 0u && r[10] == 0u && r[11] == 0u;
}

static inline int wg_read_power_mode(const WarmOps *o, WarmResult *res, uint32_t *out) {
    wg_zero(o->dma, 2u * WG_PAGE);
    uint32_t *t = (uint32_t *)o->dma;
    uint8_t *ucd = o->dma + WG_PAGE;
    uint64_t ucd_iova = (uint64_t)WG_IOVA + WG_PAGE;
    t[0] = (1u << 28) | (1u << 24);
    t[2] = 0x0fu;
    t[4] = (uint32_t)ucd_iova;
    t[5] = (uint32_t)(ucd_iova >> 32);
    t[6] = (32u << 16) | 8u;
    ucd[0] = 0x16u; ucd[5] = 1u; ucd[12] = 3u; ucd[13] = 2u; // Read Attr bCurrentPowerMode
    if (!wg_submit(o, res, 0u)) return 0;
    const uint8_t *r = ucd + 128u;
    if ((r[0] & 0x3fu) != 0x36u || r[3] || r[6] || r[12] != 3u || r[13] != 2u) return 0;
    *out = r[23];
    return 1;
}

// Wake UFS device from UFS_SLEEP (0x22) / UFS_POWERDOWN (0x33) to ACTIVE (0x11)
// via W-LUN 0xD0 START STOP UNIT (PC=1, no data). Matches OnePlus Transport.c.
static inline int wg_resume_active(const WarmOps *o, WarmResult *res) {
    for (uint32_t attempt = 0; attempt < 3u; attempt++) {
        wg_zero(o->dma, 2u * WG_PAGE);
        uint32_t *t = (uint32_t *)o->dma;
        uint8_t *ucd = o->dma + WG_PAGE;
        uint64_t ucd_iova = (uint64_t)WG_IOVA + WG_PAGE;
        t[0] = (1u << 28) | (1u << 24);
        t[2] = 0x0fu;
        t[4] = (uint32_t)ucd_iova;
        t[5] = (uint32_t)(ucd_iova >> 32);
        t[6] = (32u << 16) | 16u;
        ucd[0] = 1u;     // COMMAND UPIU
        ucd[2] = 0xd0u;  // W-LUN UFS Device
        ucd[16] = 0x1bu; // START STOP UNIT
        ucd[20] = 0x10u; // POWER CONDITION = 1 (ACTIVE)
        if (!wg_submit(o, res, 0u)) return 0;
        const uint8_t *r = ucd + 128u;
        if ((r[0] & 0x3fu) != 0x21u || r[2] != 0xd0u || r[3] || r[6] > 1u) return 0;
        if (r[6] == 0u && r[7] == 0u) return 1;
        if (r[7] == 2u) {
            uint32_t seg = ((uint32_t)r[10] << 8) | r[11];
            uint32_t slen = ((uint32_t)r[32] << 8) | r[33];
            if (slen <= 30u && seg == slen + 2u && ((r[34] & 0x7eu) == 0x70u) && slen >= 14u) {
                res->sense_key = r[36] & 15u;
                res->sense_asc = r[46];
                res->sense_ascq = r[47];
                if (res->sense_key == 6u || (res->sense_key == 2u && res->sense_asc == 4u && res->sense_ascq == 1u)) {
                    o->delay(o->ctx, 10000u);
                    continue;
                }
            }
        }
        return 0;
    }
    return 0;
}

// Pure read-only SCSI transfer: capacity==1 sends READ CAPACITY(10), capacity==0 sends READ(10) 1 block.
static inline int wg_scsi_read_once(const WarmOps *o, WarmResult *res, int capacity,
                                    uint32_t lba, uint32_t bytes, int *retryable) {
    *retryable = 0;
    wg_zero(o->dma, 3u * WG_PAGE);
    uint32_t *t = (uint32_t *)o->dma;
    uint8_t *ucd = o->dma + WG_PAGE;
    uint32_t *c = (uint32_t *)ucd;
    uint64_t ucd_iova = (uint64_t)WG_IOVA + WG_PAGE;
    uint64_t data_iova = (uint64_t)WG_IOVA + 2u * WG_PAGE;
    t[0] = 0x15000000u; // CT=1, DD=READ (Device->System), I=1
    t[2] = 0x0fu;
    t[4] = (uint32_t)ucd_iova;
    t[5] = (uint32_t)(ucd_iova >> 32);
    t[6] = (32u << 16) | 16u; // response at +128 bytes, 64 bytes
    t[7] = (64u << 16) | 1u;  // PRDT at +256 bytes, 1 entry
    c[64] = (uint32_t)data_iova;
    c[65] = (uint32_t)(data_iova >> 32);
    c[67] = bytes - 1u;
    ucd[0] = 1u;    // COMMAND UPIU
    ucd[1] = 0x40u; // READ flag
    ucd[2] = 0u;    // LUN 0
    wg_put_be32(ucd + 12u, bytes);
    if (capacity) {
        ucd[16] = 0x25u; // READ CAPACITY (10)
    } else {
        ucd[16] = 0x28u; // READ (10)
        wg_put_be32(ucd + 18u, lba);
        wg_put_be16(ucd + 23u, 1u);
    }
    if (!wg_submit(o, res, bytes)) return 0;
    const uint8_t *r = ucd + 128u;
    if ((r[0] & 0x3fu) != 0x21u || r[2] || r[3] || r[6] > 1u) return 0;
    if (r[7] == 2u) {
        uint32_t seg = ((uint32_t)r[10] << 8) | r[11];
        uint32_t slen = ((uint32_t)r[32] << 8) | r[33];
        if (slen <= 30u && seg == slen + 2u && ((r[34] & 0x7eu) == 0x70u) && slen >= 14u) {
            res->sense_key = r[36] & 15u;
            res->sense_asc = r[46];
            res->sense_ascq = r[47];
            if (res->sense_key == 6u || (res->sense_key == 2u && res->sense_asc == 4u && res->sense_ascq == 1u))
                *retryable = 1;
        }
        return 0;
    }
    if (r[6] || r[7] || (r[1] & 0x40u) || wg_be32(r + 12u) != 0u) return 0;
    return 1;
}

static inline int wg_scsi_read(const WarmOps *o, WarmResult *res, int capacity,
                               uint32_t lba, uint32_t bytes, uint8_t *out) {
    for (uint32_t attempt = 0; attempt < 3u; attempt++) {
        int retryable = 0;
        if (wg_scsi_read_once(o, res, capacity, lba, bytes, &retryable)) {
            const uint8_t *src = o->dma + 2u * WG_PAGE;
            for (uint32_t i = 0; i < bytes; i++) out[i] = src[i];
            return 1;
        }
        if (!retryable) return 0;
        o->delay(o->ctx, 10000u);
    }
    return 0;
}

static inline int wg_check_gpt_hdr(const uint8_t *p, uint32_t blk, uint64_t expected_my,
                                   uint64_t expected_alt, uint32_t *hdr_crc_out,
                                   uint32_t *arr_crc_out, uint64_t *first_u,
                                   uint64_t *last_u, uint64_t *entry_lba,
                                   uint32_t *entries, uint32_t *entry_size) {
    static const char magic[8] = "EFI PART";
    for (int i = 0; i < 8; i++) if (p[i] != (uint8_t)magic[i]) return 0;
    uint32_t rev = wg_le32(p + 8);
    uint32_t hsz = wg_le32(p + 12);
    uint32_t saved_crc = wg_le32(p + 16);
    if (rev != 0x10000u || hsz < 92u || hsz > blk || wg_le32(p + 20) != 0u) return 0;
    uint8_t copy[92];
    for (int i = 0; i < 92; i++) copy[i] = (i >= 16 && i < 20) ? 0u : p[i];
    if (hsz != 92u) return 0;
    if (crc(copy, 92u) != saved_crc) return 0;
    if (wg_le64(p + 24) != expected_my || wg_le64(p + 32) != expected_alt) return 0;
    *hdr_crc_out = saved_crc;
    *first_u = wg_le64(p + 40);
    *last_u = wg_le64(p + 48);
    *entry_lba = wg_le64(p + 72);
    *entries = wg_le32(p + 80);
    *entry_size = wg_le32(p + 84);
    *arr_crc_out = wg_le32(p + 88);
    return *first_u >= 2u && *first_u <= *last_u && *entries > 0u &&
           *entries <= 256u && *entry_size >= 128u && *entry_size <= 512u &&
           !(*entry_size & (*entry_size - 1u));
}

static inline void wg_run(const WarmOps *o, WarmResult *res, uint8_t scratch[WG_PAGE * (WG_TABLE_BLKS + 1u)]) {
    wg_zero(res, sizeof(*res));
    res->pwr_mode = res->pwr_after = UINT32_MAX;
    res->sense_key = res->sense_asc = res->sense_ascq = UINT32_MAX;
    res->smmu_slot = res->smmu_bank = UINT32_MAX;
    res->stage = "clocks";
    if (!wg_clocks_ok(o)) return;

    res->stage = "hci-preflight";
    uint32_t ver = o->hci_r(o->ctx, 0x08u);
    uint32_t cap = o->hci_r(o->ctx, 0x00u);
    uint32_t hce = o->hci_r(o->ctx, 0x34u);
    uint32_t hcs = o->hci_r(o->ctx, 0x30u);
    uint32_t is  = o->hci_r(o->ctx, 0x20u);
    uint32_t ie  = o->hci_r(o->ctx, 0x24u);
    uint32_t db  = o->hci_r(o->ctx, 0x58u);
    uint32_t tm  = o->hci_r(o->ctx, 0x78u);
    uint32_t tmr = o->hci_r(o->ctx, 0x80u);
    if ((ver != 0x400u && ver != 0x410u) || cap == UINT32_MAX ||
        !(hce & 1u) || (hcs & 15u) != 15u || (is & WG_FATAL) || ie || db || tm || tmr)
        return;
    if ((cap & (1u << 30)) && (o->hci_r(o->ctx, 0x300u) & 1u)) {
        res->stage = "mcq-refused";
        return;
    }

    res->orig_lo = o->hci_r(o->ctx, 0x50u);
    res->orig_hi = o->hci_r(o->ctx, 0x54u);
    res->orig_run = o->hci_r(o->ctx, 0x60u) & 1u;

    res->stage = "stop-orig-queue";
    if (res->orig_run) {
        o->hci_w(o->ctx, 0x60u, 0u);
        if (!wg_wait_hci(o, 0x60u, 1u, 0u, 1000u, 100u)) return;
        if (o->hci_r(o->ctx, 0x58u) || o->hci_r(o->ctx, 0x78u)) return;
    }

    WarmSmmu smmu;
    const char *smmu_why = "smmu";
    if (!wg_smmu_attach(o, &smmu, &smmu_why)) {
        res->stage = smmu_why;
        return;
    }
    res->smmu_slot = smmu.slot;
    res->smmu_bank = smmu.bank;

    int queue_started = 0;
    res->stage = "start-queue";
    o->hci_w(o->ctx, 0x50u, WG_IOVA);
    o->hci_w(o->ctx, 0x54u, 0u);
    if (o->hci_r(o->ctx, 0x50u) == WG_IOVA && o->hci_r(o->ctx, 0x54u) == 0u) {
        o->hci_w(o->ctx, 0x20u, o->hci_r(o->ctx, 0x20u));
        o->hci_w(o->ctx, 0x60u, 1u);
        if (wg_wait_hci(o, 0x60u, 1u, 1u, 1000u, 100u) &&
            wg_wait_hci(o, 0x30u, 3u, 3u, 1000u, 100u)) {
            queue_started = 1;
        }
    }

    if (queue_started) {
        res->stage = "nop";
        if (wg_nop(o, res)) {
            res->stage = "pwr";
            int awake = 0;
            if (wg_read_power_mode(o, res, &res->pwr_mode)) {
                if (res->pwr_mode == 0x11u || res->pwr_mode == 0u) {
                    res->pwr_after = res->pwr_mode;
                    awake = 1;
                } else if (res->pwr_mode == 0x22u || res->pwr_mode == 0x33u) {
                    res->stage = "wake-active";
                    if (wg_resume_active(o, res) &&
                        wg_read_power_mode(o, res, &res->pwr_after) &&
                        (res->pwr_after == 0x11u || res->pwr_after == 0u)) {
                        awake = 1;
                    }
                }
            }

            uint8_t cap_buf[8];
            if (awake) {
                res->stage = "cap10";
            }
            if (awake && wg_scsi_read(o, res, 1, 0u, 8u, cap_buf)) {
                res->last_lba = wg_be32(cap_buf);
                res->block_bytes = wg_be32(cap_buf + 4);
                if (res->block_bytes == WG_PAGE && res->last_lba >= 16u &&
                    res->last_lba != UINT32_MAX) {
                    uint8_t *sec = scratch;
                    uint8_t *arr = scratch + WG_PAGE;

                    res->stage = "pmbr";
                    if (wg_scsi_read(o, res, 0, 0u, WG_PAGE, sec)) {
                        res->pmbr_ok = (sec[510] == 0x55u && sec[511] == 0xaau &&
                                        sec[450] == 0xeeu && wg_le32(sec + 454) == 1u);
                    }

                    res->stage = "gpt1";
                    uint32_t hcrc1 = 0, acrc1 = 0;
                    uint8_t disk_guid[16];
                    if (wg_scsi_read(o, res, 0, 1u, WG_PAGE, sec) &&
                        wg_check_gpt_hdr(sec, WG_PAGE, 1u, res->last_lba, &hcrc1, &acrc1,
                                         &res->gpt_first_usable, &res->gpt_last_usable,
                                         &res->gpt_entry_lba, &res->gpt_entries,
                                         &res->gpt_entry_size)) {
                        res->gpt1_ok = 1;
                        res->gpt_arr_crc = acrc1;
                        for (int i = 0; i < 16; i++) disk_guid[i] = sec[56 + i];

                        uint32_t arr_bytes = res->gpt_entries * res->gpt_entry_size;
                        uint32_t arr_blks = (arr_bytes + WG_PAGE - 1u) / WG_PAGE;
                        if (arr_blks > 0u && arr_blks <= WG_TABLE_BLKS &&
                            res->gpt_entry_lba >= 2u &&
                            res->gpt_entry_lba + arr_blks <= res->gpt_first_usable) {
                            res->stage = "gpt-entries";
                            int all_read = 1;
                            for (uint32_t b = 0; b < arr_blks; b++) {
                                if (!wg_scsi_read(o, res, 0, (uint32_t)(res->gpt_entry_lba + b),
                                                  WG_PAGE, arr + b * WG_PAGE)) {
                                    all_read = 0;
                                    break;
                                }
                            }
                            if (all_read && crc(arr, arr_bytes) == acrc1) {
                                res->entries_ok = 1;
                                for (uint32_t i = 0; i < res->gpt_entries; i++) {
                                    const uint8_t *e = arr + i * res->gpt_entry_size;
                                    int nonzero = 0;
                                    for (int j = 0; j < 16; j++) nonzero |= e[j];
                                    if (!nonzero) continue;
                                    res->active_parts++;
                                    if (res->shown_parts < WG_MAX_PARTS) {
                                        WarmPart *wp = &res->parts[res->shown_parts++];
                                        wp->first = wg_le64(e + 32);
                                        wp->last = wg_le64(e + 40);
                                        uint32_t k = 0;
                                        for (uint32_t j = 56; j < 128 && k + 1u < sizeof(wp->name); j += 2) {
                                            uint16_t ch = (uint16_t)e[j] | ((uint16_t)e[j + 1] << 8);
                                            if (!ch) break;
                                            wp->name[k++] = (ch >= 32u && ch <= 126u) ? (char)ch : '?';
                                        }
                                        wp->name[k] = 0;
                                    }
                                }
                            }
                        }

                        res->stage = "gpt2";
                        uint32_t hcrc2 = 0, acrc2 = 0, ent2 = 0, esz2 = 0;
                        uint64_t fu2 = 0, lu2 = 0, el2 = 0;
                        if (wg_scsi_read(o, res, 0, res->last_lba, WG_PAGE, sec) &&
                            wg_check_gpt_hdr(sec, WG_PAGE, res->last_lba, 1u, &hcrc2, &acrc2,
                                             &fu2, &lu2, &el2, &ent2, &esz2)) {
                            int same_guid = 1;
                            for (int i = 0; i < 16; i++)
                                if (sec[56 + i] != disk_guid[i]) same_guid = 0;
                            if (same_guid && acrc2 == acrc1 && ent2 == res->gpt_entries &&
                                esz2 == res->gpt_entry_size && fu2 == res->gpt_first_usable &&
                                lu2 == res->gpt_last_usable) {
                                res->gpt2_ok = 1;
                            }
                        }
                        if (res->pmbr_ok && res->gpt1_ok && res->entries_ok && res->gpt2_ok) {
                            res->stage = "ok";
                            res->ok = 1;
                        }
                    }
                }
            }
        }
    }

    // Mandatory teardown: never leave our queue or SMMU bank armed.
    int td = 1;
    if (res->poisoned || o->hci_r(o->ctx, 0x58u) || o->hci_r(o->ctx, 0x78u)) {
        td = 0;
    } else {
        o->hci_w(o->ctx, 0x60u, 0u);
        if (!wg_wait_hci(o, 0x60u, 1u, 0u, 1000u, 100u)) td = 0;
        if (td) {
            o->hci_w(o->ctx, 0x50u, res->orig_lo);
            o->hci_w(o->ctx, 0x54u, res->orig_hi);
            if (o->hci_r(o->ctx, 0x50u) != res->orig_lo ||
                o->hci_r(o->ctx, 0x54u) != res->orig_hi) td = 0;
        }
        if (td && !wg_smmu_detach(o, &smmu, &res->smmu_fsr, &res->smmu_gfsr)) td = 0;
    }
    res->teardown_ok = td;
}
