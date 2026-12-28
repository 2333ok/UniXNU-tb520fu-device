/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Finger-only subset of UniXNU-tb710fu@4c507c1 package/Tb710fuInput,
 * Tb710fuNvt (NT36532 wire protocol from ShengNovatekTouch@3b44b1b7)
 * and Tb710fuHid (macOS 27.3 digitizer). */
#include "TouchProtocol.h"
#include <string.h>

/* ---- SPI framing ---- */

static int nvt_xfer(struct tb520fu_nvt_chip *chip, const uint8_t *tx, uint8_t *rx, size_t len)
{
    if (!chip || !chip->bus || !chip->bus->xfer || len == 0u)
        return TB520FU_NVT_ERR_PARAM;
    if (chip->bus->xfer(chip->bus->ctx, tx, rx, len) != 0)
        return TB520FU_NVT_ERR_BUS;
    return TB520FU_NVT_OK;
}

static int nvt_set_page(struct tb520fu_nvt_chip *chip, uint32_t address)
{
    uint8_t *scratch = chip->scratch;

    scratch[0] = 0xFFu;
    scratch[1] = (uint8_t)((address >> 15) & 0xFFu);
    scratch[2] = (uint8_t)((address >> 7) & 0xFFu);
    return nvt_xfer(chip, scratch, NULL, 3u);
}

int tb520fu_nvt_write(struct tb520fu_nvt_chip *chip, uint32_t address,
                      const uint8_t *data, size_t len)
{
    size_t done = 0;
    uint8_t *scratch;
    size_t chunk_cap;

    if (!chip || !chip->scratch || !data || len == 0u)
        return TB520FU_NVT_ERR_PARAM;
    scratch = chip->scratch;
    chunk_cap = chip->scratch_bytes > 1u ? chip->scratch_bytes - 1u : 0u;
    if (chunk_cap > TB520FU_NVT_WRITE_CHUNK) chunk_cap = TB520FU_NVT_WRITE_CHUNK;
    if (chunk_cap == 0u) return TB520FU_NVT_ERR_PARAM;

    while (done < len) {
        size_t chunk = len - done;
        int result;

        if (chunk > chunk_cap) chunk = chunk_cap;
        result = nvt_set_page(chip, address + (uint32_t)done);
        if (result != TB520FU_NVT_OK) return result;
        scratch[0] = (uint8_t)(((address + done) & 0x7Fu) | 0x80u);
        memcpy(&scratch[1], data + done, chunk);
        result = nvt_xfer(chip, scratch, NULL, chunk + 1u);
        if (result != TB520FU_NVT_OK) return result;
        done += chunk;
    }
    return TB520FU_NVT_OK;
}

int tb520fu_nvt_write_byte(struct tb520fu_nvt_chip *chip, uint32_t address, uint8_t value)
{
    return tb520fu_nvt_write(chip, address, &value, 1u);
}

int tb520fu_nvt_read(struct tb520fu_nvt_chip *chip, uint32_t address, uint8_t *data, size_t len)
{
    size_t done = 0;
    size_t chunk_cap;

    if (!chip || !chip->rx || !chip->scratch || !data || len == 0u)
        return TB520FU_NVT_ERR_PARAM;
    if (chip->rx_bytes < 3u || chip->scratch_bytes < 3u)
        return TB520FU_NVT_ERR_PARAM;
    chunk_cap = chip->rx_bytes - 2u;
    if (chunk_cap > chip->scratch_bytes - 2u) chunk_cap = chip->scratch_bytes - 2u;
    if (chunk_cap > TB520FU_NVT_READ_MAX) chunk_cap = TB520FU_NVT_READ_MAX;

    while (done < len) {
        size_t chunk = len - done;
        int result;

        if (chunk > chunk_cap) chunk = chunk_cap;
        result = nvt_set_page(chip, address + (uint32_t)done);
        if (result != TB520FU_NVT_OK) return result;
        chip->scratch[0] = (uint8_t)((address + done) & 0x7Fu);
        memset(chip->scratch + 1, 0, chunk + 1);
        result = nvt_xfer(chip, chip->scratch, chip->rx, chunk + 2u);
        if (result != TB520FU_NVT_OK) return result;
        memcpy(data + done, &chip->rx[2], chunk);
        done += chunk;
    }
    return TB520FU_NVT_OK;
}

int tb520fu_nvt_chip_init(struct tb520fu_nvt_chip *chip, const struct tb520fu_nvt_bus *bus,
                          uint8_t *scratch, size_t scratch_bytes,
                          uint8_t *rx, size_t rx_bytes)
{
    if (!chip || !bus || !bus->xfer || !scratch || !rx ||
        scratch_bytes < 7u || rx_bytes < 3u)
        return TB520FU_NVT_ERR_PARAM;
    memset(chip, 0, sizeof(*chip));
    chip->bus = bus;
    chip->scratch = scratch;
    chip->scratch_bytes = scratch_bytes;
    chip->rx = rx;
    chip->rx_bytes = rx_bytes;
    chip->event_buf = TB520FU_NVT_EVENT_BUF;
    return TB520FU_NVT_OK;
}

int tb520fu_nvt_bootloader_reset(struct tb520fu_nvt_chip *chip)
{
    const uint8_t magic = 0x69u;
    int result;

    result = tb520fu_nvt_write(chip, TB520FU_NVT_SWRST_SIF, &magic, 1u);
    if (result == TB520FU_NVT_OK && chip->bus->delay_ms)
        chip->bus->delay_ms(chip->bus->ctx, 5u);
    return result;
}

static int nvt_engine_reset(struct tb520fu_nvt_chip *chip)
{
    const uint8_t magic = 0x5Au;
    int result;

    result = tb520fu_nvt_write(chip, TB520FU_NVT_ENG_RST_ADDR, &magic, 1u);
    if (result == TB520FU_NVT_OK && chip->bus->delay_ms) {
        chip->bus->delay_ms(chip->bus->ctx, 1u);
        chip->bus->delay_ms(chip->bus->ctx, 10u);
    }
    return result;
}

/* The bootloader exposes CHIP_VER_TRIM only after the vendor's 7-byte address
 * write; in application mode the same page read returns the id directly. */
static int nvt_read_chip_id(struct tb520fu_nvt_chip *chip, int bootloader_style)
{
    const uint32_t address = TB520FU_NVT_CHIP_VER_TRIM;
    int result;

    if (bootloader_style) {
        result = nvt_set_page(chip, address);
        if (result != TB520FU_NVT_OK) return result;
        memset(chip->scratch, 0, 7u);
        chip->scratch[0] = (uint8_t)((address & 0x7Fu) | 0x80u);
        result = nvt_xfer(chip, chip->scratch, NULL, 7u);
        if (result != TB520FU_NVT_OK) return result;
    }
    return tb520fu_nvt_read(chip, address, chip->id, sizeof(chip->id));
}

static int nvt_id_looks_like_nt36532(const uint8_t *id)
{
    /* id[3..5] = 0x32 0x65 0x03 identifies the NT36532 family in the vendor
     * protocol; the early work accepted the same three bytes. */
    return id[3] == 0x32u && id[4] == 0x65u && id[5] == 0x03u;
}

int tb520fu_nvt_identify(struct tb520fu_nvt_chip *chip, int reset_first)
{
    int attempt;
    unsigned attempts = reset_first ? 5u : 1u;

    if (!chip || !chip->bus) return TB520FU_NVT_ERR_PARAM;

    if (reset_first && nvt_engine_reset(chip) != TB520FU_NVT_OK)
        return TB520FU_NVT_ERR_BUS;

    for (attempt = 0; attempt < (int)attempts; ++attempt) {
        int result;

        if (reset_first) {
            result = tb520fu_nvt_bootloader_reset(chip);
            if (result != TB520FU_NVT_OK) return result;
        }
        memset(chip->id, 0, sizeof(chip->id));
        result = nvt_read_chip_id(chip, reset_first);
        if (result != TB520FU_NVT_OK) return result;
        if (nvt_id_looks_like_nt36532(chip->id)) break;
        if (!reset_first) return TB520FU_NVT_ERR_CHIP;
        if (chip->bus->delay_ms) chip->bus->delay_ms(chip->bus->ctx, 10u);
    }
    if (attempt >= (int)attempts) return TB520FU_NVT_ERR_CHIP;

    chip->is_e = (chip->id[0] == 0x0Eu);
    chip->cascade = 0;
    if (!reset_first) {
        /* ENB_CASC bit 0 set means a single die; only a successful read is
         * allowed to change the event buffer. */
        uint8_t casc = 0u;
        int result = tb520fu_nvt_read(chip, TB520FU_NVT_ENB_CASC, &casc, 1u);

        if (result == TB520FU_NVT_OK) chip->cascade = (casc & 0x01u) == 0u;
    }
    chip->event_buf = (chip->is_e && chip->cascade) ? TB520FU_NVT_EVENT_BUF_E
                                                    : TB520FU_NVT_EVENT_BUF;
    return TB520FU_NVT_OK;
}

static uint32_t nvt_le32(const uint8_t *buf, size_t off)
{
    return (uint32_t)buf[off] | ((uint32_t)buf[off + 1u] << 8) |
           ((uint32_t)buf[off + 2u] << 16) | ((uint32_t)buf[off + 3u] << 24);
}

static uint32_t nvt_crc32_words(const uint8_t *data, size_t len, size_t avail)
{
    uint32_t checksum = 0xFFFFFFFFu;
    const size_t words = (len + 4u) / 4u;
    size_t i;

    for (i = 0u; i < words; ++i) {
        uint32_t w = 0u;
        unsigned b;
        for (b = 0u; b < 4u; ++b) {
            const size_t at = i * 4u + b;
            if (at < avail) w |= (uint32_t)data[at] << (8u * b);
        }
        checksum ^= w;
        for (b = 0u; b < 32u; ++b) {
            checksum = (checksum & 0x80000000u) ? ((checksum << 1u) ^ 0x04C11DB7u)
                                                : (checksum << 1u);
        }
    }
    return checksum;
}

static int nvt_write_sram_bulk(struct tb520fu_nvt_chip *chip, uint32_t sram_addr,
                               const uint8_t *data, size_t len)
{
    size_t done = 0u;
    size_t chunk_cap;

    if (!chip || !chip->scratch || !data || len == 0u) return TB520FU_NVT_ERR_PARAM;
    chunk_cap = chip->scratch_bytes > 1u ? chip->scratch_bytes - 1u : 0u;
    if (chunk_cap > TB520FU_NVT_BULK_WRITE_CHUNK) chunk_cap = TB520FU_NVT_BULK_WRITE_CHUNK;
    if (chunk_cap == 0u) return TB520FU_NVT_ERR_PARAM;

    while (done < len) {
        size_t chunk = len - done;
        int rc;
        if (chunk > chunk_cap) chunk = chunk_cap;
        rc = nvt_set_page(chip, sram_addr + (uint32_t)done);
        if (rc != TB520FU_NVT_OK) return rc;
        chip->scratch[0] = (uint8_t)(((sram_addr + done) & 0x7Fu) | 0x80u);
        memcpy(&chip->scratch[1], data + done, chunk);
        rc = nvt_xfer(chip, chip->scratch, NULL, chunk + 1u);
        if (rc != TB520FU_NVT_OK) return rc;
        done += chunk;
    }
    return TB520FU_NVT_OK;
}

static int nvt_write_le3(struct tb520fu_nvt_chip *chip, uint32_t addr, uint32_t value)
{
    uint8_t b[3] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16)};
    return tb520fu_nvt_write(chip, addr, b, sizeof(b));
}

static int nvt_write_le4(struct tb520fu_nvt_chip *chip, uint32_t addr, uint32_t value)
{
    uint8_t b[4] = {(uint8_t)value, (uint8_t)(value >> 8),
                    (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
    return tb520fu_nvt_write(chip, addr, b, sizeof(b));
}

int tb520fu_nvt_read_fw_info(struct tb520fu_nvt_chip *chip, uint32_t event_buf,
                             struct tb520fu_nvt_fw_info *info)
{
    uint8_t b[38];
    int attempt;

    if (!chip || !info) return TB520FU_NVT_ERR_PARAM;
    memset(info, 0, sizeof(*info));
    for (attempt = 0; attempt < 4; ++attempt) {
        int rc = tb520fu_nvt_read(chip, event_buf + TB520FU_NVT_EVENT_FWINFO, b, sizeof(b));
        if (rc != TB520FU_NVT_OK) return rc;
        if ((uint8_t)(b[0] + b[1]) == 0xFFu && b[0] != 0x00u && b[0] != 0xFFu) {
            info->fw_ver = b[0];
            info->fw_ver_bar = b[1];
            info->x_num = b[2];
            info->y_num = b[3];
            info->abs_x_max = (uint16_t)(((uint16_t)b[4] << 8) | b[5]);
            info->abs_y_max = (uint16_t)(((uint16_t)b[6] << 8) | b[7]);
            info->proto = b[12];
            info->fw_type = b[13];
            info->pid = (uint16_t)(((uint16_t)b[35] << 8) | b[34]);
            info->valid = 1;
            return TB520FU_NVT_OK;
        }
        if (chip->bus && chip->bus->delay_ms) chip->bus->delay_ms(chip->bus->ctx, 5u);
    }
    return TB520FU_NVT_ERR_FW;
}

struct nvt_dl_part {
    uint32_t bin_addr;
    uint32_t sram_addr;
    uint32_t size;
    uint32_t crc;
};

static int nvt_parse_dl_partitions(const uint8_t *d, size_t size,
                                   struct nvt_dl_part *parts, unsigned *out_count,
                                   int *out_casc2)
{
    uint32_t end;
    int casc2;
    unsigned info_num = 0u;
    unsigned ovly_info, ovly_num;
    unsigned count, i;
    uint32_t pos = 0x30u;
    int found_hdr = 0;

    if (!d || size < 0x40u) return TB520FU_NVT_ERR_FW;
    end = nvt_le32(d, 0u);
    if (end < 0x30u || end > size) return TB520FU_NVT_ERR_FW;
    casc2 = (d[0x20] & 0x02u) >> 1;
    if (casc2) {
        while (pos < end / 2u) {
            info_num++;
            pos += 0x10u;
        }
        info_num += 1u;
    } else {
        while (pos < end) {
            info_num++;
            pos += 0x10u;
        }
    }
    ovly_info = (d[0x28] & 0x10u) >> 4;
    ovly_num = ovly_info ? (d[0x28] & 0x0Fu) : 0u;
    count = 2u + ovly_num + info_num;
    if (count > TB520FU_NVT_MAX_PARTITIONS) return TB520FU_NVT_ERR_FW;

    for (i = 0u; i < count; ++i) {
        struct nvt_dl_part *p = &parts[i];
        memset(p, 0, sizeof(*p));
        if (i < 2u) {
            p->bin_addr = nvt_le32(d, i * 12u);
            p->sram_addr = nvt_le32(d, i * 12u + 4u);
            p->size = nvt_le32(d, i * 12u + 8u);
            if (p->size == 0u || (uint64_t)p->bin_addr + p->size > size)
                return TB520FU_NVT_ERR_FW;
            /* Stock no-flash packages store the hardware CRC words at 0x18 / 0x1C;
             * fall back to computing the vendor word-wise CRC-32 if zero. */
            p->crc = nvt_le32(d, 0x18u + i * 4u);
            if (p->crc == 0u) {
                p->crc = nvt_crc32_words(d + p->bin_addr, p->size, size - p->bin_addr);
            }
        } else if (i < 2u + info_num) {
            uint32_t off;
            if (!found_hdr) {
                off = 0x30u + 0x10u * (i - 2u);
            } else if (casc2) {
                off = end - 0x10u;
            } else {
                off = 0x30u + 0x10u * (i - 2u);
            }
            if ((uint64_t)off + 16u > size) return TB520FU_NVT_ERR_FW;
            p->sram_addr = nvt_le32(d, off);
            p->size = nvt_le32(d, off + 4u);
            p->bin_addr = nvt_le32(d, off + 8u);
            p->crc = nvt_le32(d, off + 12u);
            if (p->bin_addr < end && p->size != 0u) found_hdr = 1;
        } else {
            const uint32_t off = parts[1].bin_addr + 0x10u * (i - 2u - info_num);
            if ((uint64_t)off + 16u > size) return TB520FU_NVT_ERR_FW;
            p->sram_addr = nvt_le32(d, off);
            p->size = nvt_le32(d, off + 4u);
            p->bin_addr = nvt_le32(d, off + 8u);
            p->crc = nvt_le32(d, off + 12u);
        }
        if (p->size != 0u && (uint64_t)p->bin_addr + p->size > size)
            return TB520FU_NVT_ERR_FW;
    }

    *out_count = count;
    *out_casc2 = casc2;
    return TB520FU_NVT_OK;
}

static void nvt_read_dl_crc_diag(struct tb520fu_nvt_chip *chip, struct tb520fu_nvt_dl_diag *diag)
{
    uint8_t b[4] = {0};
    if (tb520fu_nvt_read(chip, TB520FU_NVT_BLD_ILM_DLM_CRC, b, 1u) == TB520FU_NVT_OK)
        diag->crc_flags = b[0];
    if (tb520fu_nvt_read(chip, TB520FU_NVT_G_ILM_CHECKSUM, b, 4u) == TB520FU_NVT_OK)
        diag->g_ilm_crc = nvt_le32(b, 0u);
    if (tb520fu_nvt_read(chip, TB520FU_NVT_R_ILM_CHECKSUM, b, 4u) == TB520FU_NVT_OK)
        diag->r_ilm_crc = nvt_le32(b, 0u);
    if (tb520fu_nvt_read(chip, TB520FU_NVT_G_DLM_CHECKSUM, b, 4u) == TB520FU_NVT_OK)
        diag->g_dlm_crc = nvt_le32(b, 0u);
    if (tb520fu_nvt_read(chip, TB520FU_NVT_R_DLM_CHECKSUM, b, 4u) == TB520FU_NVT_OK)
        diag->r_dlm_crc = nvt_le32(b, 0u);
}

int tb520fu_nvt_download_firmware(struct tb520fu_nvt_chip *chip, const uint8_t *image,
                                  size_t bytes, struct tb520fu_nvt_dl_diag *diag)
{
    struct nvt_dl_part parts[TB520FU_NVT_MAX_PARTITIONS];
    struct tb520fu_nvt_dl_diag local_diag;
    unsigned count = 0u;
    int casc2 = 0;
    unsigned attempt;
    int rc;
    const uint32_t primary_buf = chip ? chip->event_buf : TB520FU_NVT_EVENT_BUF_E;
    const uint32_t alt_buf = (primary_buf == TB520FU_NVT_EVENT_BUF_E) ? TB520FU_NVT_EVENT_BUF
                                                                      : TB520FU_NVT_EVENT_BUF_E;

    if (!chip || !chip->bus || !image) return TB520FU_NVT_ERR_PARAM;
    memset(&local_diag, 0, sizeof(local_diag));
    if (!diag) diag = &local_diag;
    memset(diag, 0, sizeof(*diag));
    diag->event_buf = primary_buf;

    rc = nvt_parse_dl_partitions(image, bytes, parts, &count, &casc2);
    if (rc != TB520FU_NVT_OK) {
        diag->rc = rc;
        return rc;
    }
    diag->partitions = count;
    diag->cascade_2nd_header = casc2;

    for (attempt = 0u; attempt < 3u; ++attempt) {
        unsigned i;
        uint8_t zeros[7] = {0};
        diag->attempt = attempt + 1u;

        /* Stage 1: Bootloader reset */
        diag->stage = 1u;
        rc = tb520fu_nvt_bootloader_reset(chip);
        if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }

        /* Stage 2: Program bootloader hardware CRC registers for ILM + DLM */
        diag->stage = 2u;
        rc = nvt_write_le3(chip, TB520FU_NVT_ILM_DES, parts[0].sram_addr);
        if (rc == TB520FU_NVT_OK) rc = nvt_write_le3(chip, TB520FU_NVT_ILM_LENGTH, parts[0].size);
        if (rc == TB520FU_NVT_OK) rc = nvt_write_le4(chip, TB520FU_NVT_G_ILM_CHECKSUM, parts[0].crc);
        if (rc == TB520FU_NVT_OK) rc = nvt_write_le3(chip, TB520FU_NVT_DLM_DES, parts[1].sram_addr);
        if (rc == TB520FU_NVT_OK) rc = nvt_write_le3(chip, TB520FU_NVT_DLM_LENGTH, parts[1].size);
        if (rc == TB520FU_NVT_OK) rc = nvt_write_le4(chip, TB520FU_NVT_G_DLM_CHECKSUM, parts[1].crc);
        if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }

        /* Stage 3: Enable cascade auto-copy when firmware carries 2nd header */
        if (casc2) {
            diag->stage = 3u;
            rc = tb520fu_nvt_write_byte(chip, TB520FU_NVT_TX_AUTO_COPY_EN, 0x56u);
            if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }
        }

        /* Stage 4: Stream all non-empty partitions to controller SRAM (size+1 per vendor protocol) */
        diag->stage = 4u;
        for (i = 0u; i < count; ++i) {
            uint32_t wlen;
            if (parts[i].size == 0u) continue;
            wlen = parts[i].size + 1u;
            if ((uint64_t)parts[i].bin_addr + wlen > bytes) wlen = parts[i].size;
            rc = nvt_write_sram_bulk(chip, parts[i].sram_addr, image + parts[i].bin_addr, wlen);
            if (rc != TB520FU_NVT_OK) break;
        }
        if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }

        /* Stage 5: Wait for cascade TX auto-copy completion */
        if (casc2) {
            unsigned poll;
            diag->stage = 5u;
            rc = TB520FU_NVT_ERR_TIMEOUT;
            for (poll = 0u; poll < 200u; ++poll) {
                uint8_t v = 0xFFu;
                int rr = tb520fu_nvt_read(chip, TB520FU_NVT_TX_AUTO_COPY_EN, &v, 1u);
                if (rr != TB520FU_NVT_OK) { rc = rr; break; }
                diag->wait_value = v;
                if (v == 0u) { rc = TB520FU_NVT_OK; break; }
                if (chip->bus->delay_ms) chip->bus->delay_ms(chip->bus->ctx, 1u);
            }
            if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }
        }

        /* Stage 6: Arm firmware CRC enable on both candidate event buffers (neither overlaps SRAM code) */
        diag->stage = 6u;
        rc = tb520fu_nvt_write(chip, primary_buf + TB520FU_NVT_EVENT_RESET_COMP, zeros, sizeof(zeros));
        if (rc == TB520FU_NVT_OK)
            rc = tb520fu_nvt_write_byte(chip, primary_buf + TB520FU_NVT_EVENT_HOST_CMD,
                                        TB520FU_NVT_HOST_CMD_FW_CRC);
        if (rc == TB520FU_NVT_OK)
            rc = tb520fu_nvt_write(chip, alt_buf + TB520FU_NVT_EVENT_RESET_COMP, zeros, sizeof(zeros));
        if (rc == TB520FU_NVT_OK)
            rc = tb520fu_nvt_write_byte(chip, alt_buf + TB520FU_NVT_EVENT_HOST_CMD,
                                        TB520FU_NVT_HOST_CMD_FW_CRC);
        if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }

        /* Stage 7: Release MCU from bootloader */
        diag->stage = 7u;
        rc = tb520fu_nvt_write_byte(chip, TB520FU_NVT_BOOT_RDY, 1u);
        if (rc != TB520FU_NVT_OK) { diag->rc = rc; continue; }
        if (chip->bus->delay_ms) chip->bus->delay_ms(chip->bus->ctx, 5u);

        /* Stage 8: Wait for firmware reset-complete state (0xA0..0xAF) and lock event_buf */
        diag->stage = 8u;
        rc = TB520FU_NVT_ERR_TIMEOUT;
        for (i = 0u; i < 40u; ++i) {
            uint8_t b1[5] = {0};
            uint8_t b2[5] = {0};
            int r1 = tb520fu_nvt_read(chip, primary_buf + TB520FU_NVT_EVENT_RESET_COMP, b1, sizeof(b1));
            if (r1 != TB520FU_NVT_OK) { rc = r1; break; }
            memcpy(diag->reset_state, b1, sizeof(b1));
            if (b1[0] >= TB520FU_NVT_RESET_STATE_INIT && b1[0] <= TB520FU_NVT_RESET_STATE_MAX) {
                chip->event_buf = primary_buf;
                diag->event_buf = primary_buf;
                rc = TB520FU_NVT_OK;
                break;
            }
            if (tb520fu_nvt_read(chip, alt_buf + TB520FU_NVT_EVENT_RESET_COMP, b2, sizeof(b2)) ==
                TB520FU_NVT_OK) {
                if (b2[0] >= TB520FU_NVT_RESET_STATE_INIT && b2[0] <= TB520FU_NVT_RESET_STATE_MAX) {
                    memcpy(diag->reset_state, b2, sizeof(b2));
                    chip->event_buf = alt_buf;
                    diag->event_buf = alt_buf;
                    rc = TB520FU_NVT_OK;
                    break;
                }
            }
            if (chip->bus->delay_ms) chip->bus->delay_ms(chip->bus->ctx, 10u);
        }
        if (rc == TB520FU_NVT_OK) {
            diag->stage = 0u;
            diag->rc = TB520FU_NVT_OK;
            nvt_read_dl_crc_diag(chip, diag);
            return TB520FU_NVT_OK;
        }
        diag->rc = rc;
    }

    nvt_read_dl_crc_diag(chip, diag);
    return diag->rc ? diag->rc : TB520FU_NVT_ERR_TIMEOUT;
}

int tb520fu_nvt_decode_points(const uint8_t *report, size_t bytes,
                              unsigned width, unsigned height,
                              struct tb520fu_nvt_point *points, size_t capacity)
{
    const size_t stride = 6;
    unsigned seen = 0;
    size_t count = 0;
    unsigned recovery = 0;
    unsigned watchdog = 0;

    if (!report || !points || !width || !height || bytes < stride * TB520FU_NVT_MAX_CONTACTS)
        return TB520FU_NVT_ERR_PARAM;

    for (size_t i = 0; i < stride; ++i) {
        recovery += report[i] == 0x77u;
        watchdog += report[i] == 0xfdu || report[i] == 0xfeu;
    }
    if (recovery == stride || watchdog == stride)
        return TB520FU_NVT_ERR_FRAME;

    for (size_t i = 0; i < TB520FU_NVT_MAX_CONTACTS && count < capacity; ++i) {
        const uint8_t *slot = report + i * stride;
        const unsigned id = slot[0] >> 3;
        const unsigned state = slot[0] & 7u;
        const unsigned x = ((unsigned)slot[1] * 256u + slot[2]) / 10u;
        const unsigned y = ((unsigned)slot[3] * 256u + slot[4]) / 10u;
        if (id == 0 || id > TB520FU_NVT_MAX_CONTACTS || (state != 1 && state != 2) ||
            x >= width || y >= height || (seen & (1u << id)))
            continue;
        seen |= 1u << id;
        points[count++] = (struct tb520fu_nvt_point){(uint8_t)id, (uint16_t)x, (uint16_t)y};
    }
    return (int)count;
}

#define HID_USAGE_PAGE          0x05u
#define HID_USAGE               0x09u
#define HID_COLLECTION          0xA1u
#define HID_END_COLLECTION      0xC0u
#define HID_LOGICAL_MIN         0x15u
#define HID_LOGICAL_MAX         0x25u /* or 0x26 with two bytes */
#define HID_REPORT_SIZE         0x75u
#define HID_REPORT_COUNT        0x95u
#define HID_INPUT               0x81u

#define HID_PAGE_DIGITIZER      0x0Du
#define HID_PAGE_DESKTOP        0x01u

#define DIGITIZER_TOUCH_SCREEN  0x04u
#define DIGITIZER_FINGER        0x22u
#define DIGITIZER_TIP_SWITCH    0x42u
#define DIGITIZER_TOUCH_VALID   0x47u
#define DIGITIZER_CONTACT_ID    0x51u
#define DIGITIZER_CONTACT_COUNT 0x54u
#define DESKTOP_X               0x30u
#define DESKTOP_Y               0x31u

#define INPUT_DATA_VAR_ABS      0x02u
#define INPUT_CONST_VAR_ABS     0x03u

/* Native macOS 27.3 ten-finger Touch Screen collection (matches UniXNU
 * NativeHidInput.cpp): Tip Switch (0x42), Touch Valid / Confidence (0x47),
 * Contact Identifier (0x51), normalized X/Y (0..32767), trailing Contact Count
 * (0x54). Without Touch Valid=1, IOHIDEventDriver treats contacts as palm. */
#define FINGER_COLLECTION                                                        \
    HID_USAGE, DIGITIZER_FINGER,                                                 \
    HID_COLLECTION, 0x02,                     /* Logical */                      \
      HID_USAGE, DIGITIZER_TIP_SWITCH,                                           \
      HID_LOGICAL_MIN, 0x00,                                                     \
      HID_LOGICAL_MAX, 0x01,                                                     \
      HID_REPORT_SIZE, 1,                                                        \
      HID_REPORT_COUNT, 1,                                                       \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE, DIGITIZER_TOUCH_VALID,                                          \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_REPORT_SIZE, 6,                                                        \
      HID_REPORT_COUNT, 1,                                                       \
      HID_INPUT, INPUT_CONST_VAR_ABS,                                            \
      HID_USAGE, DIGITIZER_CONTACT_ID,                                           \
      HID_REPORT_SIZE, 8,                                                        \
      HID_REPORT_COUNT, 1,                                                       \
      HID_LOGICAL_MIN, 0x00,                                                     \
      0x26, 0xFF, 0x00,                       /* Logical Maximum 255 */          \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE_PAGE, HID_PAGE_DESKTOP,                                          \
      HID_USAGE, DESKTOP_X,                                                      \
      HID_LOGICAL_MIN, 0x00,                                                     \
      0x26, 0xFF, 0x7F,                       /* Logical Maximum 32767 */        \
      HID_REPORT_SIZE, 16,                                                       \
      HID_REPORT_COUNT, 1,                                                       \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE, DESKTOP_Y,                                                      \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE_PAGE, HID_PAGE_DIGITIZER,                                        \
    HID_END_COLLECTION

const uint8_t tb520fu_hid_touch_descriptor[] = {
    HID_USAGE_PAGE, HID_PAGE_DIGITIZER,
    HID_USAGE, DIGITIZER_TOUCH_SCREEN,
    HID_COLLECTION, 0x01,                        /* Application */
    0x85, TB520FU_HID_TOUCH_REPORT_ID,           /* Report ID 3 */

    FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION,
    FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION,
    FINGER_COLLECTION, FINGER_COLLECTION,

    HID_USAGE, DIGITIZER_CONTACT_COUNT,
    HID_REPORT_SIZE, 8,
    HID_REPORT_COUNT, 1,
    HID_LOGICAL_MIN, 0x00,
    0x26, 0xFF, 0x00,                            /* Logical Maximum 255 */
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_END_COLLECTION,
};
const unsigned tb520fu_hid_touch_descriptor_bytes =
    (unsigned)(sizeof(tb520fu_hid_touch_descriptor) / sizeof(tb520fu_hid_touch_descriptor[0]));
/* ---- bit writer ---- */

struct bit_writer {
    uint8_t *report;
    size_t bytes;
    unsigned bit;
    int overflow;
};

static void put_bits(struct bit_writer *writer, uint32_t value, unsigned bits)
{
    unsigned i;

    for (i = 0u; i < bits; ++i) {
        const unsigned index = writer->bit >> 3;
        const unsigned offset = writer->bit & 7u;

        if (index >= writer->bytes) {
            writer->overflow = 1;
            return;
        }
        if ((value >> i) & 1u) writer->report[index] |= (uint8_t)(1u << offset);
        writer->bit++;
    }
}

/* ---- report writers ---- */

unsigned tb520fu_hid_touch_report(const struct tb520fu_hid_contact *contacts, unsigned count,
                                  uint8_t *report, size_t bytes)
{
    struct bit_writer writer;
    unsigned i;

    if (!report || bytes < TB520FU_HID_TOUCH_BYTES) return 0;
    if (count > TB520FU_HID_TOUCH_MAX_CONTACTS) return 0;
    if (count != 0u && !contacts) return 0;
    memset(report, 0, bytes);
    report[0] = TB520FU_HID_TOUCH_REPORT_ID;
    writer.report = report + 1u;
    writer.bytes = bytes - 1u;
    writer.bit = 0u;
    writer.overflow = 0;

    for (i = 0u; i < TB520FU_HID_TOUCH_MAX_CONTACTS; ++i) {
        const struct tb520fu_hid_contact *contact = i < count ? &contacts[i] : NULL;
        uint16_t x, y;
        uint32_t flags;

        if (!contact || (contact->id == 0u && !contact->active)) {
            put_bits(&writer, 0u, 8u);
            put_bits(&writer, 0u, 8u);
            put_bits(&writer, 0u, 16u);
            put_bits(&writer, 0u, 16u);
            continue;
        }
        x = contact->x > TB520FU_HID_TOUCH_NORM_MAX ? TB520FU_HID_TOUCH_NORM_MAX : contact->x;
        y = contact->y > TB520FU_HID_TOUCH_NORM_MAX ? TB520FU_HID_TOUCH_NORM_MAX : contact->y;
        flags = contact->active ? 0x03u : 0x02u; /* bit0=TipSwitch, bit1=TouchValid */
        put_bits(&writer, flags, 2u);
        put_bits(&writer, 0u, 6u);
        put_bits(&writer, contact->id, 8u);
        put_bits(&writer, (uint32_t)x, 16u);
        put_bits(&writer, (uint32_t)y, 16u);
    }
    put_bits(&writer, count, 8u);
    if (writer.overflow || writer.bit != TB520FU_HID_TOUCH_PAYLOAD_BYTES * 8u) return 0;
    return TB520FU_HID_TOUCH_BYTES;
}

int touch_prepare(const uint8_t *raw, size_t size, const struct touch_state *previous,
                  struct touch_state *next, uint8_t report[TB520FU_HID_TOUCH_BYTES])
{
    struct tb520fu_nvt_point points[TB520FU_NVT_MAX_CONTACTS];
    struct tb520fu_hid_contact contacts[TB520FU_NVT_MAX_CONTACTS];
    int count = tb520fu_nvt_decode_points(raw, size, 1840, 2944, points, TB520FU_NVT_MAX_CONTACTS);
    if (count < 0) return count;
    memset(next, 0, sizeof(*next));
    next->down = count;
    for (int i = 0; i < count; ++i) {
        // Lapis recovery swaps X/Y then flips display Y (TouchRotation.h, 270 degrees).
        struct tb520fu_nvt_point p = points[i];
        next->by_id[p.id - 1] = (struct tb520fu_hid_contact){
            p.id, 1, p.y * 32767u / 2943u, (1839u - p.x) * 32767u / 1839u
        };
    }
    unsigned used = 0;
    for (unsigned i = 0; i < TB520FU_NVT_MAX_CONTACTS; ++i) {
        if (next->by_id[i].active) contacts[used++] = next->by_id[i];
    }
    // A vanished ID gets one explicit tip-up at its last accepted position.
    for (unsigned i = 0; i < TB520FU_NVT_MAX_CONTACTS; ++i) {
        if (previous->by_id[i].active && !next->by_id[i].active) {
            contacts[used] = previous->by_id[i];
            contacts[used++].active = 0;
        }
    }
    return used ? tb520fu_hid_touch_report(contacts, used, report, TB520FU_HID_TOUCH_BYTES) : 0;
}
