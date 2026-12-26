/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Finger-only subset of UniXNU-tb710fu@4c507c1 package/Tb710fuInput,
 * Tb710fuNvt (NT36532 wire protocol from ShengNovatekTouch@3b44b1b7)
 * and Tb710fuHid (macOS 27.3 digitizer). */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* ---- controller RAM (vendor protocol addresses) ---- */
#define TB520FU_NVT_EVENT_BUF        0x125800u  /* raw frame buffer, single die  */
#define TB520FU_NVT_EVENT_BUF_E      0x11C400u  /* NT36532E cascade              */
#define TB520FU_NVT_BOOT_RDY         0x1FB50Du
#define TB520FU_NVT_TX_AUTO_COPY_EN  0x1FC925u
#define TB520FU_NVT_ILM_DES          0x1FB528u
#define TB520FU_NVT_ILM_LENGTH       0x1FB518u
#define TB520FU_NVT_DLM_DES          0x1FB52Cu
#define TB520FU_NVT_DLM_LENGTH       0x1FB530u
#define TB520FU_NVT_G_ILM_CHECKSUM   0x1FB500u
#define TB520FU_NVT_G_DLM_CHECKSUM   0x1FB504u
#define TB520FU_NVT_R_ILM_CHECKSUM   0x1FB520u
#define TB520FU_NVT_R_DLM_CHECKSUM   0x1FB524u
#define TB520FU_NVT_BLD_ILM_DLM_CRC  0x1FB533u
#define TB520FU_NVT_ENB_CASC         0x1FB12Cu
#define TB520FU_NVT_CHIP_VER_TRIM    0x1FB104u
#define TB520FU_NVT_SWRST_SIF        0x1FB43Eu
#define TB520FU_NVT_ENG_RST_ADDR     0x7FFF80u

/* ---- frame geometry ---- */
#define TB520FU_NVT_MAX_CONTACTS     10u
#define TB520FU_NVT_READ_MAX         8192u
#define TB520FU_NVT_WRITE_CHUNK      62u   /* payload bytes per page-select write */

/* ---- status ---- */
#define TB520FU_NVT_OK               0
#define TB520FU_NVT_ERR_PARAM        (-22)
#define TB520FU_NVT_ERR_BUS          (-5)
#define TB520FU_NVT_ERR_CHIP         (-19)
#define TB520FU_NVT_ERR_FRAME        (-8)
#define TB520FU_NVT_ERR_TIMEOUT      (-110)

#define TB520FU_NVT_ERR_FW           (-42)   /* firmware header inconsistent */

struct tb520fu_nvt_point {
    uint8_t id;
    uint16_t x;
    uint16_t y;
};

int tb520fu_nvt_decode_points(const uint8_t *report, size_t bytes,
                              unsigned width, unsigned height,
                              struct tb520fu_nvt_point *points, size_t capacity);

/* One SPI transaction. Command and data share chip select.
 * `len` covers the whole transaction including the command byte. */
struct tb520fu_nvt_bus {
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    void (*delay_ms)(void *ctx, unsigned milliseconds);
    void *ctx;
};

struct tb520fu_nvt_chip {
    const struct tb520fu_nvt_bus *bus;
    uint8_t *scratch;
    size_t scratch_bytes;
    uint8_t *rx;
    size_t rx_bytes;
    uint32_t event_buf;
    uint8_t id[6];
    int is_e;
    int cascade;
};
int tb520fu_nvt_chip_init(struct tb520fu_nvt_chip *chip, const struct tb520fu_nvt_bus *bus,
                          uint8_t *scratch, size_t scratch_bytes,
                          uint8_t *rx, size_t rx_bytes);

int tb520fu_nvt_read(struct tb520fu_nvt_chip *chip, uint32_t address, uint8_t *data, size_t len);
int tb520fu_nvt_write(struct tb520fu_nvt_chip *chip, uint32_t address, const uint8_t *data,
                      size_t len);
int tb520fu_nvt_write_byte(struct tb520fu_nvt_chip *chip, uint32_t address, uint8_t value);

#define TB520FU_NVT_EVENT_HOST_CMD   0x50u
#define TB520FU_NVT_EVENT_RESET_COMP 0x60u
#define TB520FU_NVT_EVENT_FWINFO     0x78u

#define TB520FU_NVT_HOST_CMD_FW_CRC  0xAEu
#define TB520FU_NVT_RESET_STATE_INIT 0xA0u
#define TB520FU_NVT_RESET_STATE_MAX  0xAFu
#define TB520FU_NVT_MAX_PARTITIONS   64u
#define TB520FU_NVT_BULK_WRITE_CHUNK 2048u

struct tb520fu_nvt_fw_info {
    uint8_t fw_ver;
    uint8_t fw_ver_bar;
    uint8_t x_num;
    uint8_t y_num;
    uint16_t abs_x_max;
    uint16_t abs_y_max;
    uint8_t proto;
    uint8_t fw_type;
    uint16_t pid;
    int valid;
};

struct tb520fu_nvt_dl_diag {
    unsigned attempt;
    unsigned stage;
    int rc;
    unsigned partitions;
    int cascade_2nd_header;
    uint32_t event_buf;
    uint8_t wait_value;
    uint8_t reset_state[5];
    uint8_t crc_flags;
    uint32_t g_ilm_crc;
    uint32_t r_ilm_crc;
    uint32_t g_dlm_crc;
    uint32_t r_dlm_crc;
};

int tb520fu_nvt_read_fw_info(struct tb520fu_nvt_chip *chip, uint32_t event_buf,
                             struct tb520fu_nvt_fw_info *info);

/* Full NT36532 no-flash host download (SWRST_SIF -> BLD HW CRC -> TX_AUTO_COPY ->
 * partition SRAM writes -> FW CRC enable -> BOOT_RDY -> reset-state check). */
int tb520fu_nvt_download_firmware(struct tb520fu_nvt_chip *chip, const uint8_t *image,
                                  size_t bytes, struct tb520fu_nvt_dl_diag *diag);

int tb520fu_nvt_identify(struct tb520fu_nvt_chip *chip, int reset_first);

int tb520fu_nvt_bootloader_reset(struct tb520fu_nvt_chip *chip);
#define TB520FU_HID_TOUCH_REPORT_ID     3u
#define TB520FU_HID_TOUCH_BYTES         62u
#define TB520FU_HID_TOUCH_PAYLOAD_BYTES 61u
#define TB520FU_HID_TOUCH_MAX_CONTACTS  10u

#define TB520FU_HID_TOUCH_NORM_MAX      32767u
struct tb520fu_hid_contact {
    uint8_t id;
    int active;         /* 1 = tip down + touch valid (0x03), 0 = tip up + touch valid (0x02) */
    uint16_t x;         /* normalized 0..32767 */
    uint16_t y;         /* normalized 0..32767 */
};

extern const uint8_t tb520fu_hid_touch_descriptor[];
extern const unsigned tb520fu_hid_touch_descriptor_bytes;
/* Pack one touch report. Returns the filled length (TB520FU_HID_TOUCH_BYTES) or
 * 0 on a malformed argument. `contacts` must hold `count` entries; slots
 * without an identifier are padded with inactive zeroed fingers. */
unsigned tb520fu_hid_touch_report(const struct tb520fu_hid_contact *contacts, unsigned count,
                                  uint8_t *report, size_t bytes);

struct touch_state {
    struct tb520fu_hid_contact by_id[TB520FU_NVT_MAX_CONTACTS];
    unsigned down;
};

/* Commit next only after HID accepts the report. */
int touch_prepare(const uint8_t *raw, size_t size, const struct touch_state *previous,
                  struct touch_state *next, uint8_t report[TB520FU_HID_TOUCH_BYTES]);
