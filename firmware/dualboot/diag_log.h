// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include "diag_crc.h"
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
// Three indexed copies of one record. Fixed stride allows a damaged header to be
// recovered from either neighbour without trusting a damaged length.
enum { RECORD_STRIDE=4160, RECORD_TOTAL=3*RECORD_STRIDE };
static inline void hex8(char *p, uint32_t x) {
    for (int i=7;i>=0;i--,x>>=4) p[i]="0123456789abcdef"[x&15];
}
enum LogGate { LOG_READY, LOG_SIG, LOG_BOUNDS, LOG_FULL, LOG_RING, LOG_SPACE, LOG_FRAME };
static inline enum LogGate log_gate(uint32_t sig,uint32_t start,uint32_t n,
                                    unsigned capacity,const DiagReport *r) {
    if (sig!=CONSOLE_SIG && (sig || n)) return LOG_SIG;
    if (n>capacity || start>capacity) return LOG_BOUNDS;
    if (n==capacity) return LOG_FULL;
    if (start!=n) return LOG_RING;
    if (capacity-n<RECORD_TOTAL) return LOG_SPACE;
    if (!r->used || r->used>=sizeof(r->text) || r->truncated>1) return LOG_FRAME;
    return LOG_READY;
}
static inline int retain(volatile Console *c, unsigned capacity, const DiagReport *r) {
    uint32_t n=c->size;
    if (log_gate(c->sig,c->start,n,capacity,r)!=LOG_READY) return 0;
    // CRC covers flags, length, status and text. Header offsets are part of LPR2.
    static char frame[RECORD_STRIDE];
    const char *tag="LPR2 ";
    for (int i=0;i<5;i++) frame[i]=tag[i];
    frame[5]='0'+r->truncated;
    hex8(frame+6,r->used);
    hex8(frame+14,r->status>>32);
    hex8(frame+22,r->status);
    frame[30]='\n';
    for (unsigned i=0;i<r->used;i++) frame[31+i]=r->text[i];
    unsigned end=31+r->used;
    hex8(frame+end,crc((const uint8_t *)frame,end));
    frame[end+8]='\n';
    for (unsigned i=end+9;i<RECORD_STRIDE;i++) frame[i]=' ';
    frame[RECORD_STRIDE-1]='\n';
    for (unsigned i=0;i<3;i++) {
        // Copy index outside CRC. The decoder normalizes it before voting.
        frame[4]='A'+i;
        for (unsigned j=0;j<RECORD_STRIDE;j++) c->bytes[n+i*RECORD_STRIDE+j]=frame[j];
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    c->start=n+RECORD_TOTAL;
    c->size=n+RECORD_TOTAL;
    c->sig=CONSOLE_SIG;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return 1;
}
