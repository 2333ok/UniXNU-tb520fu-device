// SPDX-License-Identifier: BSD-2-Clause-Patent
// B-123 private fixture only. Never publish these buffers to firmware services.
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef LAPIS_VM
#undef NULL  // EDK II Base.h supplies its own definition.
#endif

enum { PAGE_BYTES = 4096, TAIL = 0x5d8, HOB_BYTES = 40, LABEL_MAX = PAGE_BYTES-TAIL-1 };
typedef struct {
    uint8_t before[PAGE_BYTES];
    uint8_t page[PAGE_BYTES];
    uint8_t after[PAGE_BYTES];
    uint8_t stream[HOB_BYTES];
} Fixture;

int init_private(Fixture *f, const uint8_t *label, size_t len);
int consume_private(uint8_t *page, size_t capacity, const uint8_t *stream, size_t size,
                    size_t label_len, uint64_t tag70, uint64_t tag98);

static inline uint64_t read64(const uint8_t *p) {
    uint64_t x = 0;
    for (unsigned i=0; i<8; ++i) x |= (uint64_t)p[i] << (8*i);
    return x;
}

static inline void write64(uint8_t *p, uint64_t x) {
    for (unsigned i=0; i<8; ++i) p[i] = (uint8_t)(x >> (8*i));
}
