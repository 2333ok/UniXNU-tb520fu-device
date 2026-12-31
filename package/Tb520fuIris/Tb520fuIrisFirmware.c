// SPDX-License-Identifier: BSD-2-Clause-Patent
// Lenovo TB520FU signed SM8650 IRIS33 VPU firmware validator and sysctl bridge.
// Uses the locally embedded owner vpu33_4v.mbn image (no Data partition writes).
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include <IOKit/IOLib.h>
#include <libkern/crypto/sha2.h>
#include "QcomMdt.h"
#include "Tb520fuIrisFirmware.h"

extern const uint8_t lapis_iris_firmware[];
extern const uint32_t lapis_iris_firmware_size;

static int read_image(void *ctx, uint64_t offset, void *dest, size_t size)
{
    if (offset > TB520FU_IRIS_FILE_BYTES || size > TB520FU_IRIS_FILE_BYTES - offset) return EINVAL;
    memcpy(dest, (const uint8_t *)ctx + offset, size);
    return 0;
}

int tb520fu_iris_read_firmware(struct Tb520fuIrisFirmware *fw)
{
    static const uint8_t allowed[][32] = {
        TB520FU_IRIS_SHA256_LEGACY,
        TB520FU_IRIS_SHA256_COLOROS17,
    };
    if (!fw) return EINVAL;
    bzero(fw, sizeof(*fw));
    if (lapis_iris_firmware_size != TB520FU_IRIS_FILE_BYTES) return EFTYPE;

    SHA256_CTX hash;
    uint8_t digest[32];
    SHA256_Init(&hash);
    SHA256_Update(&hash, lapis_iris_firmware, TB520FU_IRIS_FILE_BYTES);
    SHA256_Final(digest, &hash);
    int matched = 0;
    for (unsigned i = 0; i < sizeof allowed / sizeof allowed[0]; ++i) {
        matched |= !memcmp(allowed[i], digest, sizeof(digest));
    }
    if (!matched) return EFTYPE;

    fw->file = lapis_iris_firmware;
    if (qcom_mdt_parse(&fw->image, TB520FU_IRIS_FILE_BYTES, read_image, (void *)fw->file) ||
        !fw->image.relocatable || qcom_mdt_span(&fw->image) > TB520FU_IRIS_REGION_BYTES)
        return EINVAL;

    for (unsigned i = 0; i < fw->image.count; ++i) {
        if (!fw->image.segment[i].load) continue;
        const QcomMdtSegment *seg = &fw->image.segment[i];
        if (seg->file_size && (seg->file_offset > TB520FU_IRIS_FILE_BYTES ||
            seg->file_size > TB520FU_IRIS_FILE_BYTES - seg->file_offset)) return EFTYPE;
        if (qcom_mdt_place(&fw->image, i, TB520FU_IRIS_REGION_BASE,
                           TB520FU_IRIS_REGION_BYTES, &fw->offsets[i])) return EINVAL;
        ++fw->loads;
    }

    fw->metadata_bytes = qcom_mdt_metadata_size(&fw->image);
    if (!fw->metadata_bytes || fw->metadata_bytes > TB520FU_IRIS_FILE_BYTES) return EFTYPE;
    fw->metadata = IOMallocData(fw->metadata_bytes);
    if (!fw->metadata) return ENOMEM;
    return qcom_mdt_metadata(&fw->image, read_image, (void *)fw->file,
                             fw->metadata, fw->metadata_bytes) ? EINVAL : 0;
}

void tb520fu_iris_release_firmware(struct Tb520fuIrisFirmware *fw)
{
    if (!fw) return;
    if (fw->metadata) IOFreeData(fw->metadata, fw->metadata_bytes);
    bzero(fw, sizeof(*fw));
}

extern unsigned tb520fu_iris33_report(char *dst, size_t size);
extern int tb520fu_iris33_trigger(int start);

static int iris33_status_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    char buf[1024];
    buf[0] = '\0';
    (void)tb520fu_iris33_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, strlen(buf) + 1);
}

static int iris33_start_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    int val = tb520fu_iris33_trigger(0);
    int err = sysctl_handle_int(oidp, &val, 0, req);
    if (!err && req->newptr && val) {
        (void)tb520fu_iris33_trigger(1);
    }
    return err;
}

SYSCTL_PROC(_hw, OID_AUTO, tb520fu_iris33_status,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, iris33_status_sysctl, "A", "TB520FU SM8650 Iris33 video codec status");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_iris33_start,
    CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, iris33_start_sysctl, "I", "Trigger TB520FU Iris33 video codec bring-up on demand");
