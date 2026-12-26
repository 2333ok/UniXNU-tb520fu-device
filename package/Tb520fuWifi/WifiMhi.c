/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuWifi. */
#include "WifiMhi.h"

static uint32_t rd(Tb520fuWifiMhi *m, uint32_t reg) { return m->io.read(m->io.ctx, reg); }
static void wr(Tb520fuWifiMhi *m, uint32_t reg, uint32_t value) { m->io.write(m->io.ctx, reg, value); }

int tb520fu_wifi_mhi_open(Tb520fuWifiMhi *m, const Tb520fuWifiMhiIo *io)
{
    if (!m || !io || !io->read || !io->write) return -1;
    for (unsigned i = 0; i < sizeof *m; ++i) ((uint8_t *)m)[i] = 0;
    m->io = *io;
    m->reglen = io->read(io->ctx, TB520FU_WIFI_MHI_REGLEN);
    m->bhi = rd(m, TB520FU_WIFI_MHI_BHIOFF);
    m->bhie = rd(m, TB520FU_WIFI_MHI_BHIEOFF);
    /* On WCN7850 hardware (v42 probe: reglen=0x100, bhi=0x100, bhie=0x224), MHIREGLEN reports only
     * the core MHI register block length (0x100); BHI and BHIe sit immediately after it inside BAR0.
     * Bound BHI/BHIe against the BAR0 MHI window (0x10000), not against MHIREGLEN. */
    const uint32_t window_bytes = 0x10000u;
    const int good = m->reglen >= 0x100u && m->reglen <= 0x100000u &&
                     m->bhi >= 0x100u && m->bhi <= window_bytes - TB520FU_WIFI_MHI_BHI_ERRCODE - 4u &&
                     m->bhie >= 0x100u && m->bhie <= window_bytes - TB520FU_WIFI_MHI_BHIE_TXVECSTATUS - 4u &&
                     !(m->bhi & 3u) && !(m->bhie & 3u);
    if (!good) {
        m->phase = TB520FU_WIFI_MHI_FAILED;
        m->error = TB520FU_WIFI_MHI_ERR_LAYOUT;
        return -1;
    }
    m->phase = TB520FU_WIFI_MHI_IDLE;
    return 0;
}

uint32_t tb520fu_wifi_mhi_ee(Tb520fuWifiMhi *m) { return m->ee = rd(m, m->bhi + TB520FU_WIFI_MHI_BHI_EXECENV); }
uint32_t tb520fu_wifi_mhi_state(Tb520fuWifiMhi *m)
{
    return m->state = (rd(m, TB520FU_WIFI_MHI_STATUS) >> TB520FU_WIFI_MHI_STATE_SHIFT) & 0xffu;
}

static uint32_t fail(Tb520fuWifiMhi *m, uint32_t error)
{
    m->failed_phase = m->phase;
    m->error = error;
    m->phase = TB520FU_WIFI_MHI_FAILED;
    return m->phase;
}

static uint32_t start_sbl(Tb520fuWifiMhi *m)
{
    wr(m, m->bhi + TB520FU_WIFI_MHI_BHI_INTVEC, m->msi_vector); /* a reset clears it */
    wr(m, m->bhi + TB520FU_WIFI_MHI_BHI_IMGADDR_HIGH, (uint32_t)(m->sbl_addr >> 32));
    wr(m, m->bhi + TB520FU_WIFI_MHI_BHI_IMGADDR_LOW, (uint32_t)m->sbl_addr);
    wr(m, m->bhi + TB520FU_WIFI_MHI_BHI_IMGSIZE, m->sbl_size);
    wr(m, m->bhi + TB520FU_WIFI_MHI_BHI_IMGTXDB, m->seq);
    m->phase = TB520FU_WIFI_MHI_SBL_LOADING;
    return m->phase;
}

uint32_t tb520fu_wifi_mhi_begin(Tb520fuWifiMhi *m, uint32_t msi_vector, uint64_t sbl_addr, uint32_t sbl_size,
                                uint64_t table_addr, uint32_t table_size, uint32_t seq)
{
    if (m->phase != TB520FU_WIFI_MHI_IDLE) return fail(m, TB520FU_WIFI_MHI_ERR_STATE);
    m->msi_vector = msi_vector;
    m->sbl_addr = sbl_addr;
    m->sbl_size = sbl_size;
    m->table_addr = table_addr;
    m->table_size = table_size;
    m->seq = seq & TB520FU_WIFI_MHI_SEQ_MASK;
    if (!m->seq) m->seq = 1;
    const uint32_t ee = tb520fu_wifi_mhi_ee(m);
    if (ee != TB520FU_WIFI_EE_PBL && ee != TB520FU_WIFI_EE_EDL) return fail(m, TB520FU_WIFI_MHI_ERR_NOT_PBL);
    const uint32_t status = rd(m, TB520FU_WIFI_MHI_STATUS);
    m->state = (status >> TB520FU_WIFI_MHI_STATE_SHIFT) & 0xffu;
    wr(m, m->bhi + TB520FU_WIFI_MHI_BHI_INTVEC, msi_vector);
    if ((status & TB520FU_WIFI_MHI_STATUS_SYSERR) || m->state == TB520FU_WIFI_MHI_STATE_SYSERR) {
        wr(m, TB520FU_WIFI_MHI_CTRL, TB520FU_WIFI_MHI_CTRL_RESET);
        m->phase = TB520FU_WIFI_MHI_RESETTING;
        return m->phase;
    }
    return start_sbl(m);
}

static uint32_t start_image(Tb520fuWifiMhi *m)
{
    m->seq = (m->seq + 1) & TB520FU_WIFI_MHI_SEQ_MASK;
    if (!m->seq) m->seq = 1;
    wr(m, m->bhie + TB520FU_WIFI_MHI_BHIE_TXVECADDR_HIGH, (uint32_t)(m->table_addr >> 32));
    wr(m, m->bhie + TB520FU_WIFI_MHI_BHIE_TXVECADDR_LOW, (uint32_t)m->table_addr);
    wr(m, m->bhie + TB520FU_WIFI_MHI_BHIE_TXVECSIZE, m->table_size);
    wr(m, m->bhie + TB520FU_WIFI_MHI_BHIE_TXVECDB, m->seq);
    m->phase = TB520FU_WIFI_MHI_IMAGE_LOADING;
    return m->phase;
}

uint32_t tb520fu_wifi_mhi_step(Tb520fuWifiMhi *m)
{
    if (m->phase == TB520FU_WIFI_MHI_IDLE || m->phase == TB520FU_WIFI_MHI_DONE ||
        m->phase == TB520FU_WIFI_MHI_FAILED || m->phase == TB520FU_WIFI_MHI_NEED_CONTEXTS) return m->phase;
    const uint32_t status = rd(m, TB520FU_WIFI_MHI_STATUS);
    if (status == 0xffffffffu) return m->phase; /* the link is retraining while the boot loader starts */
    m->state = (status >> TB520FU_WIFI_MHI_STATE_SHIFT) & 0xffu;
    if (m->phase == TB520FU_WIFI_MHI_RESETTING) {
        if (rd(m, TB520FU_WIFI_MHI_CTRL) & TB520FU_WIFI_MHI_CTRL_RESET) return m->phase;
        return start_sbl(m);
    }
    const uint32_t ee = tb520fu_wifi_mhi_ee(m);
    if (ee == TB520FU_WIFI_EE_RDDM) return fail(m, TB520FU_WIFI_MHI_ERR_RDDM);
    if ((status & TB520FU_WIFI_MHI_STATUS_SYSERR) || m->state == TB520FU_WIFI_MHI_STATE_SYSERR)
        return fail(m, TB520FU_WIFI_MHI_ERR_SYSERR);
    switch (m->phase) {
    case TB520FU_WIFI_MHI_SBL_LOADING: {
        const uint32_t bhi = rd(m, m->bhi + TB520FU_WIFI_MHI_BHI_STATUS);
        m->last_status = bhi;
        if (bhi == 0xffffffffu) return m->phase;
        if (bhi >> 30 == TB520FU_WIFI_MHI_XFER_ERROR) {
            m->errcode = rd(m, m->bhi + TB520FU_WIFI_MHI_BHI_ERRCODE);
            return fail(m, TB520FU_WIFI_MHI_ERR_BHI);
        }
        if (bhi >> 30 != TB520FU_WIFI_MHI_XFER_SUCCESS) return m->phase;
        m->phase = TB520FU_WIFI_MHI_WAIT_READY;
        return tb520fu_wifi_mhi_step(m);
    }
    case TB520FU_WIFI_MHI_WAIT_READY:
        if ((rd(m, TB520FU_WIFI_MHI_CTRL) & TB520FU_WIFI_MHI_CTRL_RESET) ||
            !(status & TB520FU_WIFI_MHI_STATUS_READY)) return m->phase;
        m->phase = TB520FU_WIFI_MHI_NEED_CONTEXTS;
        return m->phase;
    case TB520FU_WIFI_MHI_WAIT_SBL:
        if (ee == TB520FU_WIFI_EE_AMSS || ee == TB520FU_WIFI_EE_WFW) {
            m->phase = TB520FU_WIFI_MHI_DONE; /* the device already had the full image */
            return m->phase;
        }
        if (ee != TB520FU_WIFI_EE_SBL) return m->phase;
        return start_image(m);
    case TB520FU_WIFI_MHI_IMAGE_LOADING: {
        const uint32_t tx = rd(m, m->bhie + TB520FU_WIFI_MHI_BHIE_TXVECSTATUS);
        m->last_status = tx;
        if ((tx & TB520FU_WIFI_MHI_SEQ_MASK) != m->seq) return m->phase;
        if (tx >> 30 == TB520FU_WIFI_MHI_XFER_ERROR) return fail(m, TB520FU_WIFI_MHI_ERR_BHIE);
        if (tx >> 30 != TB520FU_WIFI_MHI_XFER_SUCCESS) return m->phase;
        m->phase = TB520FU_WIFI_MHI_WAIT_MISSION;
        return tb520fu_wifi_mhi_step(m);
    }
    case TB520FU_WIFI_MHI_WAIT_MISSION:
        if (ee == TB520FU_WIFI_EE_AMSS || ee == TB520FU_WIFI_EE_WFW) m->phase = TB520FU_WIFI_MHI_DONE;
        return m->phase;
    default:
        return m->phase;
    }
}

uint32_t tb520fu_wifi_mhi_contexts_done(Tb520fuWifiMhi *m)
{
    if (m->phase != TB520FU_WIFI_MHI_NEED_CONTEXTS) return fail(m, TB520FU_WIFI_MHI_ERR_STATE);
    wr(m, TB520FU_WIFI_MHI_CTRL,
       (rd(m, TB520FU_WIFI_MHI_CTRL) & ~(0xffu << TB520FU_WIFI_MHI_STATE_SHIFT) & ~TB520FU_WIFI_MHI_CTRL_RESET) |
           (uint32_t)TB520FU_WIFI_MHI_STATE_M0 << TB520FU_WIFI_MHI_STATE_SHIFT);
    m->phase = TB520FU_WIFI_MHI_WAIT_SBL;
    return tb520fu_wifi_mhi_step(m);
}

uint32_t tb520fu_wifi_mhi_timeout(Tb520fuWifiMhi *m)
{
    if (m->phase == TB520FU_WIFI_MHI_IDLE || m->phase == TB520FU_WIFI_MHI_DONE ||
        m->phase == TB520FU_WIFI_MHI_FAILED) return m->phase;
    if (m->phase == TB520FU_WIFI_MHI_SBL_LOADING) m->errcode = rd(m, m->bhi + TB520FU_WIFI_MHI_BHI_ERRCODE);
    return fail(m, TB520FU_WIFI_MHI_ERR_TIMEOUT);
}

uint32_t tb520fu_wifi_bhie_table(Tb520fuWifiBhieEntry *table, uint32_t count, const uint64_t *addresses,
                                 uint32_t image_size, uint32_t segment_size)
{
    if (!table || !addresses || !segment_size || !image_size) return 0;
    const uint32_t needed = 1u + (image_size - 1u) / segment_size;
    if (needed > count) return 0;
    for (uint32_t i = 0; i < needed; ++i) {
        const uint32_t left = image_size - i * segment_size;
        table[i].address = addresses[i];
        table[i].size = left < segment_size ? left : segment_size;
    }
    return needed;
}

/* ---- context array and rings ---- */

int tb520fu_wifi_mhi_plan_make(uint64_t iova, Tb520fuWifiMhiPlan *plan)
{
    if (!plan) return 0;
    for (unsigned i = 0; i < sizeof *plan; ++i) ((uint8_t *)plan)[i] = 0;
    const uint32_t ch_off = 0;
    const uint32_t ev_off = ch_off + TB520FU_WIFI_MHI_CHANNELS * TB520FU_WIFI_MHI_CTX_BYTES;
    const uint32_t cmd_off = ev_off + TB520FU_WIFI_MHI_EVENTS * TB520FU_WIFI_MHI_CTX_BYTES;
    uint32_t ring = (cmd_off + TB520FU_WIFI_MHI_CTX_BYTES + 4095u) & ~4095u;
    plan->ch_off = ch_off;
    plan->ev_off = ev_off;
    plan->cmd_off = cmd_off;
    plan->ring_off = ring;
    for (unsigned i = 0; i < TB520FU_WIFI_MHI_EVENTS; ++i) {
        const uint32_t elems = i == 0 ? TB520FU_WIFI_MHI_EV0_ELEMS : TB520FU_WIFI_MHI_EV1_ELEMS;
        plan->ev_bytes[i] = elems * TB520FU_WIFI_MHI_ELEM_BYTES;
        plan->ev_base[i] = iova + ring;
        ring += plan->ev_bytes[i];
    }
    plan->cmd_base = iova + ring;
    plan->cmd_bytes = TB520FU_WIFI_MHI_CMD_ELEMS * TB520FU_WIFI_MHI_ELEM_BYTES;
    ring += plan->cmd_bytes;
    plan->total_bytes = (ring + 4095u) & ~4095u;
    return 1;
}

static void put32(uint8_t *buffer, uint32_t at, uint32_t value)
{
    buffer[at + 0] = (uint8_t)value;
    buffer[at + 1] = (uint8_t)(value >> 8);
    buffer[at + 2] = (uint8_t)(value >> 16);
    buffer[at + 3] = (uint8_t)(value >> 24);
}

static void put64(uint8_t *buffer, uint32_t at, uint64_t value)
{
    put32(buffer, at, (uint32_t)value);
    put32(buffer, at + 4, (uint32_t)(value >> 32));
}

int tb520fu_wifi_mhi_contexts(uint8_t *buffer, uint32_t bytes, uint64_t iova, uint32_t msi_vector,
                              const Tb520fuWifiMhiPlan *plan)
{
    if (!buffer || !plan || bytes < plan->total_bytes) return 0;
    for (unsigned i = 0; i < bytes; ++i) buffer[i] = 0;
    for (unsigned i = 0; i < TB520FU_WIFI_MHI_EVENTS; ++i) {
        const uint32_t at = plan->ev_off + i * TB520FU_WIFI_MHI_CTX_BYTES;
        put32(buffer, at + TB520FU_WIFI_MHI_CTX_MODERATION, i == 0 ? 0u : (1u << 16));
        put32(buffer, at + TB520FU_WIFI_MHI_CTX_TYPE, TB520FU_WIFI_MHI_ER_TYPE_VALID);
        put32(buffer, at + TB520FU_WIFI_MHI_CTX_MSIVEC, msi_vector + i);
        put64(buffer, at + TB520FU_WIFI_MHI_CTX_BASE, plan->ev_base[i]);
        put64(buffer, at + TB520FU_WIFI_MHI_CTX_LEN, plan->ev_bytes[i]);
        put64(buffer, at + TB520FU_WIFI_MHI_CTX_RP, plan->ev_base[i]);
        put64(buffer, at + TB520FU_WIFI_MHI_CTX_WP + 0, plan->ev_base[i] + plan->ev_bytes[i] - TB520FU_WIFI_MHI_ELEM_BYTES);
    }
    const uint32_t cmd = plan->cmd_off;
    put64(buffer, cmd + TB520FU_WIFI_MHI_CTX_BASE, plan->cmd_base);
    put64(buffer, cmd + TB520FU_WIFI_MHI_CTX_LEN, plan->cmd_bytes);
    put64(buffer, cmd + TB520FU_WIFI_MHI_CTX_RP, plan->cmd_base);
    put64(buffer, cmd + TB520FU_WIFI_MHI_CTX_WP, plan->cmd_base);
    (void)iova; /* the plan already carries device addresses; kept for symmetry with the register builder */
    return 1;
}
