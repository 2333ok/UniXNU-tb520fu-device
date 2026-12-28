/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "QcomMdt.h"
#include "Tb520fuIrisInputs.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int read_file_cb(void *ctx, uint64_t offset, void *dest, size_t size)
{
    FILE *f = (FILE *)ctx;
    if (fseek(f, (long)offset, SEEK_SET)) return -1;
    return fread(dest, 1, size, f) == size ? 0 : -1;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    long sz = ftell(f);
    assert(sz == (long)TB520FU_IRIS_FILE_BYTES);

    QcomMdtImage image;
    assert(qcom_mdt_parse(&image, (uint64_t)sz, read_file_cb, f) == 0);
    assert(image.relocatable);
    assert(image.count == 22);
    uint64_t span = qcom_mdt_span(&image);
    assert(span > 0 && span <= TB520FU_IRIS_REGION_BYTES);

    unsigned loads = 0;
    for (unsigned i = 0; i < image.count; ++i) {
        if (!image.segment[i].load) continue;
        uint64_t off = 0;
        assert(qcom_mdt_place(&image, i, TB520FU_IRIS_REGION_BASE, TB520FU_IRIS_REGION_BYTES, &off) == 0);
        assert(off + image.segment[i].memory_size <= TB520FU_IRIS_REGION_BYTES);
        ++loads;
    }
    assert(loads == 15);

    size_t meta_sz = qcom_mdt_metadata_size(&image);
    assert(meta_sz == 5564);
    uint8_t *meta = (uint8_t *)malloc(meta_sz);
    assert(meta != NULL);
    assert(qcom_mdt_metadata(&image, read_file_cb, f, meta, meta_sz) == 0);
    free(meta);
    fclose(f);
    printf("vpu33_4v.mbn MDT OK: phdrs=%u loads=%u span=%llu metadata=%zu\n",
           image.count, loads, (unsigned long long)span, meta_sz);
    return 0;
}
