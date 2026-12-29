// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "model.h"

// Only accepts a fresh private arena, never a platform address from a HOB.
int init_private(Fixture *f, const uint8_t *label, size_t len) {
    static const uint8_t guid[16] = {
        0xfd,0x9a,0xa4,0x90,0x2f,0x42,0xae,0x08,0x96,0x11,0xe7,0x88,0xd3,0x80,0x48,0x45
    };
    if (!f || (uintptr_t)f % PAGE_BYTES || !label || !len || len > LABEL_MAX) return 0;
    for (size_t i=0; i<len; ++i) if (!label[i]) return 0;
    for (size_t i=0; i<PAGE_BYTES; ++i) if (f->page[i]) return 0;
    for (size_t i=0; i<HOB_BYTES; ++i) if (f->stream[i]) return 0;

    write64(f->page, UINT64_C(0x000100106b6c4249));
    write64(f->page+8, (uintptr_t)(f->page+TAIL));
    for (size_t i=0; i<len; ++i) f->page[TAIL+i] = label[i];
    f->page[TAIL+len] = 0;
    // One EFI_HOB_GUID_TYPE followed by EFI_HOB_TYPE_END_OF_HOB_LIST.
    uint8_t *h = f->stream;
    h[0] = 4;
    h[2] = 32;
    for (unsigned i=0; i<16; ++i) h[8+i] = guid[i];
    write64(h+24, (uintptr_t)f->page);
    h[32] = h[33] = 0xff;
    h[34] = 8;
    return 1;
}
