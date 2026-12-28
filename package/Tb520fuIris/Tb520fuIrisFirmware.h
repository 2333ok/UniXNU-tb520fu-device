// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "QcomMdt.h"
#include "Tb520fuIrisInputs.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Tb520fuIrisFirmware {
    const uint8_t *file;
    uint8_t *metadata;
    size_t metadata_bytes;
    QcomMdtImage image;
    uint64_t offsets[QCOM_MDT_MAX_SEGMENTS];
    unsigned loads;
};

int tb520fu_iris_read_firmware(struct Tb520fuIrisFirmware *fw);
void tb520fu_iris_release_firmware(struct Tb520fuIrisFirmware *fw);

#ifdef __cplusplus
}
#endif
