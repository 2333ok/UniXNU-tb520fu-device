/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuWifi. */
/* MHI 1.0 bring-up for the WCN7850, as a state machine the kernel thread drives plus pure builders for the context
 * array, command/event rings and the BHIe segment table. The state machine follows UniXNU-sheng's MhiBoot.c
 * (BSD-2-Clause-Patent, hardware-verified on the same WCN7850 IP); the context/ring layout follows ath12k's mhi.h and
 * the register writes sheng's WifiProbe.cpp uses. Everything here is MMIO-free: the caller supplies read/write. */
#ifndef TB520FU_WIFI_MHI_H
#define TB520FU_WIFI_MHI_H

#include <stdint.h>

#include "WifiRegs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    uint32_t (*read)(void *ctx, uint32_t reg);
    void (*write)(void *ctx, uint32_t reg, uint32_t value);
} Tb520fuWifiMhiIo;

enum {
    TB520FU_WIFI_MHI_IDLE = 0,
    TB520FU_WIFI_MHI_RESETTING,
    TB520FU_WIFI_MHI_SBL_LOADING,
    TB520FU_WIFI_MHI_WAIT_READY,
    TB520FU_WIFI_MHI_NEED_CONTEXTS,
    TB520FU_WIFI_MHI_WAIT_SBL,
    TB520FU_WIFI_MHI_IMAGE_LOADING,
    TB520FU_WIFI_MHI_WAIT_MISSION,
    TB520FU_WIFI_MHI_DONE,
    TB520FU_WIFI_MHI_FAILED
};

enum {
    TB520FU_WIFI_MHI_ERR_NONE = 0,
    TB520FU_WIFI_MHI_ERR_LAYOUT,
    TB520FU_WIFI_MHI_ERR_NOT_PBL,
    TB520FU_WIFI_MHI_ERR_BHI,
    TB520FU_WIFI_MHI_ERR_BHIE,
    TB520FU_WIFI_MHI_ERR_SYSERR,
    TB520FU_WIFI_MHI_ERR_TIMEOUT,
    TB520FU_WIFI_MHI_ERR_STATE,
    TB520FU_WIFI_MHI_ERR_RDDM
};

enum {
    TB520FU_WIFI_EE_PBL = 0,
    TB520FU_WIFI_EE_SBL = 1,
    TB520FU_WIFI_EE_AMSS = 2,
    TB520FU_WIFI_EE_RDDM = 3,
    TB520FU_WIFI_EE_WFW = 4,
    TB520FU_WIFI_EE_EDL = 6
};

enum {
    TB520FU_WIFI_MHI_STATE_RESET = 0,
    TB520FU_WIFI_MHI_STATE_READY = 1,
    TB520FU_WIFI_MHI_STATE_M0 = 2,
    TB520FU_WIFI_MHI_STATE_BHI = 7,
    TB520FU_WIFI_MHI_STATE_SYSERR = 0xff
};

typedef struct {
    uint64_t address, size;
} Tb520fuWifiBhieEntry;

typedef struct {
    Tb520fuWifiMhiIo io;
    uint32_t reglen, bhi, bhie;
    uint32_t msi_vector, seq;
    uint64_t sbl_addr, table_addr;
    uint32_t sbl_size, table_size;
    uint32_t ee, state, last_status, errcode;
    uint32_t phase, failed_phase, error;
} Tb520fuWifiMhi;

int tb520fu_wifi_mhi_open(Tb520fuWifiMhi *m, const Tb520fuWifiMhiIo *io);
uint32_t tb520fu_wifi_mhi_ee(Tb520fuWifiMhi *m);
uint32_t tb520fu_wifi_mhi_state(Tb520fuWifiMhi *m);
uint32_t tb520fu_wifi_mhi_begin(Tb520fuWifiMhi *m, uint32_t msi_vector, uint64_t sbl_addr, uint32_t sbl_size,
                                uint64_t table_addr, uint32_t table_size, uint32_t seq);
uint32_t tb520fu_wifi_mhi_step(Tb520fuWifiMhi *m);
uint32_t tb520fu_wifi_mhi_contexts_done(Tb520fuWifiMhi *m);
uint32_t tb520fu_wifi_mhi_timeout(Tb520fuWifiMhi *m);
uint32_t tb520fu_wifi_bhie_table(Tb520fuWifiBhieEntry *table, uint32_t count, const uint64_t *addresses,
                                 uint32_t image_size, uint32_t segment_size);

/* Host-memory plan: 128 channel contexts, two event contexts, one command context, then the rings, all inside one
 * contiguous DMA buffer whose device address is IOVA. Offsets are relative to that buffer. */
typedef struct {
    uint32_t ch_off, ev_off, cmd_off, ring_off;
    uint64_t ev_base[TB520FU_WIFI_MHI_EVENTS];
    uint32_t ev_bytes[TB520FU_WIFI_MHI_EVENTS];
    uint64_t cmd_base;
    uint32_t cmd_bytes;
    uint32_t total_bytes;
} Tb520fuWifiMhiPlan;

int tb520fu_wifi_mhi_plan_make(uint64_t iova, Tb520fuWifiMhiPlan *plan);
int tb520fu_wifi_mhi_contexts(uint8_t *buffer, uint32_t bytes, uint64_t iova, uint32_t msi_vector,
                              const Tb520fuWifiMhiPlan *plan);

#ifdef __cplusplus
}
#endif
#endif
