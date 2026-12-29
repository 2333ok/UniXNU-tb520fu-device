// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
typedef struct {
    uint32_t magic, used, truncated, checksum;
    uint64_t status;
    char text[4096];
} DiagReport;
#define REPORT_GUID {0xf0676224,0xc451,0x4934,{0xa8,0xba,0x33,0x93,0x84,0xc1,0x97,0x50}}
#define REPORT_MAGIC 0x3144504cU
#define CONSOLE_SIG 0x43474244U

static inline void append(DiagReport *r, const char *s) {
    while (*s) {
        if (r->used >= sizeof(r->text)-1) { r->truncated=1; break; }
        r->text[r->used++]=*s++;
    }
    r->text[r->used]=0;
}

// Linux persistent_ram_buffer. Only append to blank or linear console space.
// Never replace previous records, wrap a full ring or touch pmsg.
typedef struct { uint32_t sig, start, size; uint8_t bytes[]; } Console;
static inline int retain(volatile Console *c, unsigned capacity, const DiagReport *r) {
    uint32_t n=c->size;
    if ((c->sig != CONSOLE_SIG && (c->sig || n)) || c->start != n ||
        n > capacity || r->used > capacity-n || r->used >= sizeof(r->text)) return 0;
    for (unsigned i=0;i<r->used;i++) c->bytes[n+i]=r->text[i];
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    c->start=n+r->used;
    c->size=n+r->used;
    c->sig=CONSOLE_SIG;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return 1;
}
