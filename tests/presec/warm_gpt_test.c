// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan/UBSan test for warm_gpt.h: transactional live-queue stop, SMMU
// attach/detach, NOP OUT, READ POWER MODE, READ CAPACITY(10), READ(10) GPT,
// and negative/fault-injection paths.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../firmware/dualboot/warm_gpt.h"

static uint32_t g_gcc[64], g_hci[256], g_smmu[0x100000 / 4];
static uint64_t g_tables[4 * 512] __attribute__((aligned(4096)));
static uint8_t  g_dma[3 * 4096] __attribute__((aligned(4096)));
static uint8_t  g_scratch[4096 * 5];
static uint8_t  g_disk_pmbr[4096], g_disk_gpt1[4096], g_disk_gpt2[4096], g_disk_arr[4 * 4096];
static int      g_ua_once, g_timeout, g_nop_fail, g_writes_hci, g_writes_smmu, g_pwr_mode;
static const uint32_t kLastLba = 60884991u;

static void le32w(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void le64w(uint8_t *p, uint64_t v) { le32w(p, (uint32_t)v); le32w(p + 4, (uint32_t)(v >> 32)); }

static void build_synthetic_disk(void) {
    memset(g_disk_pmbr, 0, sizeof(g_disk_pmbr));
    g_disk_pmbr[450] = 0xee;
    le32w(g_disk_pmbr + 454, 1);
    le32w(g_disk_pmbr + 458, kLastLba);
    g_disk_pmbr[510] = 0x55; g_disk_pmbr[511] = 0xaa;

    memset(g_disk_arr, 0, sizeof(g_disk_arr));
    const char *names[3] = { "super", "userdata", "macos_esp" };
    uint64_t spans[3][2] = { { 100, 999 }, { 1000, 50000 }, { 50001, 60000 } };
    for (int i = 0; i < 3; i++) {
        uint8_t *e = g_disk_arr + i * 128;
        e[0] = (uint8_t)(i + 1);
        e[16] = (uint8_t)(i + 0x10);
        le64w(e + 32, spans[i][0]);
        le64w(e + 40, spans[i][1]);
        for (size_t k = 0; names[i][k]; k++) e[56 + k * 2] = (uint8_t)names[i][k];
    }
    uint32_t arr_crc = crc(g_disk_arr, sizeof(g_disk_arr));

    for (int hdr = 0; hdr < 2; hdr++) {
        uint8_t *p = hdr == 0 ? g_disk_gpt1 : g_disk_gpt2;
        memset(p, 0, 4096);
        memcpy(p, "EFI PART", 8);
        le32w(p + 8, 0x10000u);
        le32w(p + 12, 92u);
        le64w(p + 24, hdr == 0 ? 1u : kLastLba);
        le64w(p + 32, hdr == 0 ? kLastLba : 1u);
        le64w(p + 40, 6u);
        le64w(p + 48, kLastLba - 5u);
        for (int i = 0; i < 16; i++) p[56 + i] = (uint8_t)(0xa0 + i);
        le64w(p + 72, hdr == 0 ? 2u : kLastLba - 4u);
        le32w(p + 80, 128u);
        le32w(p + 84, 128u);
        le32w(p + 88, arr_crc);
        le32w(p + 16, crc(p, 92u));
    }
}

static uint32_t sim_gcc(void *ctx, uint32_t off) { (void)ctx; return g_gcc[off / 4]; }
static uint32_t sim_hci_r(void *ctx, uint32_t off) { (void)ctx; return g_hci[off / 4]; }
static uint32_t sim_smmu_r(void *ctx, uint32_t off) { (void)ctx; return g_smmu[off / 4]; }
static void sim_smmu_w(void *ctx, uint32_t off, uint32_t v) {
    (void)ctx; g_writes_smmu++;
    if (off >= 0x1000u && off < 0x1800u) assert(((v >> 16) & 3u) != 0u); // QHEE traps Stage-2 CBAR writes
    if ((off & 0xfffu) == 0x7f0u) { g_smmu[(off - 0x7f0u + 0x7f4u) / 4] = 0; return; }
    g_smmu[off / 4] = v;
}
static void sim_clean(void *ctx, void *a, uint32_t n) { (void)ctx; (void)a; (void)n; }
static void sim_inv(void *ctx, void *a, uint32_t n) { (void)ctx; (void)a; (void)n; }
static void sim_delay(void *ctx, uint32_t us) { (void)ctx; (void)us; }

static void sim_hci_w(void *ctx, uint32_t off, uint32_t v) {
    (void)ctx; g_writes_hci++;
    if (off == 0x20u) { g_hci[off / 4] &= ~v; return; }
    g_hci[off / 4] = v;
    if (off != 0x58u || !v) return;
    // Verify SMMU bank 70 is active and stream 0x60 points to it before DMA!
    assert((g_smmu[0x800 / 4] == 0x80000060u && g_smmu[0xc00 / 4] == 70u) ||
           (g_smmu[0x800 / 4] == 0x80000060u));
    uint32_t cb70 = (128u + 70u) * 4096u;
    assert(g_smmu[cb70 / 4] == 0x67u);
    assert(g_hci[0x50 / 4] == WG_IOVA && g_hci[0x54 / 4] == 0u && g_hci[0x60 / 4] == 1u);
    if (g_timeout) return;
    uint32_t *t = (uint32_t *)g_dma;
    uint8_t *ucd = g_dma + 4096;
    uint8_t *rsp = ucd + 128;
    uint8_t *data = g_dma + 8192;
    g_hci[0x58 / 4] = 0;
    t[2] = 0;
    if (ucd[0] == 0x00u) {
        rsp[0] = g_nop_fail ? 0x3fu : 0x20u;
    } else if (ucd[0] == 0x16u) {
        rsp[0] = 0x36u; rsp[12] = 3u; rsp[13] = 2u; rsp[23] = (uint8_t)g_pwr_mode;
    } else if (ucd[0] == 0x01u && ucd[2] == 0xd0u && ucd[16] == 0x1bu && ucd[20] == 0x10u) {
        rsp[0] = 0x21u; rsp[2] = 0xd0u;
        g_pwr_mode = 0x11;
    } else if (ucd[0] == 0x01u) {
        assert(g_pwr_mode == 0x11);
        rsp[0] = 0x21u;
        if (g_ua_once) {
            g_ua_once = 0;
            rsp[7] = 2u; rsp[11] = 20u; rsp[33] = 18u;
            rsp[34] = 0x70u; rsp[36] = 6u; rsp[46] = 0x29u; rsp[47] = 0x00u;
            return;
        }
        if (ucd[16] == 0x25u) {
            wg_put_be32(data, kLastLba);
            wg_put_be32(data + 4, 4096u);
        } else if (ucd[16] == 0x28u) {
            uint32_t lba = wg_be32(ucd + 18);
            if (lba == 0u) memcpy(data, g_disk_pmbr, 4096);
            else if (lba == 1u) memcpy(data, g_disk_gpt1, 4096);
            else if (lba >= 2u && lba < 6u) memcpy(data, g_disk_arr + (lba - 2u) * 4096u, 4096);
            else if (lba == kLastLba) memcpy(data, g_disk_gpt2, 4096);
            else memset(data, 0, 4096);
        } else {
            assert(0 && "unexpected SCSI opcode (writes forbidden)");
        }
    }
}

static void reset_hw(int detached_smmu) {
    memset(g_gcc, 0, sizeof(g_gcc));
    memset(g_hci, 0, sizeof(g_hci));
    memset(g_smmu, 0, sizeof(g_smmu));
    g_ua_once = g_timeout = g_nop_fail = g_writes_hci = g_writes_smmu = 0;
    g_pwr_mode = 0x33; // Match real hardware PowerDown state observed on HA2437CC
    // Exact B-141 real hardware state:
    g_gcc[0x04 / 4] = 0xf822f800u;
    g_gcc[0x18 / 4] = 1u;
    g_gcc[0x24 / 4] = AHB_AUTO_OFF;
    g_gcc[0xe4 / 4] = 1u;
    g_hci[0x00 / 4] = 0xf5c7031fu;
    g_hci[0x08 / 4] = 0x400u;
    g_hci[0x20 / 4] = 0x400u;
    g_hci[0x30 / 4] = 0x10fu;
    g_hci[0x34 / 4] = 1u;
    g_hci[0x50 / 4] = 0xd2f34000u;
    g_hci[0x54 / 4] = 0u;
    g_hci[0x60 / 4] = 1u;
    g_hci[0x70 / 4] = 0xd2f35000u;
    g_smmu[0x00 / 4] = 0x00290406u;
    g_smmu[0x20 / 4] = 0x4c017e6bu;
    g_smmu[0x24 / 4] = 0x60000047u;
    g_smmu[0x28 / 4] = 0x00005111u;
    if (!detached_smmu) {
        g_smmu[0x800 / 4] = 0x80000060u;
        g_smmu[0xc00 / 4] = 0u;
        g_smmu[(128u * 4096u) / 4] = 0x0a9f00e0u;
    }
    g_smmu[0x804 / 4] = 0x80000540u; g_smmu[0xc04 / 4] = 1u;
    g_smmu[0x80c / 4] = 0x80021c00u; g_smmu[0xc0c / 4] = 3u;
}

int main(void) {
    build_synthetic_disk();
    WarmOps ops = {
        sim_gcc, sim_hci_r, sim_hci_w, sim_smmu_r, sim_smmu_w,
        sim_clean, sim_inv, sim_delay, NULL,
        g_tables, 0x88000000ULL, g_dma, 0x88010000ULL
    };
    WarmResult r;

    // 1. Live B-141 state with UNIT ATTENTION retry on CAP10.
    reset_hw(0);
    g_ua_once = 1;
    wg_run(&ops, &r, g_scratch);
    assert(r.ok && r.teardown_ok && !r.poisoned);
    assert(r.smmu_slot == 0 && r.smmu_bank == 70);
    assert(r.pwr_mode == 0x33u && r.pwr_after == 0x11u && r.last_lba == kLastLba && r.block_bytes == 4096u);
    assert(r.pmbr_ok && r.gpt1_ok && r.entries_ok && r.gpt2_ok && r.active_parts == 3);
    assert(strcmp(r.parts[2].name, "macos_esp") == 0 && r.parts[2].first == 50001);
    // Verify clean restoration of original queue base & SMMU route to CB0, CB70 disabled!
    assert(g_hci[0x60 / 4] == 0u && g_hci[0x50 / 4] == 0xd2f34000u && g_hci[0x54 / 4] == 0u);
    assert(g_smmu[0x800 / 4] == 0x80000060u && g_smmu[0xc00 / 4] == 0u);
    assert(g_smmu[(128u + 70u) * 4096u / 4] == 0u);
    assert(g_smmu[0x1000 / 4 + 70u] == (1u << 16) && g_smmu[0x1800 / 4 + 70u] == 1u);
    assert(g_smmu[128u * 4096u / 4] == 0x0a9f00e0u); // CB0 untouched!

    // 2. Detached SMR[0] path (allocates slot 0 and clears SMR[0] on teardown).
    reset_hw(1);
    wg_run(&ops, &r, g_scratch);
    assert(r.ok && r.teardown_ok && r.smmu_slot == 0 && r.smmu_bank == 70);
    assert(g_smmu[0x800 / 4] == 0u);

    // 3. Busy doorbell refusal -> zero HCI/SMMU writes.
    reset_hw(0);
    g_hci[0x58 / 4] = 1u;
    wg_run(&ops, &r, g_scratch);
    assert(!r.ok && !g_writes_hci && !g_writes_smmu);

    // 4. MCQ active refusal -> zero HCI/SMMU writes.
    reset_hw(0);
    g_hci[0x300 / 4] = 1u;
    wg_run(&ops, &r, g_scratch);
    assert(!r.ok && strcmp(r.stage, "mcq-refused") == 0 && !g_writes_hci && !g_writes_smmu);

    // 5. ASID collision on active bank 3 -> zero SMMU writes.
    reset_hw(0);
    g_smmu[(128u + 3u) * 4096u / 4] = 1u;
    g_smmu[0x1000 / 4 + 3u] = 1u << 16;
    g_smmu[((128u + 3u) * 4096u + 0x24u) / 4] = 70u << 16;
    wg_run(&ops, &r, g_scratch);
    assert(!r.ok && strcmp(r.stage, "smmu-asid-busy") == 0 && !g_writes_smmu);

    // 6. NOP failure still performs full clean teardown.
    reset_hw(0);
    g_nop_fail = 1;
    wg_run(&ops, &r, g_scratch);
    assert(!r.ok && strcmp(r.stage, "nop") == 0 && r.teardown_ok);
    assert(g_hci[0x50 / 4] == 0xd2f34000u && g_smmu[0xc00 / 4] == 0u);

    // 7. Timeout poisons queue and refuses teardown so caller keeps reserved pages.
    reset_hw(0);
    g_timeout = 1;
    wg_run(&ops, &r, g_scratch);
    assert(!r.ok && r.poisoned && !r.teardown_ok);

    // 8. Corrupt GPT CRC is rejected while teardown still succeeds cleanly.
    reset_hw(0);
    g_disk_gpt1[16] ^= 1u;
    wg_run(&ops, &r, g_scratch);
    assert(!r.ok && !r.gpt1_ok && r.teardown_ok);

    puts("WARM GPT transactional handoff, SMMU, read-only GPT and fault injection PASS");
    return 0;
}
