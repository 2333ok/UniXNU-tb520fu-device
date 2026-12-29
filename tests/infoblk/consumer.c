// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "model.h"

// Strict single-record simulation, not a general HOB walker. Never dereference
// bytes supplied as pointers. The arena owner independently supplies page/size.
int consume_private(uint8_t *page, size_t capacity, const uint8_t *stream, size_t size,
                    size_t label_len, uint64_t tag70, uint64_t tag98) {
    if (!page || !stream || capacity != PAGE_BYTES || size != HOB_BYTES ||
        !label_len || label_len > LABEL_MAX || !tag70 || !tag98) return 0;
    uintptr_t base = (uintptr_t)page, hob = (uintptr_t)stream;
    if (base % PAGE_BYTES || hob % 8 || base > UINTPTR_MAX-PAGE_BYTES ||
        hob > UINTPTR_MAX-HOB_BYTES || (hob < base+PAGE_BYTES && base < hob+HOB_BYTES))
        return 0;
    if (read64(stream) != 0x200004 ||
        read64(stream+8) != UINT64_C(0x08ae422f90a49afd) ||
        read64(stream+16) != UINT64_C(0x454880d388e71196) ||
        read64(stream+24) != base || read64(stream+32) != 0x8ffff) return 0;
    if (read64(page) != UINT64_C(0x000100106b6c4249) || read64(page+8) != base+TAIL)
        return 0;
    // All unknown fields, previous writeback slots and trailing slack must be blank.
    for (size_t i=16; i<TAIL; ++i) if (page[i]) return 0;
    for (size_t i=TAIL; i<TAIL+label_len; ++i) if (!page[i]) return 0;
    for (size_t i=TAIL+label_len; i<PAGE_BYTES; ++i) if (page[i]) return 0;

    // Model only the observed 64-bit stores. Tags are inert, never callbacks.
    write64(page+0x70, tag70);
    write64(page+0x98, tag98);
    return 1;
}
