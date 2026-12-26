// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuWifi. */
#include "../package/Tb520fuWifi/WifiMhi.h"
#include <assert.h>
#include <string.h>
#define CHECK(expr, msg) assert((expr) && (msg))
/* ---- MHI boot phases against a register file ---- */
struct FakeMhi {
    uint32_t regs[0x400];
    uint32_t writes;
};

static uint32_t fakeRead(void *ctx, uint32_t reg)
{
    struct FakeMhi *fake = ctx;
    return reg < sizeof(fake->regs) ? fake->regs[reg / 4] : 0xffffffffu;
}

static void fakeWrite(void *ctx, uint32_t reg, uint32_t value)
{
    struct FakeMhi *fake = ctx;
    if (reg < sizeof(fake->regs)) {
        fake->regs[reg / 4] = value;
        ++fake->writes;
    }
}

static void testMhiBoot(void)
{
    struct FakeMhi fake = {0};
    Tb520fuWifiMhiIo io = { &fake, fakeRead, fakeWrite };
    Tb520fuWifiMhi mhi;
    fake.regs[TB520FU_WIFI_MHI_REGLEN / 4] = 0x400; /* 1 KiB register file */
    fake.regs[TB520FU_WIFI_MHI_BHIOFF / 4] = 0x100;
    fake.regs[TB520FU_WIFI_MHI_BHIEOFF / 4] = 0x200;
    fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_EXECENV) / 4] = TB520FU_WIFI_EE_PBL;
    CHECK(tb520fu_wifi_mhi_open(&mhi, &io) == 0 && mhi.bhi == 0x100 && mhi.bhie == 0x200,
          "MHI layout read from BHIOFF/BHIEOFF");
    CHECK(tb520fu_wifi_mhi_ee(&mhi) == TB520FU_WIFI_EE_PBL, "execution environment read");
    CHECK(tb520fu_wifi_mhi_state(&mhi) == TB520FU_WIFI_MHI_STATE_RESET, "reset state");

    uint32_t phase = tb520fu_wifi_mhi_begin(&mhi, 0, 0x30000000u, 0x40000u, 0x31000000u, 0x30u, 1);
    CHECK(phase == TB520FU_WIFI_MHI_SBL_LOADING, "begin starts the BHI image");
    CHECK(fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_IMGADDR_LOW) / 4] == 0x30000000u &&
          fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_IMGSIZE) / 4] == 0x40000u &&
          fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_IMGTXDB) / 4] == 1,
          "BHI image address/size/doorbell written");

    fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_STATUS) / 4] = 2u << 30; /* transfer success */
    fake.regs[TB520FU_WIFI_MHI_CTRL / 4] = 0;
    fake.regs[TB520FU_WIFI_MHI_STATUS / 4] = TB520FU_WIFI_MHI_STATUS_READY;
    phase = tb520fu_wifi_mhi_step(&mhi);
    CHECK(phase == TB520FU_WIFI_MHI_NEED_CONTEXTS, "BHI success leads to the context hand-off");

    phase = tb520fu_wifi_mhi_contexts_done(&mhi);
    CHECK(phase == TB520FU_WIFI_MHI_WAIT_SBL, "M0 requested, waiting for the SBL");
    fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_EXECENV) / 4] = TB520FU_WIFI_EE_SBL;
    phase = tb520fu_wifi_mhi_step(&mhi);
    CHECK(phase == TB520FU_WIFI_MHI_IMAGE_LOADING, "SBL present starts the BHIe image");
    CHECK(fake.regs[(0x200 + TB520FU_WIFI_MHI_BHIE_TXVECADDR_LOW) / 4] == 0x31000000u &&
          fake.regs[(0x200 + TB520FU_WIFI_MHI_BHIE_TXVECSIZE) / 4] == 0x30u,
          "BHIe vector table address/size written");
    CHECK(fake.regs[(0x200 + TB520FU_WIFI_MHI_BHIE_TXVECDB) / 4] == 2, "BHIe doorbell carries the second sequence");

    fake.regs[(0x200 + TB520FU_WIFI_MHI_BHIE_TXVECSTATUS) / 4] = (2u << 30) | 2u;
    phase = tb520fu_wifi_mhi_step(&mhi);
    CHECK(phase == TB520FU_WIFI_MHI_WAIT_MISSION, "BHIe success waits for mission mode");
    fake.regs[(0x100 + TB520FU_WIFI_MHI_BHI_EXECENV) / 4] = TB520FU_WIFI_EE_AMSS;
    phase = tb520fu_wifi_mhi_step(&mhi);
    CHECK(phase == TB520FU_WIFI_MHI_DONE, "AMSS environment = mission mode");

    /* Only boot environments may start a fresh transfer. */
    struct FakeMhi already = {0};
    already.regs[TB520FU_WIFI_MHI_REGLEN / 4] = 0x400;
    already.regs[TB520FU_WIFI_MHI_BHIOFF / 4] = 0x100;
    already.regs[TB520FU_WIFI_MHI_BHIEOFF / 4] = 0x200;
    already.regs[(0x100 + TB520FU_WIFI_MHI_BHI_EXECENV) / 4] = TB520FU_WIFI_EE_AMSS;
    already.regs[TB520FU_WIFI_MHI_STATUS / 4] = TB520FU_WIFI_MHI_STATUS_READY;
    Tb520fuWifiMhi second;
    Tb520fuWifiMhiIo io2 = { &already, fakeRead, fakeWrite };
    CHECK(tb520fu_wifi_mhi_open(&second, &io2) == 0, "second MHI opens");
    CHECK(tb520fu_wifi_mhi_begin(&second, 0, 0x30000000u, 0x40000u, 0x31000000u, 0x30u, 3) ==
          TB520FU_WIFI_MHI_FAILED && second.error == TB520FU_WIFI_MHI_ERR_NOT_PBL, "AMSS device is not a boot target");
    already.regs[(0x100 + TB520FU_WIFI_MHI_BHI_EXECENV) / 4] = 5; /* passthrough: not a boot environment */
    Tb520fuWifiMhi third;
    Tb520fuWifiMhiIo io3 = { &already, fakeRead, fakeWrite };
    CHECK(tb520fu_wifi_mhi_open(&third, &io3) == 0, "third MHI opens");
    CHECK(tb520fu_wifi_mhi_begin(&third, 0, 0x30000000u, 0x40000u, 0x31000000u, 0x30u, 1) ==
          TB520FU_WIFI_MHI_FAILED && third.error == TB520FU_WIFI_MHI_ERR_NOT_PBL,
          "passthrough EE refused");

    /* The board places BHI and BHIe after the core block, inside BAR0. */
    struct FakeMhi layout = {0};
    layout.regs[TB520FU_WIFI_MHI_REGLEN / 4] = 0x100;
    layout.regs[TB520FU_WIFI_MHI_BHIOFF / 4] = 0x100;
    layout.regs[TB520FU_WIFI_MHI_BHIEOFF / 4] = 0x224;
    Tb520fuWifiMhiIo io4 = { &layout, fakeRead, fakeWrite };
    Tb520fuWifiMhi fourth;
    CHECK(tb520fu_wifi_mhi_open(&fourth, &io4) == 0, "WCN7850 BHI outside the core block accepted");
    layout.regs[TB520FU_WIFI_MHI_BHIOFF / 4] = 0x10000u;
    CHECK(tb520fu_wifi_mhi_open(&fourth, &io4) == -1 && fourth.error == TB520FU_WIFI_MHI_ERR_LAYOUT,
          "BHI outside the BAR0 MHI window refused");
    layout.regs[TB520FU_WIFI_MHI_BHIOFF / 4] = 0x100u;
    layout.regs[TB520FU_WIFI_MHI_BHIEOFF / 4] = 0xfffffffcu;
    CHECK(tb520fu_wifi_mhi_open(&fourth, &io4) == -1 && fourth.error == TB520FU_WIFI_MHI_ERR_LAYOUT,
          "BHIe offset cannot wrap the BAR0 bounds check");
}

static void faults(void)
{
    const unsigned errors[] = {TB520FU_WIFI_MHI_ERR_TIMEOUT, TB520FU_WIFI_MHI_ERR_RDDM,
                               TB520FU_WIFI_MHI_ERR_SYSERR, TB520FU_WIFI_MHI_ERR_BHI};
    for (unsigned i = 0; i < 4; ++i) {
        struct FakeMhi f = {0};
        Tb520fuWifiMhiIo io = {&f, fakeRead, fakeWrite};
        Tb520fuWifiMhi m;
        f.regs[0] = 0x100;
        f.regs[TB520FU_WIFI_MHI_BHIOFF/4] = 0x100;
        f.regs[TB520FU_WIFI_MHI_BHIEOFF/4] = 0x224;
        assert(tb520fu_wifi_mhi_open(&m, &io) == 0);
        assert(tb520fu_wifi_mhi_begin(&m, 0, 0x98010000, 524288, 0x98008000, 192, 1)
               == TB520FU_WIFI_MHI_SBL_LOADING);
        if (!i) tb520fu_wifi_mhi_timeout(&m);
        if (i == 1) f.regs[(m.bhi + TB520FU_WIFI_MHI_BHI_EXECENV)/4] = TB520FU_WIFI_EE_RDDM;
        if (i == 2) f.regs[TB520FU_WIFI_MHI_STATUS/4] = TB520FU_WIFI_MHI_STATUS_SYSERR;
        if (i == 3) f.regs[(m.bhi + TB520FU_WIFI_MHI_BHI_STATUS)/4] = 3u << 30;
        assert(tb520fu_wifi_mhi_step(&m) == TB520FU_WIFI_MHI_FAILED && m.error == errors[i]);
        assert(m.failed_phase == TB520FU_WIFI_MHI_SBL_LOADING);
    }
}

int main(void)
{
    testMhiBoot();
    faults();
    Tb520fuWifiBhieEntry table[12];
    uint64_t addrs[12];
    for (unsigned i = 0; i < 12; ++i) addrs[i] = 0x98010000 + (i << 19);
    assert(!tb520fu_wifi_bhie_table(table, 11, addrs, 6090816, 524288));
    assert(!tb520fu_wifi_bhie_table(table, 12, addrs, UINT32_MAX, 524288));
    assert(tb520fu_wifi_bhie_table(table, 12, addrs, 6090816, 524288) == 12);
    assert(table[11].address + table[11].size == addrs[0] + 6090816);
    Tb520fuWifiMhiPlan p;
    uint8_t ctx[16384];
    assert(tb520fu_wifi_mhi_plan_make(0x98004000, &p));
    assert(!tb520fu_wifi_mhi_contexts(ctx, p.total_bytes - 1, 0x98004000, 1, &p));
    assert(tb520fu_wifi_mhi_contexts(ctx, sizeof ctx, 0x98004000, 1, &p));
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t wp;
        unsigned off = p.ev_off + i * TB520FU_WIFI_MHI_CTX_BYTES;
        assert(ctx[off + TB520FU_WIFI_MHI_CTX_MSIVEC] == 1 + i);
        memcpy(&wp, ctx + off + TB520FU_WIFI_MHI_CTX_WP, sizeof wp);
        assert(wp + 16 == p.ev_base[i] + p.ev_bytes[i]);
    }
}
